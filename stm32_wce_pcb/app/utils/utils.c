#include "utils.h"
#include "stm32h7xx_hal.h"

extern TIM_HandleTypeDef htim2;

/* DWT Register for cycle counting (Cortex-M7) */
#define DWT_CONTROL (*(uint32_t*)0xE0001000)
#define DWT_CYCCNT  (*(uint32_t*)0xE0001004)
#define DWT_CONTROL_CYCCNTENA (1UL << 0)

/* STM32H7 CPU frequency in MHz (for cycle-to-time conversion) */
#define CPU_FREQ_MHZ 480

void delay_us(uint32_t us)
{
    __HAL_TIM_SET_COUNTER(&htim2, 0); // Reset the counter    
    while (__HAL_TIM_GET_COUNTER(&htim2) < us); // Wait until the counter reaches the delay
}

/* High-precision timing using DWT cycle counter */
#if TIMING_HIGH_PRECISION
/* Store both start cycles and time to handle overflow gracefully */
typedef struct {
    uint32_t start_cycles;
    uint32_t start_ms;
} timestamp_entry_t;

static timestamp_entry_t timestamp_slots_us[TSLOT_COUNT] = {{0, 0}};

static void dwt_init(void)
{
    /* Enable DWT cycle counter if not already enabled */
    if (!(DWT_CONTROL & DWT_CONTROL_CYCCNTENA)) {
        DWT_CONTROL |= DWT_CONTROL_CYCCNTENA;
    }
}

static uint64_t dwt_get_us(void)
{
    /* STM32H7 runs at 480MHz, so 1 cycle = 1/480MHz = ~2.083ns */
    /* Use uint64_t to get cycles, then convert to microseconds without overflow */
    uint32_t cycles = DWT_CYCCNT;
    uint64_t cycles_64 = (uint64_t)cycles;
    /* Convert cycles to microseconds: (cycles * 1000000) / 480000000 = cycles / 480 */
    return (cycles_64 * 1000000) / (CPU_FREQ_MHZ * 1000000);
}
#else
static uint32_t timestamp_slots[TSLOT_COUNT] = {0};
#endif

void timestamp_mark(TIMESTAMP_SLOTS_T slot)
{
#if ENABLE_TIMING_ANALYSIS
    if (slot < TSLOT_COUNT) {
#if TIMING_HIGH_PRECISION
        static uint32_t init_done = 0;
        if (!init_done) {
            dwt_init();
            init_done = 1;
        }
        /* Store both DWT cycles and HAL tick for overflow detection */
        timestamp_slots_us[slot].start_cycles = DWT_CYCCNT;
        timestamp_slots_us[slot].start_ms = HAL_GetTick();
#else
        timestamp_slots[slot] = HAL_GetTick();
#endif
    }
#endif
}

uint32_t timestamp_get_elapsed(TIMESTAMP_SLOTS_T slot)
{
#if ENABLE_TIMING_ANALYSIS
    if (slot < TSLOT_COUNT) {
#if TIMING_HIGH_PRECISION
        /* Use HAL_GetTick() as fallback if DWT overflowed */
        uint32_t current_ms = HAL_GetTick();
        uint32_t elapsed_ms = current_ms - timestamp_slots_us[slot].start_ms;
        
        /* Get current DWT cycles for higher precision (if no overflow occurred) */
        uint32_t current_cycles = DWT_CYCCNT;
        uint32_t start_cycles = timestamp_slots_us[slot].start_cycles;
        
        /* If DWT didn't overflow and time is short (<1s), use DWT for better precision */
        if (current_cycles >= start_cycles && elapsed_ms < 1000) {
            uint32_t delta_cycles = current_cycles - start_cycles;
            /* Convert cycles to milliseconds with better precision: 
               (cycles * 1000) / (480MHz) = (cycles * 1000) / 480000000 */
            uint64_t delta_ms_scaled = ((uint64_t)delta_cycles * 1000);
            uint32_t delta_ms = (uint32_t)(delta_ms_scaled / (CPU_FREQ_MHZ * 1000000));
            
            /* Return DWT-based measurement if valid, otherwise HAL tick */
            return (delta_ms > 0) ? delta_ms : elapsed_ms;
        }
        
        /* Fall back to HAL_GetTick() if overflow detected or long time has passed */
        return elapsed_ms;
#else
        uint32_t current_tick = HAL_GetTick();
        uint32_t elapsed = current_tick - timestamp_slots[slot];
        return elapsed;
#endif
    }
#endif
    return 0;
}
uint32_t timestamp_get_elapsed_us(TIMESTAMP_SLOTS_T slot)
{
#if ENABLE_TIMING_ANALYSIS
    if (slot < TSLOT_COUNT) {
#if TIMING_HIGH_PRECISION
        /* Use HAL_GetTick() as fallback if DWT overflowed */
        uint32_t current_ms = HAL_GetTick();
        uint32_t elapsed_ms = current_ms - timestamp_slots_us[slot].start_ms;
        
        /* Get current DWT cycles for higher precision (if no overflow occurred) */
        uint32_t current_cycles = DWT_CYCCNT;
        uint32_t start_cycles = timestamp_slots_us[slot].start_cycles;
        
        /* If DWT didn't overflow and time is short (<1s), use DWT for better precision */
        if (current_cycles >= start_cycles && elapsed_ms < 1000) {
            uint32_t delta_cycles = current_cycles - start_cycles;
            /* Convert cycles to microseconds with precision: 
               (cycles * 1000000) / 480000000 = cycles / 480 */
            uint64_t delta_us = ((uint64_t)delta_cycles * 1000000) / (CPU_FREQ_MHZ * 1000000);
            
            /* Return DWT-based measurement if valid, otherwise HAL tick */
            return (delta_us > 0) ? (uint32_t)delta_us : (elapsed_ms * 1000);
        }
        
        /* Fall back to HAL_GetTick() if overflow detected or long time has passed */
        return elapsed_ms * 1000;  /* Convert ms to us */
#else
        uint32_t current_tick = HAL_GetTick();
        uint32_t elapsed = current_tick - timestamp_slots[slot];
        return elapsed * 1000;  /* Convert ms to us */
#endif
    }
#endif
    return 0;
}