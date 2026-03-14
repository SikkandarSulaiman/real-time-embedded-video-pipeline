#include "master_thread.h"
#include "serial_log.h"
#include "cam_hal.h"

extern volatile uint8_t *current_capture_buf;
static uint8_t init_done = 0;

void CaptureThread(void *argument)
{
    uint32_t start_time = 0;
    HAL_StatusTypeDef status = HAL_ERROR;
    uprintf("%s:%d, Capture Thread Started\r\n", __FILE__, __LINE__);
    
    while (1) {

        /* Wait for start signal from master */
        osEventFlagsWait(master_event_flags, EVT_CAPTURE_START, osFlagsWaitAny, osWaitForever);
        start_time = HAL_GetTick();

        if (init_done == 0 && current_capture_buf != NULL) {
            if (HAL_OK != cam_capture_init(current_capture_buf, FRAME_BUFFER_SIZE)) {
                uprintf("%s:%d, Camera Capture Init Failed\r\n", __FILE__, __LINE__);
                continue;
            }
            init_done = 1;
            uprintf("%s:%d, Camera Capture Initialized\r\n", __FILE__, __LINE__);
        }

        /* Perform capture into current_capture_buf */
        status = cam_capture_yuv422_blocking(current_capture_buf);
        if (HAL_OK == status) {
            /* Invalidate D-Cache so CPU/JPEG MDMA see fresh data from DCMI DMA */
            SCB_InvalidateDCache_by_Addr((uint32_t*)current_capture_buf, FRAME_BUFFER_SIZE);
            // uprintf("%s:%d, Capture: Success\r\n", __FILE__, __LINE__);
        } else {
            uprintf("%s:%d, Capture: Failed, %d\r\n", __FILE__, __LINE__, status);
        }

        uprintf("   [CAPTURE] %lums\r\n", HAL_GetTick() - start_time);
        /* Signal completion to master */
        osEventFlagsSet(master_event_flags, EVT_CAPTURE_DONE);
    }
}
