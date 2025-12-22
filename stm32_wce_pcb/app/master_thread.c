#include "master_thread.h"
#include "serial_log.h"
#include "ov5640.h"
#include "cam_hal.h"
#include "ov5640_hal_adapter.h"
#include "utils.h"
#include <string.h>

extern TIM_HandleTypeDef htim2;

osEventFlagsId_t master_event_flags = NULL;

__attribute__((section(".raw_buffers"))) uint8_t framebuffer[FRAME_BUFFER_COUNT][FRAME_BUFFER_SIZE];
__attribute__((section(".jpeg_buffers"))) uint8_t jpeg_buffer[JPEG_BUFFER_COUNT][JPEG_BUFFER_SIZE];
uint32_t jpeg_sizes[JPEG_BUFFER_COUNT] = {0};
uint8_t tx_ready[JPEG_BUFFER_COUNT] = {0};  /* Flags indicating which JPEG buffers are ready for TX */

/* Pointers to buffers currently being used by workers */
uint8_t *current_capture_buf = NULL;
uint8_t *current_jpeg_src_buf = NULL;
uint8_t *current_jpeg_dst_buf = NULL;
uint8_t *current_tx_buf = NULL;
uint32_t current_jpeg_size = 0;
uint32_t current_tx_size = 0;

/* Thread State Machine */
#define STATE_READY   0
#define STATE_RUNNING 1

typedef struct {
    uint8_t state;           /* READY or RUNNING */
    uint8_t con_buf;         /* Consumer buffer index (0 or 1, 0xFF = none) */
    uint8_t pro_buf;         /* Producer buffer index (0 or 1, 0xFF = none) */
} thread_sm_t;

static thread_sm_t capture_sm = {STATE_READY, 0xFF, 0};  /* Produces framebuffer */
static thread_sm_t jpeg_sm = {STATE_READY, 0, 0};        /* Consumes framebuffer, produces jpeg_buffer */
static thread_sm_t tx_sm = {STATE_READY, 0xFF, 0xFF};    /* Consumes jpeg_buffer - starts uninitialized */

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

