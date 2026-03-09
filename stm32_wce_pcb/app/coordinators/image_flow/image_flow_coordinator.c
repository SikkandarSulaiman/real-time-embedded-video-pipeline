#include "image_flow_coordinator.h"
#include "serial_log.h"
#include "ov5640.h"
#include "cam_hal.h"
#include "ov5640_hal_adapter.h"
#include "utils.h"
#include <string.h>
#include "tim.h"
#include "shared_buffers.h"
#include "message_router.h"

static osEventFlagsId_t ifc_event_flags = NULL;
osMessageQueueId_t ifc_msg_queue = NULL;

static uint32_t jpeg_sizes[JPEG_BUFFER_COUNT] = {0};

/* Pipeline state */
static uint32_t cycle_num = 0;
static uint32_t expected_flags = 0;
static uint32_t cycle_start = 0;
static bool pipeline_running = false;  /* Pipeline enabled flag */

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

static inline void build_worker_msg(MSG_T *msg, uint8_t param, uint8_t dest_task)
{
    msg_init(msg);
    msg->src_task = TASK_IMAGE_FLOW_COORD;
    msg->dest_task = dest_task;
    msg->cmd = CMD_EXEC;
    msg->param = param;
}

static void drive_pipeline(void)
{
    /* Calculate buffer indices for this cycle */
    uint8_t cap_buf = cycle_num % FRAME_BUFFER_COUNT;
    uint8_t jpeg_in = (cycle_num + FRAME_BUFFER_COUNT - 1) % FRAME_BUFFER_COUNT;
    uint8_t jpeg_out = (cycle_num + JPEG_BUFFER_COUNT - 1) % JPEG_BUFFER_COUNT;
    uint8_t tx_buf = (cycle_num + JPEG_BUFFER_COUNT - 2) % JPEG_BUFFER_COUNT;
    
    /* Reset expected flags and start cycle timing */
    expected_flags = EVT_CAPTURE_DONE;
    cycle_start = HAL_GetTick();
    osEventFlagsClear(ifc_event_flags, EVT_CAPTURE_DONE | EVT_JPEG_DONE | EVT_TX_DONE);
    
    /* Start capture */
    MSG_T msg;
    build_worker_msg(&msg, PARAM_EXEC_DCMI_CAPTURE, TASK_DCMI_CAPTURE);
    msg.shared_buf.index = cap_buf + SHARED_BUF_FRAME0;
    msg.shared_buf.size = FRAME_BUFFER_SIZE;
    route_message(&msg);

    /* JPEG compression pipeline */
    if (cycle_num > 0) {
        expected_flags |= EVT_JPEG_DONE;
        build_worker_msg(&msg, PARAM_EXEC_JPEG_COMPRESS, TASK_JPEG_CONVERT);
        msg.shared_bufs.in = jpeg_in + SHARED_BUF_FRAME0;
        msg.shared_bufs.out = jpeg_out + SHARED_BUF_JPEG0;
        route_message(&msg);
    }
    
    /* TX compressed JPEG data - start from cycle 2 */
    if (cycle_num > 1 && jpeg_sizes[tx_buf] > 0) {
        expected_flags |= EVT_TX_DONE;
        build_worker_msg(&msg, PARAM_EXEC_SEND_BUFFER, TASK_SPI_CHANNEL);
        msg.shared_buf.index = tx_buf + SHARED_BUF_JPEG0;
        msg.shared_buf.size = jpeg_sizes[msg.shared_buf.index - SHARED_BUF_JPEG0];
        route_message(&msg);
    }
}

static void handle_exec_cmd(MSG_T *msg)
{
    switch (msg->param) {
    case PARAM_EXEC_DCMI_CAPTURE:
        if (msg->ack < 0) {
            uprintf("%s:%d, Capture: Failed\r\n", __FILE__, __LINE__);
            break;
        }
        osEventFlagsSet(ifc_event_flags, EVT_CAPTURE_DONE);
        break;
        
    case PARAM_EXEC_JPEG_COMPRESS:
        /* Extract output JPEG buffer index from lower byte */
        uint8_t jpeg_index = 255;
        if (SHARED_BUF_JPEG0 == msg->shared_buf.index) jpeg_index = 0;
        if (SHARED_BUF_JPEG1 == msg->shared_buf.index) jpeg_index = 1;
        if (jpeg_index >= JPEG_BUFFER_COUNT) {
            uprintf("%s:%d, JPEG: Invalid output buffer index %u\r\n", __FILE__, __LINE__, jpeg_index);
            break;
        }

        if (msg->ack < 0) {
            uprintf("%s:%d, JPEG: Compression failed\r\n", __FILE__, __LINE__);
            jpeg_sizes[jpeg_index] = 0;
            break;
        }

        jpeg_sizes[jpeg_index] = msg->shared_buf.size;
        osEventFlagsSet(ifc_event_flags, EVT_JPEG_DONE);
        break;
        
    case PARAM_EXEC_SEND_BUFFER:
        if (msg->dest_task == TASK_SPI_CHANNEL) {
            if (msg->ack < 0) {
                uprintf("%s:%d, TX: Transmission failed\r\n", __FILE__, __LINE__);
                break;
            }            
            osEventFlagsSet(ifc_event_flags, EVT_TX_DONE);
        } 
        break;
        
    default:
        break;
    }
}

void ImageFlowCoordinator(void *argument)
{
    MSG_T msg;
    uint32_t flags;

    uprintf("%s:%d, IFC: Thread created - waiting for INIT\r\n", __FILE__, __LINE__);
    
    while (1) {
        /* Wait for completion messages from worker threads */
        if (osMessageQueueGet(ifc_msg_queue, &msg, NULL, osWaitForever) == osOK) {
            switch (msg.cmd) {
                case CMD_INIT:
                    uprintf("%s:%d, IFC: INIT - Initializing camera\r\n", __FILE__, __LINE__);
                    ifc_event_flags = osEventFlagsNew(NULL);
                    Camera_Init_Sequence();
                    uprintf("%s:%d, IFC: INIT complete\r\n", __FILE__, __LINE__);
                    msg.ack = 1;
                    route_message(&msg);  /* Send ACK back to master */
                break;

                case CMD_START:
                    if (!pipeline_running) {
                        uprintf("%s:%d, IFC: START - Activating image pipeline\r\n", __FILE__, __LINE__);
                        pipeline_running = true;
                        cycle_num = 0;
                        msg.ack = 1;
                        route_message(&msg);  /* Send ACK back to master */
                        /* Start first pipeline cycle */
                        drive_pipeline();
                    }
                break;

                case CMD_STOP:
                    uprintf("%s:%d, IFC: STOP - Deactivating pipeline\r\n", __FILE__, __LINE__);
                    pipeline_running = false;
                break;

                case CMD_EXEC:
                    if (pipeline_running) {
                        handle_exec_cmd(&msg);
                    }
                break;

                default:
                break;
            }
            
            /* Check if all expected tasks for current cycle are done */
            if (pipeline_running) {
                flags = osEventFlagsGet(ifc_event_flags);
                if ((flags & expected_flags) == expected_flags) {

                    uint32_t cycle_time = HAL_GetTick() - cycle_start;
                    uprintf("+++ Frame %lu time: %lums !!!\r\n", cycle_num, cycle_time);

                    cycle_num++;
                    drive_pipeline();
                }
            }
        }
    }
}
