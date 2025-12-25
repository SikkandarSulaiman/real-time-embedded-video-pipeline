#include "master_thread.h"
#include "serial_log.h"
#include "cam_hal.h"
#include "message.h"

static uint8_t init_done = 0;

void CaptureThread(void *argument)
{
    uint32_t start_time = 0;
    uprintf("%s:%d, Capture Thread Started\r\n", __FILE__, __LINE__);
    
    while (1) {
        MSG_T msg;
        /* Wait for command from master */
        if (osMessageQueueGet(capture_msg_queue, &msg, NULL, osWaitForever) != osOK) {
            continue;
        }

        uint8_t *capture_buf = (uint8_t *)msg.val_u32;
        if (capture_buf == NULL) {
            uprintf("%s:%d, Capture: NULL buffer\r\n", __FILE__, __LINE__);
            continue;
        }
        start_time = HAL_GetTick();

        if (init_done == 0) {
            if (HAL_OK != cam_capture_init(capture_buf, FRAME_BUFFER_SIZE)) {
                uprintf("%s:%d, Camera Capture Init Failed\r\n", __FILE__, __LINE__);
                continue;
            }
            init_done = 1;
            uprintf("%s:%d, Camera Capture Initialized\r\n", __FILE__, __LINE__);
        }

        /* Perform capture into buffer supplied by master */
        if (cam_capture_yuv422_blocking(capture_buf) == HAL_OK) {
            /* Invalidate D-Cache so CPU/JPEG MDMA see fresh data from DCMI DMA */
            SCB_InvalidateDCache_by_Addr((uint32_t*)capture_buf, FRAME_BUFFER_SIZE);
            // uprintf("%s:%d, Capture: Success\r\n", __FILE__, __LINE__);
        } else {
            uprintf("%s:%d, Capture: Failed\r\n", __FILE__, __LINE__);
        }

        uprintf("   [CAPTURE] %lums\r\n", HAL_GetTick() - start_time);
        /* Signal completion to master via message queue */
        osMessageQueuePut(master_msg_queue, &msg, 0, osWaitForever);
    }
}
