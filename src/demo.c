#include "lfqueue.h"

#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

enum { PRODUCERS = 10, CONSUMERS = 4, ITEMS_PER_PRODUCER = 1000000 };

typedef struct {
    lfqueue_t *queue;
    int id;
} thread_ctx_t;

static atomic_int produced_count = 0;
static atomic_int consumed_count = 0;

static void *producer_main(void *arg) {
    thread_ctx_t *ctx = (thread_ctx_t *)arg;
    for (int i = 0; i < ITEMS_PER_PRODUCER; ++i) {
        size_t size = (size_t)((rand() % 1000) + 100);
        unsigned char *payload = (unsigned char *)malloc(size);
        if (!payload) {
            abort();
        }
        int value = ctx->id * ITEMS_PER_PRODUCER + i;
        memcpy(payload, &value, sizeof(int));
        memset(payload + sizeof(int), (unsigned char)(value & 0xFF), size - sizeof(int));
        if (!lfqueue_enqueue_bytes(ctx->queue, payload, size)) {
            abort();
        }
        free(payload);
        atomic_fetch_add_explicit(&produced_count, 1, memory_order_relaxed);
    }
    return NULL;
}

static void *consumer_main(void *arg) {
    thread_ctx_t *ctx = (thread_ctx_t *)arg;
    int total = PRODUCERS * ITEMS_PER_PRODUCER;

    while (atomic_load_explicit(&consumed_count, memory_order_acquire) < total) {
        void *data = NULL;
        size_t size = 0;
        if (lfqueue_try_dequeue(ctx->queue, &data, &size)) {
            free(data);
            atomic_fetch_add_explicit(&consumed_count, 1, memory_order_release);
        } else {
            sched_yield();
        }
    }
    return NULL;
}

int main(void) {
    printf("Starting demo...\n");
    printf("PRODUCERS: %d\n", PRODUCERS);
    printf("CONSUMERS: %d\n", CONSUMERS);
    printf("ITEMS_PER_PRODUCER: %d\n", ITEMS_PER_PRODUCER);
    printf("Queue version: %s\n", lfqueue_get_version());
    lfqueue_t queue;
    lfqueue_init(&queue, "demo");

    pthread_t producers[PRODUCERS];
    pthread_t consumers[CONSUMERS];
    thread_ctx_t prod_ctx[PRODUCERS];
    thread_ctx_t cons_ctx[CONSUMERS];

    for (int i = 0; i < PRODUCERS; ++i) {
        prod_ctx[i].queue = &queue;
        prod_ctx[i].id = i;
        if (pthread_create(&producers[i], NULL, producer_main, &prod_ctx[i]) != 0) {
            perror("pthread_create");
            return 1;
        }
    }

    for (int i = 0; i < CONSUMERS; ++i) {
        cons_ctx[i].queue = &queue;
        cons_ctx[i].id = i;
        if (pthread_create(&consumers[i], NULL, consumer_main, &cons_ctx[i]) != 0) {
            perror("pthread_create");
            return 1;
        }
    }

    for (int i = 0; i < PRODUCERS; ++i) {
        pthread_join(producers[i], NULL);
    }

    for (int i = 0; i < CONSUMERS; ++i) {
        pthread_join(consumers[i], NULL);
    }

    printf("Produced: %d\n", atomic_load_explicit(&produced_count, memory_order_relaxed));
    printf("Consumed: %d\n", atomic_load_explicit(&consumed_count, memory_order_relaxed));
    lfqueue_stats_t stats;
    lfqueue_get_stats(&queue, &stats);
    printf("Queue name: %s\n", stats.name);
    printf("Enqueue count: %" PRIu64 "\n",
           atomic_load_explicit(&stats.enqueue_count, memory_order_relaxed));
    printf("Dequeue count: %" PRIu64 "\n",
           atomic_load_explicit(&stats.dequeue_count, memory_order_relaxed));
    printf("Empty count: %" PRIu64 "\n",
           atomic_load_explicit(&stats.empty_count, memory_order_relaxed));
    printf("CAS retries: %" PRIu64 "\n",
           atomic_load_explicit(&stats.cas_retries, memory_order_relaxed));
    printf("Tail advance: %" PRIu64 "\n",
           atomic_load_explicit(&stats.tail_advance, memory_order_relaxed));
    printf("Head advance: %" PRIu64 "\n",
           atomic_load_explicit(&stats.head_advance, memory_order_relaxed));
    printf("Current count: %" PRIu64 "\n",
           atomic_load_explicit(&stats.current_count, memory_order_relaxed));
    printf("Current storage bytes: %" PRIu64 "\n",
           atomic_load_explicit(&stats.current_storage_bytes, memory_order_relaxed));
    printf("Max queue count: %" PRIu64 "\n",
           atomic_load_explicit(&stats.max_queue_count, memory_order_relaxed));
    printf("Max storage bytes: %" PRIu64 "\n",
           atomic_load_explicit(&stats.max_storage_bytes, memory_order_relaxed));

    lfqueue_destroy(&queue);
    return 0;
}
