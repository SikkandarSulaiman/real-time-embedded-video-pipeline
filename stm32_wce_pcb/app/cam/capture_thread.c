#include "master_thread.h"
#include "serial_log.h"
#include "cam_hal.h"
#include "message.h"
#include "cache_utils.h"

static uint8_t init_done = 0;

void CaptureThread(void *argument)
{
    uint32_t start_time = 0;
    uint8_t *capture_buf = NULL;
    uprintf("%s:%d, Capture Thread Started\r\n", __FILE__, __LINE__);
    
    while (1) {
        MSG_T msg;
        /* Wait for command from master */
        if (osMessageQueueGet(capture_msg_queue, &msg, NULL, osWaitForever) != osOK) {
            continue;
        }
        start_time = HAL_GetTick();

        capture_buf = msg.buf.addr;
        if (capture_buf == NULL) {
            uprintf("%s:%d, Capture: NULL buffer\r\n", __FILE__, __LINE__);
            msg.ack = -1; /* indicate failure */
            osMessageQueuePut(master_msg_queue, &msg, 0, osWaitForever);
            continue;
        }

        if (init_done == 0) {
            (void)cam_capture_init(capture_buf, FRAME_BUFFER_SIZE);
            init_done = 1;
            uprintf("%s:%d, Camera Capture Initialized\r\n", __FILE__, __LINE__);
        }

        /* Perform capture into buffer supplied by master */
        if (cam_capture_yuv422_blocking(capture_buf) == HAL_OK) {
            /* Invalidate D-Cache so CPU/JPEG MDMA see fresh data from DCMI DMA */
            cache_dcache_invalidate_range(capture_buf, FRAME_BUFFER_SIZE);
        } else {
            uprintf("%s:%d, Capture: Failed\r\n", __FILE__, __LINE__);
            msg.ack = -1; /* indicate failure */
            osMessageQueuePut(master_msg_queue, &msg, 0, osWaitForever);
            continue;
        }

        uprintf("   [CAPTURE] %lums\r\n", HAL_GetTick() - start_time);
        osMessageQueuePut(master_msg_queue, &msg, 0, osWaitForever);
    }
}
