# Documentation: `lfqueue.c` and `lfqueue.h`

This document provides a detailed analysis of the lock-free MPMC FIFO queue
implementation in `src/lfqueue.c` and its public interface in
`include/lfqueue.h`.

## High-Level Overview

The implementation provides a lock-free, multi-producer/multi-consumer FIFO
queue with:
- A tagged-pointer ABA mitigation scheme on 64-bit atomics.
- Per-queue statistics tracked via atomics.
- An optional async callback invoked when a node is enqueued.
- Byte-oriented enqueue/dequeue APIs that copy payload data.

The queue is built around a linked list with a dummy node, and uses C11 atomics
for all shared state.

## Public API (`include/lfqueue.h`)

### Types

**`lfLinkPtrWithABA`**
- A 64-bit tagged pointer union that overlays pointer bits with an ABA counter.
- On 64-bit builds: 48-bit pointer + 16-bit ABA tag.
- On 32-bit builds: 32-bit pointer + 32-bit ABA tag.
- `_Static_assert` ensures the union is exactly 64 bits.

**`struct lfnode`**
- Intrusive node containing:
  - Atomic `next` and `prev` tagged pointers.
  - Atomic `retired_next` for the retire list.
  - `size` and a flexible `data[]` payload.

**`lfqueue_stats_t`**
- Per-queue atomic counters:
  - `enqueue_count`, `dequeue_count`, `empty_count`
  - `cas_retries`, `tail_advance`, `head_advance`
  - `max_queue_count`, `max_storage_bytes`
  - `current_count`, `current_storage_bytes`
  - `name[25]`

**`lfqueue_stats_snapshot_t`**
- Non-atomic snapshot form of stats, used for callbacks.

**`lfqueue_node_added_cb`**
- Callback signature:
  `void (*)(const lfqueue_t *queue,
            const lfqueue_stats_snapshot_t *stats,
            void *context);`

**`struct lfqueue`**
- Atomic tagged pointers: `head`, `tail`, `retired`.
- Atomic pointer to `lfqueue_stats_t` (`stats`).
- Atomic callback pointer and context.
- `name[25]`.

### Functions

- `lfqueue_init(lfqueue_t *q, const char *name)`
  - Initializes queue with a dummy node and allocated stats block.
- `lfqueue_destroy(lfqueue_t *q)`
  - Frees all nodes and stats.
- `lfqueue_get_stats(const lfqueue_t *q, lfqueue_stats_t *out_stats)`
  - Reads the current stats into `out_stats`.
- `lfqueue_set_node_added_callback(lfqueue_t *q, lfqueue_node_added_cb cb, void *context)`
  - Registers async enqueue callback and context.
- `lfqueue_get_version(void)`
  - Returns build-time version string from `__DATE__ " " __TIME__`.
- `lfqueue_enqueue_bytes(lfqueue_t *q, const void *data, size_t size)`
  - Enqueues a copy of `size` bytes.
- `lfqueue_try_dequeue(lfqueue_t *q, void **out_data, size_t *out_size)`
  - Dequeues a copy of the payload, returns it via `out_data`.

## Core Implementation (`src/lfqueue.c`)

### Tagged Pointer Helpers

- `lfq_tag_mask()` and `lfq_ptr_mask()` compute masks for the ABA tag and
  pointer bits.
- `lfq_tagged_ptr(ptr, aba)` composes a tagged pointer.
- `lfq_ptr(tagged)` extracts the raw pointer.
- `lfq_tag(tagged)` extracts the ABA counter.
- `lfq_tag_inc(tagged)` increments the ABA tag with wrap.
- `lfq_link_eq(a, b)` compares tagged pointer equality.

These helpers are used for all atomic pointer updates to mitigate ABA issues
by incorporating a version tag into the pointer value.

### Statistics Helpers

- `lfq_stat_inc(counter)` increments a stat counter (relaxed).
- `lfq_update_max(max_value, candidate)` updates max if `candidate` is larger,
  using a CAS loop.
- `lfq_stats(q)` loads the `lfqueue_stats_t *` atomically.

### Version Function

- `lfqueue_get_version()` returns the build time/version as a string literal
  (`__DATE__ " " __TIME__`).

### Async Callback Infrastructure

When a node is successfully enqueued, the implementation can invoke a user
callback on a detached pthread:

- `lfq_cb_task_t` bundles:
  - callback function
  - queue pointer
  - a snapshot of stats
  - user context pointer
- `lfq_cb_thread()` is the thread entry point; it frees the task and calls the
  callback.
- `lfq_stats_snapshot()` creates a non-atomic copy of stats + queue name for
  safe asynchronous use.
