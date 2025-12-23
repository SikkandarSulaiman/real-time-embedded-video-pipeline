#include "master_thread.h"
#include "serial_log.h"
#include "jpeg_encoder.h"
#include "jpeg.h"

extern volatile uint8_t *current_jpeg_src_buf;
extern volatile uint8_t *current_jpeg_dst_buf;
extern volatile uint32_t current_jpeg_size;
extern JPEG_HandleTypeDef hjpeg;

void JpegThread(void *argument)
{
    uint32_t start_time = 0;;
    uprintf("%s:%d, JPEG Thread Started\r\n", __FILE__, __LINE__);

    while (1) {
        /* Wait for start signal from master */
        osEventFlagsWait(master_event_flags, EVT_JPEG_START, osFlagsWaitAny, osWaitForever);
        start_time = HAL_GetTick();

        /* Perform JPEG compression */
        if (current_jpeg_src_buf != NULL && current_jpeg_dst_buf != NULL) {
            
            /* Invalidate source buffer cache to ensure MDMA reads fresh data */
            SCB_InvalidateDCache_by_Addr((uint32_t*)current_jpeg_src_buf, FRAME_BUFFER_SIZE);
            
            if (JPEG_EncodeImage(&hjpeg, current_jpeg_src_buf, current_jpeg_dst_buf, JPEG_BUFFER_SIZE, &current_jpeg_size) == HAL_OK) {
                /* No cache operation - MDMA writes directly to memory, bypassing cache */
                // uprintf("%s:%d, JPEG: Success, size: %lu\r\n", __FILE__, __LINE__, current_jpeg_size);
            } else {
                uprintf("%s:%d, JPEG: Failed\r\n", __FILE__, __LINE__);
                current_jpeg_size = 0;
            }
        }

        uprintf("   [JPEG] %lums\r\n", HAL_GetTick() - start_time);
        /* Signal completion to master */
        osEventFlagsSet(master_event_flags, EVT_JPEG_DONE);
    }
}
