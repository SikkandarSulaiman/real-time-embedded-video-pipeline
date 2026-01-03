#include "master_thread.h"
#include "serial_log.h"
#include "ov5640.h"
#include "cam_hal.h"
#include "ov5640_hal_adapter.h"
#include "utils.h"
#include "message.h"
#include <string.h>

extern TIM_HandleTypeDef htim2;

osEventFlagsId_t master_event_flags = NULL;
osMessageQueueId_t master_msg_queue = NULL;
osMessageQueueId_t capture_msg_queue = NULL;
osMessageQueueId_t jpeg_msg_queue = NULL;
osMessageQueueId_t tx_msg_queue = NULL;

__attribute__((section(".raw_buffers"), aligned(32))) uint8_t framebuffer[FRAME_BUFFER_COUNT][FRAME_BUFFER_SIZE];
// __attribute__((section(".raw_buffers"), aligned(32))) uint8_t jpeg_buffer_mem0[JPEG_BUFFER_SIZE];
// __attribute__((section(".raw_buffers"), aligned(32))) uint8_t jpeg_buffer_mem1[JPEG_BUFFER_SIZE];
__attribute__((section(".raw_buffers"), aligned(32))) uint8_t jpeg_buffer[JPEG_BUFFER_COUNT][JPEG_BUFFER_SIZE];
// uint8_t *jpeg_buffer[JPEG_BUFFER_COUNT] = {jpeg_buffer_mem0, jpeg_buffer_mem1};
uint32_t jpeg_sizes[JPEG_BUFFER_COUNT] = {0};
static volatile uint8_t current_cycle_tag = 0;

/* Thread State Machine */
#define PIPELINE_CYCLE_MS  osWaitForever

/* Pipeline buffer assignments - rotated each cycle */
static uint32_t cycle_num = 0;

static void Camera_Init_Sequence(void)
{
    HAL_TIM_Base_Start(&htim2);

    ov5640_hw_init();
    while (ov5640_init())
    {
        uprintf("%s:%d, OV5640 init failed, retrying...\r\n", __FILE__, __LINE__);
        HAL_Delay(1000);
    }

    ov5640_yuv422_mode();
    ov5640_focus_init();
    ov5640_light_mode(0);
    ov5640_color_saturation(3);
    ov5640_brightness(4);
    ov5640_contrast(3);
    ov5640_sharpness(33);
    ov5640_focus_constant();
    
    dcmi_init();
    ov5640_image_window_set(0, 0, 320, 240);
    ov5640_outsize_set(0, 0, 320, 240);
    
    uprintf("%s:%d, Camera and DCMI initialized\r\n", __FILE__, __LINE__);
}

static void put_mq_retry(osMessageQueueId_t mq, MSG_T *msg)
{
    uint8_t retry_count = 8;

    while (retry_count) {
        if (osMessageQueuePut(mq, msg, 0, 0) != osOK) {
            uprintf("%s:%d, %s full, retrying...\r\n", __FILE__, __LINE__, osMessageQueueGetName(mq));
            osDelay(1);
        }
    }
}

static void send_capture_msg(uint8_t buf_index)
{
    MSG_T msg;
    msg_init(&msg);
    msg.msg_id = MSG_WCEPCB_DCMI_CAPTURE;
    msg.buf.addr = framebuffer[buf_index];
    msg.buf.size = FRAME_BUFFER_SIZE;
    msg.ctx = current_cycle_tag; /* cycle tag */
    osMessageQueuePut(capture_msg_queue, &msg, 0, osWaitForever);
}

static void send_jpeg_msg(uint8_t in_buf_index, uint8_t out_buf_index)
{
    MSG_T msg;
    msg_init(&msg);
    msg.msg_id = MSG_WCEPCB_JPEG_COMPRESS;
    msg.bufs.input = framebuffer[in_buf_index];
    msg.bufs.ouput = jpeg_buffer[out_buf_index];
    msg.ctx = current_cycle_tag;     /* cycle tag */
    osMessageQueuePut(jpeg_msg_queue, &msg, 0, osWaitForever);
}

static void send_tx_msg(uint8_t buf_index)
{
    MSG_T msg;
    msg_init(&msg);
    msg.msg_id = MSG_WCEPCB_FRAME_SPI_TX;
    msg.buf.addr = jpeg_buffer[buf_index];
    msg.buf.size = jpeg_sizes[buf_index];
    msg.ctx = current_cycle_tag;   /* cycle tag */
    osMessageQueuePut(tx_msg_queue, &msg, 0, osWaitForever);
}

