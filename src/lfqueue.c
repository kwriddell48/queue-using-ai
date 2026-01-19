#include "lfqueue.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if ATOMIC_LLONG_LOCK_FREE != 2
#error "Requires lock-free 64-bit atomics"
#endif

#if UINTPTR_MAX == 0xFFFFFFFFu
#define LFQ_TAG_SHIFT 32u
#define LFQ_TAG_BITS 32u
#define LFQ_PTR_MASK 0xFFFFFFFFULL
#else
#define LFQ_TAG_SHIFT 48u
#define LFQ_TAG_BITS 16u
#define LFQ_PTR_MASK 0x0000FFFFFFFFFFFFULL
#endif

static inline uint64_t lfq_tag_mask(void) {
    return ((1ULL << LFQ_TAG_BITS) - 1ULL) << LFQ_TAG_SHIFT;
}

static inline uint64_t lfq_ptr_mask(void) {
    return LFQ_PTR_MASK;
}

static inline lfLinkPtrWithABA lfq_tagged_ptr(void *ptr, uint64_t aba) {
    lfLinkPtrWithABA out;
    uint64_t p = (uint64_t)(uintptr_t)ptr;
    out.overlay.aba_ptr =
        ((aba << LFQ_TAG_SHIFT) & lfq_tag_mask()) | (p & lfq_ptr_mask());
    return out;
}

static inline void *lfq_ptr(lfLinkPtrWithABA tagged) {
    return (void *)(uintptr_t)(tagged.overlay.aba_ptr & lfq_ptr_mask());
}

static inline uint64_t lfq_tag(lfLinkPtrWithABA tagged) {
    return (tagged.overlay.aba_ptr & lfq_tag_mask()) >> LFQ_TAG_SHIFT;
}

static inline uint64_t lfq_tag_inc(lfLinkPtrWithABA tagged) {
    return (lfq_tag(tagged) + 1ULL) & ((1ULL << LFQ_TAG_BITS) - 1ULL);
}

static inline bool lfq_link_eq(lfLinkPtrWithABA a, lfLinkPtrWithABA b) {
    return a.overlay.aba_ptr == b.overlay.aba_ptr;
}

static inline void lfq_stat_inc(_Atomic uint64_t *counter) {
    atomic_fetch_add_explicit(counter, 1, memory_order_relaxed);
}

static inline void lfq_update_max(_Atomic uint64_t *max_value, uint64_t candidate) {
    uint64_t prev = atomic_load_explicit(max_value, memory_order_relaxed);
    while (candidate > prev &&
           !atomic_compare_exchange_weak_explicit(
               max_value, &prev, candidate, memory_order_relaxed, memory_order_relaxed)) {
    }
}

static inline lfqueue_stats_t *lfq_stats(const lfqueue_t *q) {
    return (lfqueue_stats_t *) atomic_load_explicit(&q->stats, memory_order_acquire);
}

const char *lfqueue_get_version(void) {
    return __DATE__ " " __TIME__;
}

typedef struct {
    lfqueue_node_added_cb cb;
    const lfqueue_t *queue;
    lfqueue_stats_snapshot_t stats;
    void *context;
} lfq_cb_task_t;

static void *lfq_cb_thread(void *arg) {
    lfq_cb_task_t *task = (lfq_cb_task_t *)arg;
    lfqueue_node_added_cb cb = task->cb;
    const lfqueue_t *queue = task->queue;
    lfqueue_stats_snapshot_t stats = task->stats;
    void *context = task->context;
    free(task);
    cb(queue, &stats, context);
    return NULL;
}

static void lfq_stats_snapshot(const lfqueue_t *q,
                               const lfqueue_stats_t *stats,
                               lfqueue_stats_snapshot_t *out) {
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (q) {
        long unsigned int len = strlen(q->name);
        if (len > sizeof(out->name) - 1) {
            len = sizeof(out->name) - 1;
        }
        memcpy(out->name, q->name, len);
        out->name[len] = '\0';
    }
    if (!stats) {
        return;
    }
    out->enqueue_count = atomic_load_explicit(&stats->enqueue_count, memory_order_relaxed);
    out->dequeue_count = atomic_load_explicit(&stats->dequeue_count, memory_order_relaxed);
    out->empty_count = atomic_load_explicit(&stats->empty_count, memory_order_relaxed);
    out->cas_retries = atomic_load_explicit(&stats->cas_retries, memory_order_relaxed);
    out->tail_advance = atomic_load_explicit(&stats->tail_advance, memory_order_relaxed);
    out->head_advance = atomic_load_explicit(&stats->head_advance, memory_order_relaxed);
    out->max_queue_count = atomic_load_explicit(&stats->max_queue_count, memory_order_relaxed);
    out->max_storage_bytes = atomic_load_explicit(&stats->max_storage_bytes, memory_order_relaxed);
    out->current_count = atomic_load_explicit(&stats->current_count, memory_order_relaxed);
    out->current_storage_bytes =
        atomic_load_explicit(&stats->current_storage_bytes, memory_order_relaxed);
}

