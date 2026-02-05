// HFT hot-path simulation: SPSC queue between producer and consumer, with deterministic work

#include "core/Init.hpp"
#include "core/SPSCRingBuffer.hpp"
#include "utils/ThreadPinning.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <thread>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386) || defined(_M_IX86)
#include <immintrin.h>
#endif

using Clock = std::chrono::steady_clock;
using Ns = std::chrono::nanoseconds;

constexpr std::size_t kRingCapacity = 1u << 16;
constexpr std::size_t kRingMask = kRingCapacity - 1;

struct Order {
    uint64_t order_id;
    double price;
    int quantity;
};

struct Config {
    uint64_t messages = 5'000'000;
    uint32_t warmup_messages = 200'000;
    uint32_t interval_ns = 0;        // 0 => max throughput
    uint32_t work_iters = 250;        // synthetic CPU work per order
    uint32_t batch = 8;               // producer batch (ignored if interval_ns > 0)
    uint32_t sample_rate = 1'000;     // measure 1 in N messages (0 disables)
    int producer_cpu = 2;
    int consumer_cpu = 3;
};

struct ProducerStats {
    uint64_t produced = 0;
    uint64_t full_spins = 0;
};

struct ConsumerStats {
    uint64_t consumed = 0;
    uint64_t empty_spins = 0;
    uint64_t sink = 0;
    double elapsed_ns = 0.0;
};

inline void cpu_relax() noexcept {
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386) || defined(_M_IX86)
    _mm_pause();
#else
    std::this_thread::yield();
#endif
}

class SpinBarrier {
public:
    explicit SpinBarrier(uint32_t target) : target_(target) {}

    void arrive_and_wait() noexcept {
        const uint32_t gen = generation_.load(std::memory_order_relaxed);
        if (count_.fetch_add(1, std::memory_order_acq_rel) + 1 == target_) {
            count_.store(0, std::memory_order_relaxed);
            generation_.fetch_add(1, std::memory_order_release);
            return;
        }
        while (generation_.load(std::memory_order_acquire) == gen) {
            cpu_relax();
        }
    }

private:
    const uint32_t target_;
    std::atomic<uint32_t> count_{0};
    std::atomic<uint32_t> generation_{0};
};

inline uint64_t now_ns() noexcept {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<Ns>(Clock::now().time_since_epoch()).count());
}

inline void fill_order(Order* slot, uint64_t seq) noexcept {
    const double price = 100.0 + static_cast<double>(seq % 10'000) * 0.0001;
    const int qty = static_cast<int>((seq % 127) + 1);
    new (slot) Order{seq, price, qty};
}

inline uint64_t simulate_work(const Order& o, uint64_t seed, uint32_t iters) noexcept {
    uint64_t x = seed ^ (o.order_id + 0x9E3779B97F4A7C15ULL);
    const uint64_t q = static_cast<uint64_t>(o.quantity);
    const uint64_t p = static_cast<uint64_t>(o.price * 10'000.0);
    for (uint32_t i = 0; i < iters; ++i) {
        x ^= x >> 33;
        x *= 0xff51afd7ed558ccdULL;
        x ^= x >> 33;
        x += (q + i) * 0x9e3779b97f4a7c15ULL;
        x ^= (p + i);
    }
    return x;
}

void print_usage(const char* prog) {
    std::cout
        << "Usage: " << prog << " [options]\n"
        << "  --messages N         total measured messages\n"
        << "  --warmup N           warmup messages (not measured)\n"
        << "  --interval-ns N      producer interval in ns (0 => max)\n"
        << "  --work-iters N       synthetic work iterations per order\n"
        << "  --batch N            producer batch size (ignored if interval-ns > 0)\n"
        << "  --sample-rate N      record 1 in N latencies (0 disables)\n"
        << "  --producer-cpu N     producer CPU id\n"
        << "  --consumer-cpu N     consumer CPU id\n"
        << "  --help               show this message\n";
}

bool parse_u64(const char* s, uint64_t& out) {
    if (!s) {
        return false;
    }
    char* end = nullptr;
    const unsigned long long v = std::strtoull(s, &end, 10);
    if (!end || *end != '\0') {
        return false;
    }
    out = static_cast<uint64_t>(v);
    return true;
}

bool parse_i32(const char* s, int& out) {
    if (!s) {
        return false;
    }
    char* end = nullptr;
    const long v = std::strtol(s, &end, 10);
    if (!end || *end != '\0') {
        return false;
    }
    out = static_cast<int>(v);
    return true;
}

bool parse_args(int argc, char** argv, Config& cfg, bool& show_help) {
    show_help = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--help") {
            print_usage(argv[0]);
            show_help = true;
            return false;
        }
        if (i + 1 >= argc) {
            std::cerr << "Missing value for " << arg << "\n";
            return false;
        }
        const char* val = argv[++i];
        if (arg == "--messages") {
            if (!parse_u64(val, cfg.messages)) return false;
        } else if (arg == "--warmup") {
            uint64_t v = 0;
            if (!parse_u64(val, v)) return false;
            cfg.warmup_messages = static_cast<uint32_t>(v);
        } else if (arg == "--interval-ns") {
            uint64_t v = 0;
            if (!parse_u64(val, v)) return false;
            cfg.interval_ns = static_cast<uint32_t>(v);
        } else if (arg == "--work-iters") {
            uint64_t v = 0;
            if (!parse_u64(val, v)) return false;
            cfg.work_iters = static_cast<uint32_t>(v);
        } else if (arg == "--batch") {
            uint64_t v = 0;
            if (!parse_u64(val, v)) return false;
            cfg.batch = static_cast<uint32_t>(v);
        } else if (arg == "--sample-rate") {
            uint64_t v = 0;
            if (!parse_u64(val, v)) return false;
            cfg.sample_rate = static_cast<uint32_t>(v);
        } else if (arg == "--producer-cpu") {
            if (!parse_i32(val, cfg.producer_cpu)) return false;
        } else if (arg == "--consumer-cpu") {
            if (!parse_i32(val, cfg.consumer_cpu)) return false;
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            return false;
        }
    }
    return true;
}