void MasterMsgPumpThread(void *argument)
{
    MSG_T msg;

    for (;;) {
        if (osMessageQueueGet(master_msg_queue, &msg, NULL, osWaitForever) == osOK) {
            // if (msg.ctx != current_cycle_tag) {
            //     continue; /* stale completion */
            // }
            switch (msg.msg_id) {
            case MSG_WCEPCB_DCMI_CAPTURE:
                if (msg.ack < 0) {
                    uprintf("%s:%d, Capture: Failed\r\n", __FILE__, __LINE__);
                    break;
                }
                osEventFlagsSet(master_event_flags, EVT_CAPTURE_DONE);
                break;
            case MSG_WCEPCB_JPEG_COMPRESS:

                /* Get JPEG index from the processed input buffer index,
                since the output buffer byte is re-used for passing JPEG size */
                uint8_t jpeg_index = 0xFF;
                if (framebuffer[0] == msg.bufs.input) {
                    jpeg_index = 0;
                } else if (framebuffer[1] == msg.bufs.input) {
                    jpeg_index = 1;
                } else {
                    uprintf("%s:%d, JPEG: Unknown input buffer %p\r\n", __FILE__, __LINE__, msg.bufs.input);
                    break;
                }

                /* Check if the conversion is successful, otherwise clear stale data */
                if (msg.ack < 0) {
                    uprintf("%s:%d, JPEG: Compression failed\r\n", __FILE__, __LINE__);
                    jpeg_sizes[jpeg_index] = 0;
                    memset(jpeg_buffer[jpeg_index], 0, JPEG_BUFFER_SIZE);
                    break;
                }

                jpeg_sizes[jpeg_index] = msg.buf.size;
                osEventFlagsSet(master_event_flags, EVT_JPEG_DONE);
                break;
            case MSG_WCEPCB_FRAME_SPI_TX:
                if (msg.ack < 0) {
                    uprintf("%s:%d, TX: Transmission failed\r\n", __FILE__, __LINE__);
                    break;
                }
                osEventFlagsSet(master_event_flags, EVT_TX_DONE);
                break;
            default:
                break;
            }
        }
    }
}

void MasterThread(void *argument)
{
    uint32_t flags, expected_flags = 0;
    uint32_t cycle_start, cycle_time = 0;
    MSG_T msg;

    if (master_event_flags == NULL || master_msg_queue == NULL ||
        capture_msg_queue == NULL || jpeg_msg_queue == NULL || tx_msg_queue == NULL) {
        uprintf("%s:%d, Master IPC objects not initialized!\r\n", __FILE__, __LINE__);
        return;
    }

    Camera_Init_Sequence();
    memset(jpeg_buffer[0], 0, JPEG_BUFFER_SIZE);
    memset(jpeg_buffer[1], 0, JPEG_BUFFER_SIZE);
    uprintf("%s:%d, Pipeline started: 3 buffers, %dms timeout\r\n", __FILE__, __LINE__, PIPELINE_CYCLE_MS);
    osEventFlagsClear(master_event_flags, 0xFFFFFFFF);
    
    while (1) {
        cycle_start = HAL_GetTick();
        current_cycle_tag = (uint8_t)(cycle_num & 0xFF);
        osEventFlagsClear(master_event_flags, EVT_CAPTURE_DONE | EVT_JPEG_DONE | EVT_TX_DONE);
        
        /* Calculate buffer indices for this cycle - 2 JPEG buffers with 1-cycle TX lag */
        uint8_t cap_buf = cycle_num % FRAME_BUFFER_COUNT;
        uint8_t jpeg_in = (cycle_num + FRAME_BUFFER_COUNT - 1) % FRAME_BUFFER_COUNT;
        uint8_t jpeg_out = (cycle_num + JPEG_BUFFER_COUNT - 1) % JPEG_BUFFER_COUNT;
        uint8_t tx_buf = (cycle_num + JPEG_BUFFER_COUNT - 2) % JPEG_BUFFER_COUNT;
        
        /* Start capture */
        expected_flags = EVT_CAPTURE_DONE;
        send_capture_msg(cap_buf);

        /* JPEG compression pipeline */
        if (cycle_num > 0) {
            expected_flags |= EVT_JPEG_DONE;
            send_jpeg_msg(jpeg_in, jpeg_out);
        }
        
        /* TX compressed JPEG data - start from cycle 2 with 1-cycle lag */
        if (cycle_num > 1 && jpeg_sizes[tx_buf] > 0) {
            expected_flags |= EVT_TX_DONE;
            send_tx_msg(tx_buf);
        }

        flags = osEventFlagsWait(master_event_flags, expected_flags, osFlagsWaitAll, PIPELINE_CYCLE_MS);
        cycle_time = HAL_GetTick() - cycle_start;
        
        /* Log cycle completion */
        if (flags & osFlagsError) {
            uprintf("!!! Frame %lu TIMEOUT: %lums !!!\r\n", cycle_num, cycle_time);
        } else {
            uprintf("+++ Frame %lu time: %lums !!!\r\n", cycle_num, cycle_time);
        }
        
        cycle_num++;
    }
}