static void lfq_invoke_cb_async(lfqueue_node_added_cb cb,
                                const lfqueue_t *queue,
                                const lfqueue_stats_snapshot_t *stats,
                                void *context) {
    if (!cb) {
        return;
    }
    lfq_cb_task_t *task = (lfq_cb_task_t *)malloc(sizeof(*task));
    if (!task) {
        cb(queue, stats, context);
        return;
    }
    task->cb = cb;
    task->queue = queue;
    if (stats) {
        task->stats = *stats;
    } else {
        memset(&task->stats, 0, sizeof(task->stats));
    }
    task->context = context;
    pthread_t thread;
    if (pthread_create(&thread, NULL, lfq_cb_thread, task) != 0) {
        free(task);
        cb(queue, stats, context);
        return;
    }
    pthread_detach(thread);
}

static lfnode_t *lfq_node_create(const void *data, size_t size) {
    size_t total = sizeof(lfnode_t) + size;
    lfnode_t *node = (lfnode_t *)calloc(1, total);
    if (!node) {
        return NULL;
    }
    atomic_store_explicit(&node->next, lfq_tagged_ptr(NULL, 0), memory_order_relaxed);
    atomic_store_explicit(&node->prev, lfq_tagged_ptr(NULL, 0), memory_order_relaxed);
    atomic_store_explicit(&node->retired_next, lfq_tagged_ptr(NULL, 0), memory_order_relaxed);
    node->size = size;
    if (size > 0 && data != NULL) {
        memcpy(node->data, data, size);
    }
    return node;
}

static void lfq_retire_node(lfqueue_t *q, lfnode_t *node) {
    lfLinkPtrWithABA old = atomic_load_explicit(&q->retired, memory_order_acquire);
    for (;;) {
        atomic_store_explicit(&node->retired_next, old, memory_order_release);
        lfLinkPtrWithABA desired = lfq_tagged_ptr(node, lfq_tag_inc(old));
        if (atomic_compare_exchange_weak_explicit(
                &q->retired, &old, desired, memory_order_release, memory_order_relaxed)) {
            return;
        }
    }
}

void lfqueue_init(lfqueue_t *q, const char *name) {
    memset(q, 0, sizeof(*q));
    lfnode_t *dummy = lfq_node_create(NULL, 0);
    if (!dummy) {
        abort();
    }
    lfqueue_stats_t *stats = (lfqueue_stats_t *)calloc(1, sizeof(*stats));
    if (!stats) {
        abort();
    }
    lfLinkPtrWithABA tagged = lfq_tagged_ptr(dummy, 0);
    atomic_store_explicit(&q->head, tagged, memory_order_release);
    atomic_store_explicit(&q->tail, tagged, memory_order_release);
    atomic_store_explicit(&q->retired, lfq_tagged_ptr(NULL, 0), memory_order_release);

    atomic_store_explicit(&q->stats, stats, memory_order_release);
    atomic_store_explicit(&q->node_added_cb, NULL, memory_order_release);
    atomic_store_explicit(&q->node_added_ctx, NULL, memory_order_release);
    if (name) {
        strncpy(q->name, name, sizeof(q->name) - 1);
        q->name[sizeof(q->name) - 1] = '\0';
    }
}

