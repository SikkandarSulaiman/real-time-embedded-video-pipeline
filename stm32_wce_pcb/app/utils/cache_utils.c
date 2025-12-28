#include "cache_utils.h"
#include "stm32h7xx.h"

/* Align operations to cache-line boundaries */
static inline void *align_down(const void *addr, uint32_t align)
{
    return (void *)(((uint32_t)addr) & ~(align - 1U));
}

static inline uint32_t align_range(const void *addr, uint32_t size, uint32_t align)
{
    uint32_t start = (uint32_t)align_down(addr, align);
    uint32_t end = ((uint32_t)addr + size + align - 1U) & ~(align - 1U);
    return end - start;
}

void cache_dcache_clean_range(const void *addr, uint32_t size)
{
    if ((SCB->CCR & SCB_CCR_DC_Msk) == 0U || size == 0U) {
        return;
    }
    const uint32_t cache_line = 32U;
    uint32_t start = (uint32_t)align_down(addr, cache_line);
    uint32_t len = align_range(addr, size, cache_line);
    SCB_CleanDCache_by_Addr((uint32_t *)start, len);
}

void cache_dcache_invalidate_range(const void *addr, uint32_t size)
{
    if ((SCB->CCR & SCB_CCR_DC_Msk) == 0U || size == 0U) {
        return;
    }
    const uint32_t cache_line = 32U;
    uint32_t start = (uint32_t)align_down(addr, cache_line);
    uint32_t len = align_range(addr, size, cache_line);
    SCB_InvalidateDCache_by_Addr((uint32_t *)start, len);
}

void cache_dcache_clean_invalidate_range(const void *addr, uint32_t size)
{
    if ((SCB->CCR & SCB_CCR_DC_Msk) == 0U || size == 0U) {
        return;
    }
    const uint32_t cache_line = 32U;
    uint32_t start = (uint32_t)align_down(addr, cache_line);
    uint32_t len = align_range(addr, size, cache_line);
    SCB_CleanInvalidateDCache_by_Addr((uint32_t *)start, len);
}
