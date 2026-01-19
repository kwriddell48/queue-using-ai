#include "lfqueue.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static atomic_int produced_count = 0;
static atomic_int consumed_count = 0;

static int parse_count(const char *arg, int *out_count) {
    if (!arg || !out_count) {
        return 0;
    }
    char *end = NULL;
    long value = strtol(arg, &end, 10);
    if (!end || *end != '\0' || value <= 0 || value > INT32_MAX) {
        return 0;
    }
    *out_count = (int)value;
    return 1;
}

int main(int argc, char **argv) {
    printf("Starting simple test...\n");
    printf("Queue version: %s\n", lfqueue_get_version());
    int total_items = 10000;
    if (argc > 1 && !parse_count(argv[1], &total_items)) {
        fprintf(stderr, "Usage: %s [count]\n", argv[0]);
        return 1;
    }

    lfqueue_t queue;
    lfqueue_init(&queue, "simple-test");

    srand(1);
    for (int i = 0; i < total_items; ++i) {
        size_t size = (size_t)(rand() % 256);
        unsigned char *payload = (unsigned char *)malloc(size);
        if (!payload) {
            abort();
        }
        if (size > 0) {
            memset(payload, (unsigned char)(i & 0xFF), size);
        }
        if (!lfqueue_enqueue_bytes(&queue, payload, size)) {
            abort();
        }
        free(payload);
        atomic_fetch_add_explicit(&produced_count, 1, memory_order_relaxed);
    }

    for (int i = 0; i < total_items; ++i) {
        void *data = NULL;
        size_t size = 0;
        if (!lfqueue_try_dequeue(&queue, &data, &size)) {
            abort();
        }
        free(data);
        atomic_fetch_add_explicit(&consumed_count, 1, memory_order_relaxed);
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
