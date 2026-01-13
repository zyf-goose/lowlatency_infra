#pragma once
#include <pthread.h>
#include <sched.h>

namespace Utils {

class ThreadPinning {
public:
    static bool pin_to_cpu(int cpu_id) {
        cpu_set_t cpuset;
        CPU_ZERO(&cpuset);
        CPU_SET(cpu_id, &cpuset);
        
        pthread_t thread = pthread_self();
        int ret = pthread_setaffinity_np(thread, sizeof(cpu_set_t), &cpuset);
        return ret == 0;
    }

    static int get_current_cpu() {
        return sched_getcpu();
    }
};

} // namespace Utils