void lfqueue_get_stats(const lfqueue_t *q, lfqueue_stats_t *out_stats) {
    if (!out_stats) {
        return;
    }
    if (q) {
        strncpy(out_stats->name, q->name, sizeof(out_stats->name) - 1);
        out_stats->name[sizeof(out_stats->name) - 1] = '\0';
    } else {
        out_stats->name[0] = '\0';
    }
    lfqueue_stats_t *stats = lfq_stats(q);
    if (!stats) {
        atomic_store_explicit(&out_stats->enqueue_count, 0, memory_order_relaxed);
        atomic_store_explicit(&out_stats->dequeue_count, 0, memory_order_relaxed);
        atomic_store_explicit(&out_stats->empty_count, 0, memory_order_relaxed);
        atomic_store_explicit(&out_stats->cas_retries, 0, memory_order_relaxed);
        atomic_store_explicit(&out_stats->tail_advance, 0, memory_order_relaxed);
        atomic_store_explicit(&out_stats->head_advance, 0, memory_order_relaxed);
        atomic_store_explicit(&out_stats->max_queue_count, 0, memory_order_relaxed);
        atomic_store_explicit(&out_stats->max_storage_bytes, 0, memory_order_relaxed);
        atomic_store_explicit(&out_stats->current_count, 0, memory_order_relaxed);
        atomic_store_explicit(&out_stats->current_storage_bytes, 0, memory_order_relaxed);
        return;
    }
    out_stats->enqueue_count =
        atomic_load_explicit(&stats->enqueue_count, memory_order_relaxed);
    out_stats->dequeue_count =
        atomic_load_explicit(&stats->dequeue_count, memory_order_relaxed);
    out_stats->empty_count =
        atomic_load_explicit(&stats->empty_count, memory_order_relaxed);
    out_stats->cas_retries =
        atomic_load_explicit(&stats->cas_retries, memory_order_relaxed);
    out_stats->tail_advance =
        atomic_load_explicit(&stats->tail_advance, memory_order_relaxed);
    out_stats->head_advance =
        atomic_load_explicit(&stats->head_advance, memory_order_relaxed);
    out_stats->max_queue_count =
        atomic_load_explicit(&stats->max_queue_count, memory_order_relaxed);
    out_stats->max_storage_bytes =
        atomic_load_explicit(&stats->max_storage_bytes, memory_order_relaxed);
    out_stats->current_count =
        atomic_load_explicit(&stats->current_count, memory_order_relaxed);
    out_stats->current_storage_bytes =
        atomic_load_explicit(&stats->current_storage_bytes, memory_order_relaxed);
}

void lfqueue_set_node_added_callback(lfqueue_t *q, lfqueue_node_added_cb cb, void *context) {
    if (!q) {
        return;
    }
    atomic_store_explicit(&q->node_added_cb, cb, memory_order_release);
    atomic_store_explicit(&q->node_added_ctx, context, memory_order_release);
}

void lfqueue_destroy(lfqueue_t *q) {
    lfLinkPtrWithABA head = atomic_load_explicit(&q->head, memory_order_acquire);
    lfnode_t *node = (lfnode_t *)lfq_ptr(head);
    while (node) {
        lfLinkPtrWithABA next = atomic_load_explicit(&node->next, memory_order_acquire);
        lfnode_t *next_ptr = (lfnode_t *)lfq_ptr(next);
        free(node);
        node = next_ptr;
    }

    lfLinkPtrWithABA retired = atomic_exchange_explicit(
        &q->retired, lfq_tagged_ptr(NULL, 1), memory_order_acq_rel);
    node = (lfnode_t *)lfq_ptr(retired);
    while (node) {
        lfLinkPtrWithABA next =
            atomic_load_explicit(&node->retired_next, memory_order_acquire);
        lfnode_t *next_ptr = (lfnode_t *)lfq_ptr(next);
        free(node);
        node = next_ptr;
    }

    lfqueue_stats_t *stats = atomic_exchange_explicit(
        &q->stats, NULL, memory_order_acq_rel);
    if (stats) {
        free(stats);
    }
}

bool lfqueue_enqueue_bytes(lfqueue_t *q, const void *data, size_t size) {
    if (!q) {
        return false;
    }
    if (size > 0 && data == NULL) {
        return false;
    }
    if (size < 1) {
        return false;
    }
    lfnode_t *node = lfq_node_create(data, size);
    if (!node) {
        return false;
    }
    
    uint64_t node_bytes = (uint64_t)(sizeof(lfnode_t) + size);

    for (;;) {
        lfLinkPtrWithABA tail = atomic_load_explicit(&q->tail, memory_order_acquire);
        lfnode_t *tail_ptr = (lfnode_t *)lfq_ptr(tail);
        lfLinkPtrWithABA next =
            atomic_load_explicit(&tail_ptr->next, memory_order_acquire);
        lfnode_t *next_ptr = (lfnode_t *)lfq_ptr(next);

        lfqueue_stats_t *stats = lfq_stats(q);
        if (!lfq_link_eq(tail, atomic_load_explicit(&q->tail, memory_order_acquire))) {
            if (stats) {
                lfq_stat_inc(&stats->cas_retries);
            }
            continue;
        }

        if (next_ptr == NULL) {
            lfLinkPtrWithABA desired_next = lfq_tagged_ptr(node, lfq_tag_inc(next));
            if (atomic_compare_exchange_weak_explicit(
                    &tail_ptr->next, &next, desired_next,
                    memory_order_release, memory_order_relaxed)) {
                atomic_store_explicit(
                    &node->prev, lfq_tagged_ptr(tail_ptr, lfq_tag_inc(tail)),
                    memory_order_release);
                lfLinkPtrWithABA desired_tail = lfq_tagged_ptr(node, lfq_tag_inc(tail));
                if (atomic_compare_exchange_weak_explicit(
                        &q->tail, &tail, desired_tail,
                        memory_order_release, memory_order_relaxed)) {
                    if (stats) {
                        lfq_stat_inc(&stats->tail_advance);
                    }
                } else {
                    if (stats) {
                        lfq_stat_inc(&stats->cas_retries);
                    }
                }
                if (stats) {
                    lfq_stat_inc(&stats->enqueue_count);
                    uint64_t new_count = atomic_fetch_add_explicit(
                        &stats->current_count, 1, memory_order_relaxed) + 1;
                    lfq_update_max(&stats->max_queue_count, new_count);
                    uint64_t new_storage = atomic_fetch_add_explicit(
                        &stats->current_storage_bytes, node_bytes, memory_order_relaxed) + node_bytes;
                    lfq_update_max(&stats->max_storage_bytes, new_storage);
                }
                lfqueue_node_added_cb cb =
                    atomic_load_explicit(&q->node_added_cb, memory_order_acquire);
                void *context =
                    atomic_load_explicit(&q->node_added_ctx, memory_order_acquire);
                lfqueue_stats_snapshot_t snapshot;
                lfq_stats_snapshot(q, stats, &snapshot);
                lfq_invoke_cb_async(cb, q, &snapshot, context);
                return true;
            }
            if (stats) {
                lfq_stat_inc(&stats->cas_retries);
            }
        } else {
            lfLinkPtrWithABA desired_tail = lfq_tagged_ptr(next_ptr, lfq_tag_inc(tail));
            if (atomic_compare_exchange_weak_explicit(
                    &q->tail, &tail, desired_tail,
                    memory_order_release, memory_order_relaxed)) {
                if (stats) {
                    lfq_stat_inc(&stats->tail_advance);
                }
            } else {
                if (stats) {
                    lfq_stat_inc(&stats->cas_retries);
                }
            }
        }
    }
}

