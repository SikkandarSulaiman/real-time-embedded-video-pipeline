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
            /* Snapshot volatile pointers to local variables */
            uint8_t *src_buf = (uint8_t *)current_jpeg_src_buf;
            uint8_t *dst_buf = (uint8_t *)current_jpeg_dst_buf;
            
            /* Clear 20KB buffer before encoding to ensure padding is zeros (prevents false JPEG markers) */
            memset(dst_buf, 0, 20480);
            
            if (JPEG_EncodeImage(&hjpeg, src_buf, dst_buf, JPEG_BUFFER_SIZE, &current_jpeg_size) == HAL_OK) {
                /* STRONG barriers: Ensure MDMA writes flushed from write buffers and visible across bus matrix */
                __DSB();  // Data Synchronization Barrier - flush write buffers
                __DMB();  // Data Memory Barrier - ensure memory transactions ordered
                __ISB();  // Instruction Synchronization Barrier - flush pipeline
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