int main(int argc, char** argv) {
    if (!Core::Init::init("config.ini")) {
        std::cerr << "Failed to initialize infrastructure\n";
        return 1;
    }

    Config cfg;
    bool show_help = false;
    if (!parse_args(argc, argv, cfg, show_help)) {
        return show_help ? 0 : 1;
    }

    if (cfg.batch == 0) {
        cfg.batch = 1;
    }

    using Ring = Core::SPSCRingBuffer<Order, kRingCapacity>;
    Ring ring;
    alignas(64) std::array<uint64_t, kRingCapacity> enqueue_ts{};

    ProducerStats prod_stats;
    ConsumerStats cons_stats;

    const uint32_t effective_batch = (cfg.interval_ns == 0) ? cfg.batch : 1;
    const uint64_t max_samples =
        (cfg.sample_rate == 0) ? 0 : (cfg.messages + cfg.sample_rate - 1) / cfg.sample_rate;
    std::vector<uint64_t> latency_samples;
    latency_samples.resize(static_cast<std::size_t>(max_samples));

    SpinBarrier start_barrier(3);
    SpinBarrier measure_barrier(2);

    std::thread producer([&] {
        Utils::ThreadPinning::pin_to_cpu(cfg.producer_cpu);
        start_barrier.arrive_and_wait();

        uint64_t seq = 0;
        uint64_t warmup_left = cfg.warmup_messages;
        while (warmup_left > 0) {
            std::size_t start_idx = 0;
            const uint32_t request =
                static_cast<uint32_t>(std::min<uint64_t>(effective_batch, warmup_left));
            const std::size_t count = ring.reserve(request, start_idx);
            if (count == 0) {
                ++prod_stats.full_spins;
                cpu_relax();
                continue;
            }
            for (std::size_t i = 0; i < count; ++i) {
                fill_order(ring.get_slot(start_idx + i), seq++);
                --warmup_left;
            }
            ring.publish(start_idx, count);
        }

        measure_barrier.arrive_and_wait();

        uint64_t produced = 0;
        Clock::time_point next_emit = Clock::now();
        while (produced < cfg.messages) {
            if (cfg.interval_ns > 0) {
                next_emit += Ns(cfg.interval_ns);
                while (Clock::now() < next_emit) {
                    cpu_relax();
                }
            }

            std::size_t start_idx = 0;
            const uint64_t remaining = cfg.messages - produced;
            const uint32_t request =
                static_cast<uint32_t>(std::min<uint64_t>(effective_batch, remaining));
            const std::size_t count = ring.reserve(request, start_idx);
            if (count == 0) {
                ++prod_stats.full_spins;
                cpu_relax();
                continue;
            }

            for (std::size_t i = 0; i < count; ++i) {
                const uint64_t msg_seq = seq++;
                Order* slot = ring.get_slot(start_idx + i);
                fill_order(slot, msg_seq);
                if (cfg.sample_rate != 0 && (msg_seq % cfg.sample_rate) == 0) {
                    enqueue_ts[(start_idx + i) & kRingMask] = now_ns();
                }
                ++produced;
            }
            ring.publish(start_idx, count);
        }
        prod_stats.produced = produced;
    });

    std::thread consumer([&] {
        Utils::ThreadPinning::pin_to_cpu(cfg.consumer_cpu);
        start_barrier.arrive_and_wait();

        Order tmp{};
        uint64_t seq = 0;
        uint64_t warmup_left = cfg.warmup_messages;
        while (warmup_left > 0) {
            if (ring.try_pop(tmp)) {
                ++seq;
                --warmup_left;
            } else {
                ++cons_stats.empty_spins;
                cpu_relax();
            }
        }

        measure_barrier.arrive_and_wait();
        const auto t0 = Clock::now();

        std::size_t sample_idx = 0;
        uint64_t remaining = cfg.messages;
        while (remaining > 0) {
            if (ring.try_pop(tmp)) {
                if (cfg.sample_rate != 0 && (seq % cfg.sample_rate) == 0) {
                    const uint64_t end = now_ns();
                    const uint64_t start = enqueue_ts[seq & kRingMask];
                    if (sample_idx < latency_samples.size()) {
                        latency_samples[sample_idx++] = end - start;
                    }
                }

                cons_stats.sink = simulate_work(tmp, cons_stats.sink, cfg.work_iters);
                ++seq;
                ++cons_stats.consumed;
                --remaining;
            } else {
                ++cons_stats.empty_spins;
                cpu_relax();
            }
        }

        const auto t1 = Clock::now();
        cons_stats.elapsed_ns =
            static_cast<double>(std::chrono::duration_cast<Ns>(t1 - t0).count());
        latency_samples.resize(sample_idx);
    });

    start_barrier.arrive_and_wait();
    producer.join();
    consumer.join();

    std::cout << "=== HFT hot-path benchmark ===\n";
    std::cout << "messages:      " << cfg.messages << "\n";
    std::cout << "warmup:        " << cfg.warmup_messages << "\n";
    std::cout << "interval_ns:   " << cfg.interval_ns << "\n";
    std::cout << "work_iters:    " << cfg.work_iters << "\n";
    std::cout << "ring_capacity: " << kRingCapacity << "\n";
    std::cout << "batch:         " << effective_batch << "\n";
    std::cout << "sample_rate:   " << cfg.sample_rate << "\n";
    std::cout << "producer_cpu:  " << cfg.producer_cpu << "\n";
    std::cout << "consumer_cpu:  " << cfg.consumer_cpu << "\n\n";

    if (cons_stats.consumed == 0) {
        std::cout << "No messages consumed.\n";
        return 0;
    }

    const double elapsed_s = cons_stats.elapsed_ns / 1e9;
    const double ns_per_op = cons_stats.elapsed_ns / static_cast<double>(cons_stats.consumed);
    const double mops = cons_stats.consumed / elapsed_s / 1e6;

    std::cout << "consumed:      " << cons_stats.consumed << "\n";
    std::cout << "elapsed_s:     " << elapsed_s << "\n";
    std::cout << "ns_per_op:     " << ns_per_op << "\n";
    std::cout << "Mops:          " << mops << "\n";
    std::cout << "producer_spins:" << prod_stats.full_spins << "\n";
    std::cout << "consumer_spins:" << cons_stats.empty_spins << "\n";
    std::cout << "sink:          " << cons_stats.sink << "\n\n";

    if (!latency_samples.empty()) {
        std::sort(latency_samples.begin(), latency_samples.end());
        const auto n = latency_samples.size();
        const auto p50 = latency_samples[static_cast<std::size_t>(0.50 * (n - 1))];
        const auto p95 = latency_samples[static_cast<std::size_t>(0.95 * (n - 1))];
        const auto p99 = latency_samples[static_cast<std::size_t>(0.99 * (n - 1))];
        const auto min = latency_samples.front();
        const auto max = latency_samples.back();
        long double sum = 0.0L;
        for (uint64_t v : latency_samples) {
            sum += static_cast<long double>(v);
        }
        const double mean = static_cast<double>(sum / latency_samples.size());

        std::cout << "latency_ns (samples=" << latency_samples.size() << ")\n";
        std::cout << "  min:  " << min << "\n";
        std::cout << "  p50:  " << p50 << "\n";
        std::cout << "  p95:  " << p95 << "\n";
        std::cout << "  p99:  " << p99 << "\n";
        std::cout << "  max:  " << max << "\n";
        std::cout << "  mean: " << mean << "\n";
    }

    return 0;
}