bool lfqueue_try_dequeue(lfqueue_t *q, void **out_data, size_t *out_size) {
    for (;;) {
        lfLinkPtrWithABA head = atomic_load_explicit(&q->head, memory_order_acquire);
        lfLinkPtrWithABA tail = atomic_load_explicit(&q->tail, memory_order_acquire);
        lfnode_t *head_ptr = (lfnode_t *)lfq_ptr(head);
        lfLinkPtrWithABA next =
            atomic_load_explicit(&head_ptr->next, memory_order_acquire);
        lfnode_t *next_ptr = (lfnode_t *)lfq_ptr(next);

        lfqueue_stats_t *stats = lfq_stats(q);
        if (!lfq_link_eq(head, atomic_load_explicit(&q->head, memory_order_acquire))) {
            if (stats) {
                lfq_stat_inc(&stats->cas_retries);
            }
            continue;
        }

        if (next_ptr == NULL) {
            if (stats) {
                lfq_stat_inc(&stats->empty_count);
            }
            return false;
        }

        if (head_ptr == (lfnode_t *)lfq_ptr(tail)) {
            lfLinkPtrWithABA desired_tail = lfq_tagged_ptr(next_ptr, lfq_tag_inc(tail));
            if (atomic_compare_exchange_weak_explicit(
                    &q->tail, &tail, desired_tail,
                    memory_order_release, memory_order_relaxed)) {
                if (stats) {
                    lfq_stat_inc(&stats->tail_advance);
                }
            } else {
                if (stats) {
                    lfq_stat_inc(&stats->cas_retries);
                }
            }
            continue;
        }

        void *payload = NULL;
        if (next_ptr->size > 0) {
            payload = malloc(next_ptr->size);
            if (!payload) {
                return false;
            }
            memcpy(payload, next_ptr->data, next_ptr->size);
        }
        lfLinkPtrWithABA desired_head = lfq_tagged_ptr(next_ptr, lfq_tag_inc(head));
        if (atomic_compare_exchange_weak_explicit(
                &q->head, &head, desired_head,
                memory_order_release, memory_order_relaxed)) {
            if (out_data) {
                *out_data = payload;
            } else if (payload) {
                free(payload);
            }
            if (out_size) {
                *out_size = next_ptr->size;
            }
            atomic_store_explicit(
                &next_ptr->prev, lfq_tagged_ptr(NULL, 1),
                memory_order_release);
            lfq_retire_node(q, head_ptr);
            if (stats) {
                lfq_stat_inc(&stats->dequeue_count);
                lfq_stat_inc(&stats->head_advance);
                uint64_t node_bytes = (uint64_t)(sizeof(lfnode_t) + next_ptr->size);
                atomic_fetch_sub_explicit(&stats->current_count, 1, memory_order_relaxed);
                atomic_fetch_sub_explicit(
                    &stats->current_storage_bytes, node_bytes, memory_order_relaxed);
            }
            return true;
        }
        if (stats) {
            lfq_stat_inc(&stats->cas_retries);
        }
        free(payload);
    }
}
