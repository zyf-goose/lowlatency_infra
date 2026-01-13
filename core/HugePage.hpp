#pragma once
#include "Config.hpp"
#include <numa.h>
#include <numaif.h>
#include <sys/mman.h>
#include <cstddef>
#include <cerrno>
#include <cstring>

namespace Core {
class HugePage {
private:
    static size_t get_hugepage_size() {
        Config& config = Config::instance();
        size_t size = config.get_size("hugepage_size", 2 * 1024 * 1024);
        if (size < 4096) {
            size = 2 * 1024 * 1024;
        }
        return size;
    }

public:
    // Allocates memory using huge pages, rounds up to huge page size
    static void* alloc(size_t size, int node_id = -1) {
        size_t hugepage_size = get_hugepage_size();
        size_t aligned_size = (size + hugepage_size - 1) & ~(hugepage_size - 1);
        
        void* ptr = mmap(nullptr, aligned_size, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_HUGETLB | MAP_POPULATE,
                        -1, 0);
        
        if (ptr != MAP_FAILED) {
            #ifdef __linux__
            // Bind to NUMA node if specified
            if (node_id >= 0 && numa_available() >= 0) {
                unsigned long nodemask = 1UL << node_id;
                unsigned long maxnode = numa_max_node() + 1;
                mbind(ptr, aligned_size, MPOL_BIND, &nodemask, maxnode, 0);
            }
            #endif
            return ptr;
        }
        
        // Fallback to regular pages
        ptr = mmap(nullptr, aligned_size, PROT_READ | PROT_WRITE,
                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_POPULATE,
                  -1, 0);
        
        if (ptr == MAP_FAILED) {
            return nullptr;
        }
        
        #ifdef __linux__
        // Hint for transparent huge pages
        madvise(ptr, aligned_size, MADV_HUGEPAGE);
        #endif
        
        return ptr;
    }
    
    static void free(void* ptr, size_t size) {
        if (ptr) {
            size_t hugepage_size = get_hugepage_size();
            size_t aligned_size = (size + hugepage_size - 1) & ~(hugepage_size - 1);
            munmap(ptr, aligned_size);
        }
    }
};
}
