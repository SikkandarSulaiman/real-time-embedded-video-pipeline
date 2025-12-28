#ifndef CACHE_UTILS_H
#define CACHE_UTILS_H

#include <stdint.h>

/* Clean (write-back) a range from D-Cache if enabled */
void cache_dcache_clean_range(const void *addr, uint32_t size);

/* Invalidate a range from D-Cache if enabled */
void cache_dcache_invalidate_range(const void *addr, uint32_t size);

/* Clean+invalidate a range from D-Cache if enabled */
void cache_dcache_clean_invalidate_range(const void *addr, uint32_t size);

#endif /* CACHE_UTILS_H */