- `lfq_invoke_cb_async()` creates the thread or falls back to synchronous
  invocation if allocation or thread creation fails.

### Node Allocation

`lfq_node_create(data, size)`:
- Allocates one block for `lfnode_t + payload`.
- Initializes `next`, `prev`, `retired_next` to null tagged pointers.
- Copies payload into the flexible array if `size > 0`.

### Retire List

`lfq_retire_node()`:
- Pushes old nodes onto the `q->retired` list using a CAS loop.
- The list is freed in `lfqueue_destroy()`.

This avoids immediate freeing while other threads may still hold references.

## Queue Lifecycle

### `lfqueue_init()`
- Clears the queue struct.
- Creates a dummy node (empty payload).
- Allocates and zeros the `lfqueue_stats_t` block.
- Initializes `head`, `tail`, and `retired`.
- Stores the stats pointer atomically.
- Sets callback pointers to null.
- Copies `name` into `q->name` (truncated safely).

### `lfqueue_destroy()`
- Walks the list starting at `head` and frees all nodes.
- Walks the `retired` list and frees any retired nodes.
- Atomically exchanges `q->stats` with `NULL` and frees stats.

## Enqueue Path

### Validation

`lfqueue_enqueue_bytes()` returns `false` when:
- `q` is `NULL`
- `size < 1`
- `data == NULL` when `size > 0`

### Algorithm Summary

The enqueue logic follows the common Michael-Scott queue structure:
- Load `tail` and `tail->next`.
- If `tail` changed, retry (CAS retry stat increment).
- If `tail->next` is `NULL`, attempt to link the new node.
  - On success:
    - set `node->prev`
    - advance `tail` (best-effort)
    - update stats:
      - increment `enqueue_count`
      - increment `current_count`
      - update `max_queue_count`
      - increment `current_storage_bytes`
      - update `max_storage_bytes`
    - take a stats snapshot and invoke async callback
    - return `true`
  - On failure: increment CAS retry count and loop
- If `tail->next` is not `NULL`, attempt to advance `tail` (helping).

All pointer updates use tagged pointers with ABA tag increments.

## Dequeue Path

### Algorithm Summary

`lfqueue_try_dequeue()`:
- Load `head`, `tail`, `head->next`.
- If `head` changed, retry.
- If `head->next` is `NULL`, queue is empty:
  - increment `empty_count`
  - return `false`
- If `head == tail`, try to advance `tail` (helping) and retry.
- Otherwise:
  - Copy payload from `next` into a new buffer (malloc).
  - CAS `head` to `next`.
  - On success:
    - return payload + size to caller
    - null out `next->prev`
    - retire the old head node
    - update stats:
      - increment `dequeue_count`
      - increment `head_advance`
      - decrement `current_count`
      - decrement `current_storage_bytes`
    - return `true`
  - On failure:
    - increment `cas_retries`
    - free the payload copy
    - retry

## Memory Ownership and Safety

- Enqueue copies the provided buffer into the node.
- Dequeue allocates a new buffer for the payload and returns ownership to the
  caller; the caller must `free()` it.
- Nodes are retired and freed during `lfqueue_destroy()`.
- The queue is safe for MPMC usage under C11 atomic semantics.

## Stats Semantics

Counters are updated with relaxed atomics:
- `current_count` and `current_storage_bytes` track live queued items.
- `max_queue_count` and `max_storage_bytes` track historical maxima.
- `cas_retries`, `tail_advance`, and `head_advance` are contention indicators.
- `empty_count` increments when a dequeue finds the queue empty.

`lfqueue_get_stats()` loads stats into the output struct and copies the queue
name. If `q` or `stats` is `NULL`, it zeros the counters and returns.

## Concurrency Notes

- The code assumes lock-free 64-bit atomics (`ATOMIC_LLONG_LOCK_FREE == 2`).
- ABA mitigation is provided via tagged pointers on all pointer updates.
- The callback is invoked asynchronously in a detached thread, so callback
  implementations must be thread-safe and tolerate concurrent invocations.
- The stats snapshot passed to callbacks is safe to read without atomics.

## Limitations and Considerations

- No explicit memory reclamation beyond retiring nodes and freeing on destroy.
  Long-lived queues with high churn may accumulate retired nodes until
  destruction.
- `name` is stored in a fixed 25-byte buffer and is truncated if longer.
- The enqueue callback is invoked after successful enqueue, but the queue may
  immediately change due to other threads.
- The API does not provide blocking dequeue or capacity limits.

## File Relationships

- `include/lfqueue.h` defines public types and functions.
- `src/lfqueue.c` implements all internal logic and uses the C11 atomic API.
- Demo programs (`src/demo.c`, `src/simple_test.c`) exercise the API but are
  not part of the core queue implementation.
