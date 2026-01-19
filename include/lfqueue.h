#ifndef LFQUEUE_H
#define LFQUEUE_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lfnode lfnode_t;
typedef struct lfqueue lfqueue_t;

// 64-bit tagged pointer with ABA mitigation stored in `overlay.aba_ptr`.
// The `ptr` and `aba` fields are a *bit-level view* of the same 64-bit value.
// - On 64-bit builds we assume 48-bit virtual addresses and use 16 tag bits.
// - On 32-bit builds we use 32 tag bits.
typedef union lfLinkPtrWithABA {
    struct {
#if UINTPTR_MAX == 0xFFFFFFFFu
        uint64_t ptr : 32; // pointer bits (cast to/from `struct lfnode *`)
        uint64_t aba : 32; // ABA counter (incremented on each pointer change)
#else
        uint64_t ptr : 48; // pointer bits (cast to/from `struct lfnode *`)
        uint64_t aba : 16; // ABA counter (incremented on each pointer change)
#endif
    };
    struct {
        uint64_t aba_ptr; // pointer bits + ABA tag overlay
    } overlay;
} lfLinkPtrWithABA;

_Static_assert(sizeof(lfLinkPtrWithABA) == sizeof(uint64_t),
               "lfLinkPtrWithABA must be 64-bit");

struct lfnode {
    _Atomic lfLinkPtrWithABA next;
    _Atomic lfLinkPtrWithABA prev;
    _Atomic lfLinkPtrWithABA retired_next;
    size_t size;
    unsigned char data[];
};

typedef struct {
    _Atomic uint64_t enqueue_count;
    _Atomic uint64_t dequeue_count;
    _Atomic uint64_t empty_count;
    _Atomic uint64_t cas_retries;
    _Atomic uint64_t tail_advance;
    _Atomic uint64_t head_advance;
    _Atomic uint64_t max_queue_count;
    _Atomic uint64_t max_storage_bytes;
    _Atomic uint64_t current_count;
    _Atomic uint64_t current_storage_bytes;
    char name[25];
} lfqueue_stats_t;

typedef struct {
    uint64_t enqueue_count;
    uint64_t dequeue_count;
    uint64_t empty_count;
    uint64_t cas_retries;
    uint64_t tail_advance;
    uint64_t head_advance;
    uint64_t max_queue_count;
    uint64_t max_storage_bytes;
    uint64_t current_count;
    uint64_t current_storage_bytes;
    char name[25];
} lfqueue_stats_snapshot_t;

typedef void (*lfqueue_node_added_cb)(const lfqueue_t *queue,
                                      const lfqueue_stats_snapshot_t *stats,
                                      void *context);

struct lfqueue {
    _Atomic lfLinkPtrWithABA head;
    _Atomic lfLinkPtrWithABA tail;
    _Atomic lfLinkPtrWithABA retired;
    _Atomic lfqueue_stats_t *stats;
    _Atomic lfqueue_node_added_cb node_added_cb;
    _Atomic void *node_added_ctx;
    char name[25];
};

void lfqueue_init(lfqueue_t *q, const char *name);
void lfqueue_destroy(lfqueue_t *q);
void lfqueue_get_stats(const lfqueue_t *q, lfqueue_stats_t *out_stats);
void lfqueue_set_node_added_callback(lfqueue_t *q, lfqueue_node_added_cb cb, void *context);
const char *lfqueue_get_version(void);

bool lfqueue_enqueue_bytes(lfqueue_t *q, const void *data, size_t size);
bool lfqueue_try_dequeue(lfqueue_t *q, void **out_data, size_t *out_size);

#ifdef __cplusplus
}
#endif

#endif
