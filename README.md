# Lock-free FIFO queue (C11)

This is a lock-free MPMC FIFO queue implemented in C11 using Cygwin-friendly
atomics and pthreads. It uses a tagged-pointer ABA mitigation scheme and a
doubly linked list (each node stores `next` and `prev` pointers).

## Build (Cygwin)

```sh
build.bat
```

Or build directly with gcc:

```sh
gcc -std=c11 -O2 -Wall -Wextra -pthread -Iinclude src/lfqueue.c src/demo.c -o demo.exe
gcc -std=c11 -O2 -Wall -Wextra -pthread -Iinclude src/lfqueue.c src/simple_test.c -o simple_test.exe
```

## Demos

- `demo.exe` runs the multi-producer/multi-consumer example.
- `simple_test.exe [count]` runs the single-threaded test (default 10000).

## Notes

- Tagged-pointer ABA mitigation assumes 64-bit pointers use 48-bit virtual
  addresses. On 32-bit builds, the tag lives in the upper 32 bits of a 64-bit
  word.
- Nodes are retired to an internal list and freed in `lfqueue_destroy`. This
  avoids freeing nodes while other threads may still read them.
- The `prev` pointer is maintained for doubly linked list requirements but is
  not used by the lock-free FIFO algorithm.

## API notes

- `lfqueue_enqueue_bytes(q, data, size)` copies `size` bytes into the node.
- `lfqueue_try_dequeue(q, &data, &size)` allocates and returns a copy of the
  payload; caller must `free(data)` when done.
- Stats are returned via `lfqueue_get_stats()`:
  `enqueue_count`, `dequeue_count`, `empty_count`, `cas_retries`,
  `tail_advance`, `head_advance`, `current_count`, `current_storage_bytes`,
  `max_queue_count`, `max_storage_bytes`, and `name`.
- `lfqueue_set_node_added_callback()` registers an async callback and context.
- `lfqueue_get_version()` returns the build-time version string.
