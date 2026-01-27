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
`app/example_usage.cpp` shows thread pinning, per-thread allocations, and pipeline deallocation of an `Order` object.
