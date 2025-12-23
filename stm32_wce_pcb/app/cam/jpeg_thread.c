#include "master_thread.h"
#include "serial_log.h"
#include "jpeg_encoder.h"
#include "jpeg.h"

extern uint8_t *current_jpeg_src_buf;
extern uint8_t *current_jpeg_dst_buf;
extern uint32_t current_jpeg_size;
extern JPEG_HandleTypeDef hjpeg;

void JpegThread(void *argument)
{
    uint32_t start_time = 0;
    uprintf("%s:%d, JPEG Thread Started\r\n", __FILE__, __LINE__);

    while (1) {
        /* Wait for start signal from master */
        osEventFlagsWait(master_event_flags, EVT_JPEG_START, osFlagsWaitAny, osWaitForever);
        // uprintf("%s:%d, JPEG: Received Start Signal\r\n", __FILE__, __LINE__);
        start_time = HAL_GetTick();

        /* Perform JPEG compression */
        if (current_jpeg_src_buf != NULL && current_jpeg_dst_buf != NULL) {
            
            /* Invalidate source buffer cache to ensure MDMA reads fresh data */
            SCB_InvalidateDCache_by_Addr((uint32_t*)current_jpeg_src_buf, FRAME_BUFFER_SIZE);
            
            if (JPEG_EncodeImage(&hjpeg, current_jpeg_src_buf, current_jpeg_dst_buf, JPEG_BUFFER_SIZE, &current_jpeg_size) == HAL_OK) {
                /* Clean D-Cache to ensure DMA sees the compressed data */
                SCB_CleanDCache_by_Addr((uint32_t*)current_jpeg_dst_buf, current_jpeg_size);
                // uprintf("%s:%d, JPEG: Success, size: %lu\r\n", __FILE__, __LINE__, current_jpeg_size);
            } else {
                uprintf("%s:%d, JPEG: Failed\r\n", __FILE__, __LINE__);
                current_jpeg_size = 0;
            }
        }

        /* Signal completion to master */
        uprintf("   [JPEG] %lums\r\n", HAL_GetTick() - start_time);
        osEventFlagsSet(master_event_flags, EVT_JPEG_DONE);
    }
}