void MasterThread(void *argument)
{
    uint32_t flags;
    uint32_t cycle_start = 0U;

    if (master_event_flags == NULL) {
        uprintf("%s:%d, Master event flags not initialized!\r\n", __FILE__, __LINE__);
        return;
    }

    Camera_Init_Sequence();
    uprintf("%s:%d, Master Thread Started (State Machine Mode)\r\n", __FILE__, __LINE__);
    osEventFlagsClear(master_event_flags, 0xFFFFFFFF);
    cycle_start = HAL_GetTick();

    capture_sm.state = STATE_RUNNING;
    osEventFlagsSet(master_event_flags, EVT_CAPTURE_START);
    
    while (1) {
        /* Non-blocking check for DONE flags */
        flags = osEventFlagsWait(master_event_flags, EVT_CAPTURE_DONE | EVT_JPEG_DONE | EVT_TX_DONE, osFlagsWaitAny, osWaitForever);

        /* Check if flags are valid (not an error code) */
        if (!(flags & 0x80000000)) {

            if (flags & EVT_CAPTURE_DONE) {
                capture_sm.state = STATE_READY;
                osEventFlagsClear(master_event_flags, EVT_CAPTURE_DONE);
                uprintf("%s:%d, Capture DONE: Frame ready in buffer %d\r\n", __FILE__, __LINE__, capture_sm.pro_buf);
            }

            if (flags & EVT_JPEG_DONE) {
                /* Copy JPEG size to per-buffer array */
                jpeg_sizes[jpeg_sm.pro_buf] = current_jpeg_size;
                tx_ready[jpeg_sm.pro_buf] = 1;  /* Mark this buffer as ready for TX */
                jpeg_sm.state = STATE_READY;
                osEventFlagsClear(master_event_flags, EVT_JPEG_DONE);
                uprintf("%s:%d, JPEG Done: ConBuf %u, ProBuf %u, size %lu bytes\r\n", __FILE__, __LINE__, jpeg_sm.con_buf, jpeg_sm.pro_buf, jpeg_sizes[jpeg_sm.pro_buf]);
            }

            if (flags & EVT_TX_DONE) {
                tx_ready[tx_sm.con_buf] = 0;  /* Clear ready flag after transmission */
                tx_sm.state = STATE_READY;
                osEventFlagsClear(master_event_flags, EVT_TX_DONE);
                uprintf("%s:%d, TX DONE: ConBuf %d, Cycle=%lums\r\n", __FILE__, __LINE__, tx_sm.con_buf, HAL_GetTick() - cycle_start);
                cycle_start = HAL_GetTick();
            }
        }

        /* Check if Capture thread is ready to run */
        if (capture_sm.state == STATE_READY) {
            uint8_t next_pro_buf = (capture_sm.pro_buf + 1) % FRAME_BUFFER_COUNT;
            
            /* Check if next producer buffer is not being consumed by JPEG */
            if ((next_pro_buf != jpeg_sm.con_buf) || (jpeg_sm.state != STATE_RUNNING)) {
                capture_sm.pro_buf = next_pro_buf;
                capture_sm.state = STATE_RUNNING;
                current_capture_buf = framebuffer[capture_sm.pro_buf];
                osEventFlagsSet(master_event_flags, EVT_CAPTURE_START);
                // uprintf("%s:%d, CAPTURE START: ProBuf %u\r\n", __FILE__, __LINE__, capture_sm.pro_buf);
            }
        }

        /* Check if JPEG thread is ready to run */
        if (jpeg_sm.state == STATE_READY) {
            uint8_t next_con_buf = (jpeg_sm.con_buf + 1) % FRAME_BUFFER_COUNT;
            uint8_t next_pro_buf = (jpeg_sm.pro_buf + 1) % JPEG_BUFFER_COUNT;

            /* Check consumer buffer not being written by Capture AND producer buffer not being read by TX */
            if (((next_con_buf != capture_sm.pro_buf) || (capture_sm.state != STATE_RUNNING)) && 
                ((next_pro_buf != tx_sm.con_buf) || (tx_sm.state != STATE_RUNNING))) {

                jpeg_sm.con_buf = next_con_buf;
                jpeg_sm.pro_buf = next_pro_buf;
                jpeg_sm.state = STATE_RUNNING;
                current_jpeg_src_buf = framebuffer[jpeg_sm.con_buf];
                current_jpeg_dst_buf = jpeg_buffer[jpeg_sm.pro_buf];
                osEventFlagsSet(master_event_flags, EVT_JPEG_START);
                // uprintf("%s:%d, JPEG START: ConBuf %u, ProBuf %u\r\n", __FILE__, __LINE__, jpeg_sm.con_buf, jpeg_sm.pro_buf);
            }
        }

        /* Check if TX thread is ready to run */
        if (tx_sm.state == STATE_READY) {
            /* Check both buffers for ready data, prioritize the one TX would naturally cycle to */
            uint8_t next_con_buf = (tx_sm.con_buf + 1) % JPEG_BUFFER_COUNT;
            
            /* First try the next buffer in sequence */
            if (tx_ready[next_con_buf] && ((next_con_buf != jpeg_sm.pro_buf) || (jpeg_sm.state != STATE_RUNNING))) {
                tx_sm.con_buf = next_con_buf;
                tx_sm.state = STATE_RUNNING;
                current_tx_buf = jpeg_buffer[tx_sm.con_buf];
                current_tx_size = jpeg_sizes[tx_sm.con_buf];
                osEventFlagsSet(master_event_flags, EVT_TX_START);
                // uprintf("%s:%d, TX START: ConBuf %u, Size %lu\r\n", __FILE__, __LINE__, tx_sm.con_buf, current_tx_size);
            }
            /* If next buffer not ready, try the other buffer (catch up if behind) */
            else if (tx_ready[1 - next_con_buf] && ((1 - next_con_buf) != jpeg_sm.pro_buf || (jpeg_sm.state != STATE_RUNNING))) {
                tx_sm.con_buf = 1 - next_con_buf;
                tx_sm.state = STATE_RUNNING;
                current_tx_buf = jpeg_buffer[tx_sm.con_buf];
                current_tx_size = jpeg_sizes[tx_sm.con_buf];
                osEventFlagsSet(master_event_flags, EVT_TX_START);
                // uprintf("%s:%d, TX START: ConBuf %u (catch-up), Size %lu\r\n", __FILE__, __LINE__, tx_sm.con_buf, current_tx_size);
            }
        }

    }
}
