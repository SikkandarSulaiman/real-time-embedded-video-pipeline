#ifndef __UTILS_H__
#define __UTILS_H__
 
#include "stdint.h"

/* ============ Timing Analysis Configuration ============ */
#define ENABLE_TIMING_ANALYSIS          1   /* Master enable/disable for all timing measurements */
#define TIMING_DEBUG_VERBOSE            1   /* Enable verbose timing debug output per-frame */
#define TIMING_CRITICAL_PATH            1   /* Track only critical path: DCMI capture + JPEG encoding */
#define TIMING_HIGH_PRECISION           1   /* Use DWT cycle counter for microsecond-level precision */
/* ======================================================== */

typedef enum {
    /* DCMI Capture Timing */
    TSLOT_DCMI_CAPTURE_START = 0,       /* Start of DCMI capture phase (right before dcmi_start) */
    TSLOT_DCMI_CAPTURE_END,             /* End of DCMI capture (when frame ready interrupt fires) */
    
    /* YUV to MCU Chunk Conversion Timing */
    TSLOT_YUV_TO_MCU_START,             /* Start of YUV422 to MCU chunk conversion */
    TSLOT_YUV_TO_MCU_END,               /* End of YUV422 to MCU chunk conversion */
    
    /* JPEG Encoding Timing */
    TSLOT_HW_JPEG_ENC_START,            /* Start of HW JPEG encoding phase */
    TSLOT_HW_JPEG_ENC_END,              /* End of HW JPEG encoding phase */
    
    /* SPI Transmission Timing */
    TSLOT_SPI_TX_START,                 /* Start of SPI frame transmission */
    TSLOT_SPI_TX_END,                   /* End of SPI frame transmission */
    
    /* Legacy slots (kept for compatibility) */
    TSLOT_DCMI_CAPTURE_0 = TSLOT_DCMI_CAPTURE_START,
    TSLOT_DCMI_CAPTURE_1 = TSLOT_DCMI_CAPTURE_END,
    TSLOT_MCU_CONVERSION = TSLOT_YUV_TO_MCU_START,
    TSLOT_HW_JPEG_ENCODING = TSLOT_HW_JPEG_ENC_START,
    
    TSLOT_COUNT
} TIMESTAMP_SLOTS_T;

#define delay_ms HAL_Delay

void delay_us(uint32_t us);
void timestamp_mark(TIMESTAMP_SLOTS_T slot);
uint32_t timestamp_get_elapsed(TIMESTAMP_SLOTS_T slot);
uint32_t timestamp_get_elapsed_us(TIMESTAMP_SLOTS_T slot);  /* Get elapsed time in microseconds */

#endif // __UTILS_H__