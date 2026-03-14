# Low-Latency Infrastructure

Lightweight building blocks for a low-latency C++ stack: a segregated slab allocator, an SPSC ring buffer, pipeline-friendly deallocation, and CPU pinning helpers. The code is aimed at quant/infra interview projects where deterministic behavior and benchmarkability matter more than feature breadth.

## Components
- Memory pool: non-templated thread-local size-class cache backed by a central slab allocator. Local hit path is pointer-only; central refill/drain is batched and mutex-protected (`core/ThreadLocalCache.hpp`, `core/GlobalSlabAllocator.hpp`).
- Ring buffer: single-producer/single-consumer ring with sequence-numbered slots and batch publish (`core/SPSCRingBuffer.hpp`).
- Pipeline deallocation: typed queue for passing frees downstream-to-upstream while routing actual returns through the raw cache API (`core/PipelineDeallocQueue.hpp`).
- Thread pinning: basic CPU affinity helpers (`utils/ThreadPinning.hpp`).
- Config: INI loader used to tune allocator sizing without recompiling (`config.ini`, `core/Config.hpp`, `core/Init.hpp`).

## Allocator Model
The allocator is now segregated by power-of-two size class:
- `Core::ThreadLocalCache` is a single non-template cache per thread.
- `allocate(size)` and `deallocate(ptr, size)` operate on raw storage. Callers pass `sizeof(T)` and own placement new / explicit destruction.
- `GlobalSlabAllocator` keeps one central free list per `(node_id, size_class)`, so pools do not mix slot sizes.
- `slot_size = next_power_of_two(max(requested_size, sizeof(Node)))`, which is enough for `Node` overlay and for object alignment when callers pass `sizeof(T)`.

Example:
```cpp
void* storage = Core::ThreadLocalCache::allocate(sizeof(Order));
Order* order = new (storage) Order{123, 101.25, 10};

order->~Order();
Core::ThreadLocalCache::deallocate(order, sizeof(Order));
```

Cross-thread returns use `deallocate_cross_thread(ptr, sizeof(T))`. Benchmarks and tests can drain one class with `flush_size_class(sizeof(T))` or all local classes with `flush_all()`.

## Build
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/example_app
./build/benchmark_cache
./build/benchmark_spsc
```

Dependencies:
- C++17 compiler
- pthreads
- `libnuma` development package (`CMakeLists.txt` currently requires it at configure time)

## Configuration
Tune allocator sizes in `config.ini`:
- `slab_size`: bytes per slab pulled from the OS (default 2 MB)
- `batch_size`: slots fetched per global refill (default 64)
- `max_cache_size`: per-thread, per-size-class local cache cap before returning half to global (default 128)
- `hugepage_size`: page size used by the huge-page allocator (default 2 MB)

`Core::Init::init("config.ini")` loads the file at startup. If the file is missing, defaults are used.

## Example App
`app/example.cpp` is a hot-path HFT simulation: a producer thread publishes `Order` data into an SPSC ring at a configurable batch interval, and a consumer thread performs CPU-bound work and forwards to a fake next stage. It reports throughput, latency samples, queue depth samples, backpressure wait time, and sampled enqueue/dequeue/work timing breakdowns. It also checks whether producer/consumer CPUs share a physical core.

Run:
```bash
./build/example_app
```

Sample result:
```
Loaded configuration from: config.ini
CPU topology: producer (pkg 0, core 1), consumer (pkg 0, core 4)
=== HFT hot-path benchmark ===
messages:      50000000
warmup:        200000
interval_ns:   200
work_iters:    5
ring_capacity: 65536
batch:         8
sample_rate:   1000
depth_sample:  2000
profile_rate:  1000
producer_cpu:  2
consumer_cpu:  8

consumed:      50000000
elapsed_s:     1.25
ns_per_op:     25
Mops:          40
producer_spins:0
producer_full_events: 0
enqueue_commit_ns_avg: 9.11188
consumer_spins:24578674
consumer_empty_events: 5134869
consumer_empty_wait_ns_avg: 105.059
dequeue_ns_avg: 33.3743
work_ns_avg:   24.2864
sink:          17188035347025253841

latency_ns (samples=50000)
  min:  86
  p50:  146
  p95:  1469
  p99:  15040
  p999:  70298
  max:  125764
  mean: 724.606
queue_depth (samples=25000)
  min:  7
  p50:  7
  p95:  127
  p99:  783
  p999:  3063
  max:  4959
  mean: 42.072
```

## Benchmarks
- `benchmark_cache`: exercises the raw size-class cache with cache-hit, cache-miss, single-size mixed, and mixed-size workloads.
- `benchmark_spsc`: measures the standalone SPSC ring buffer throughput.
