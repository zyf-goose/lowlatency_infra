# Low-Latency Infrastructure

Lightweight building blocks for a low-latency C++ stack (memory pool, SPSC ring buffer, pipeline-friendly deallocation, and thread pinning). Designed for quant/infra interview projects where simplicity and predictable performance matter.

## Components
- Memory pool: Huge-page friendly slab allocator with thread-local caches and cross-thread return path (`core/GlobalSlabAllocator.hpp`, `core/ThreadLocalCache.hpp`).
- Ring buffer: Single-producer/single-consumer ring with sequence-numbered slots and batch publish (`core/SPSCRingBuffer.hpp`).
- Pipeline deallocation: Queue to batch handoff frees between pipeline stages (`core/PipelineDeallocQueue.hpp`).
- Thread pinning: Basic CPU pinning helpers (`utils/ThreadPinning.hpp`).
- Config: INI loader used to tune sizes without recompiling (`config.ini`, `core/Config.hpp`, `core/Init.hpp`).

## Build
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/example_app
```

Dependencies: a C++17 compiler and pthreads. NUMA support is optional; if `libnuma` is present CMake defines `HAVE_NUMA` and binds allocations to NUMA nodes. Without it, the code falls back to single-node behavior and still builds.

## Configuration
Tune allocator sizes in `config.ini`:
- `slab_size`: bytes per slab pulled from the OS (default 2MB)
- `batch_size`: nodes fetched per global allocation (default 64)
- `max_cache_size`: thread-local cache cap before returning half to the global pool (default 128)
- `hugepage_size`: page size to align allocations (default 2MB)

`Core::Init::init("config.ini")` loads the file at startup; defaults are used if the file is missing.

## Example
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
