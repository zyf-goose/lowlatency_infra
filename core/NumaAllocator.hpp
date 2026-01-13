#pragma once
#include "HugePage.hpp"
#include <numa.h>
#include <sys/mman.h>
#include <cstddef>

namespace Core {
class NumaAllocator {
public:
    // Allocates huge pages on specific NUMA node, falls back to regular pages if needed
    static void* alloc_huge_pages(size_t size, int node_id) {
        if (numa_available() < 0) {
            return HugePage::alloc(size, -1);
        }

        int max_node = numa_max_node();
        if (node_id < 0 || node_id > max_node) {
            node_id = 0;
        }

        void* ptr = HugePage::alloc(size, node_id);
        
        if (!ptr) {
            // Fallback: doesn't guarantee huge pages
            ptr = numa_alloc_onnode(size, node_id);
            #ifdef __linux__
            if (ptr) {
                madvise(ptr, size, MADV_HUGEPAGE);
            }
            #endif
        }
        
        #ifdef __linux__
        // Pre-fault pages (faster than touching all memory)
        if (ptr) {
            madvise(ptr, size, MADV_WILLNEED);
        }
        #endif
        
        return ptr;
    }

    static void free_mem(void* ptr, size_t size) {
        if (!ptr) return;
        
        if (numa_available() < 0) {
            HugePage::free(ptr, size);
        } else {
            // Try numa_free first, fallback to munmap
            numa_free(ptr, size);
        }
    }
};
}
