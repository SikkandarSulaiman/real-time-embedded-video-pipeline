#include "master_thread.h"
#include "serial_log.h"
#include "ov5640.h"
#include "cam_hal.h"
#include "ov5640_hal_adapter.h"
#include "utils.h"
#include <string.h>

// #define STATIC_IMAGE

#ifdef STATIC_IMAGE
#include "DARELAB_YUV422.h"
#endif

extern TIM_HandleTypeDef htim2;

osEventFlagsId_t master_event_flags = NULL;

__attribute__((section(".raw_buffers"))) uint8_t framebuffer[FRAME_BUFFER_COUNT][FRAME_BUFFER_SIZE];

/* 2 JPEG buffers in different memory domains */
__attribute__((section(".jpeg_buffer_0"))) uint8_t jpeg_buffer_mem0[JPEG_TX_BUFFER_SIZE];  /* RAM_D2 - SRAM1/2/3 */
__attribute__((section(".jpeg_buffer_2"))) uint8_t jpeg_buffer_mem1[JPEG_TX_BUFFER_SIZE];  /* RAM_D3 - SRAM4 */

uint32_t jpeg_sizes[JPEG_BUFFER_COUNT] = {0};
uint8_t *jpeg_buffer[JPEG_BUFFER_COUNT] = {jpeg_buffer_mem0, jpeg_buffer_mem1};


/* Pointers to buffers currently being used by workers */
volatile uint8_t *current_capture_buf = NULL;
volatile uint8_t *current_jpeg_src_buf = NULL;
volatile uint8_t *current_jpeg_dst_buf = NULL;
volatile uint8_t *current_tx_buf = NULL;
volatile uint32_t current_jpeg_size = 0;
volatile uint32_t current_tx_size = 0;

/* Thread State Machine */
#define PIPELINE_CYCLE_MS  osWaitForever

/* Pipeline buffer assignments - rotated each cycle */
static uint32_t cycle_num = 0;

static void Camera_Init_Sequence(void)
{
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
    uint32_t flags, set_flags, expected_flags = 0;
    uint32_t cycle_start, cycle_time = 0;

    HAL_TIM_Base_Start(&htim2);

    if (master_event_flags == NULL) {
        uprintf("%s:%d, Master event flags not initialized!\r\n", __FILE__, __LINE__);
        return;
    }

#ifndef STATIC_IMAGE
    Camera_Init_Sequence();
#else
    osDelay(8000);  /* Simulate additional delay before first capture */
    /* For static image testing, copy a test image into the capture buffer */
    jpeg_sizes[0] = IMG1_SIZE;
    jpeg_sizes[1] = IMG2_SIZE;
    memcpy((void*)(jpeg_buffer[0] + FRAME_HEADER_SIZE), g_Img1, jpeg_sizes[0]);
    memcpy((void*)(jpeg_buffer[1] + FRAME_HEADER_SIZE), g_Img2, jpeg_sizes[1]);
    uprintf("%s:%d, Static images loaded into jpeg buffers\r\n", __FILE__, __LINE__);
#endif
    uprintf("%s:%d, Pipeline started: 3 buffers, %dms timeout\r\n", __FILE__, __LINE__, PIPELINE_CYCLE_MS);
    osEventFlagsClear(master_event_flags, 0xFFFFFFFF);
    
    while (1) {
        cycle_start = HAL_GetTick();
        osEventFlagsClear(master_event_flags, EVT_CAPTURE_DONE | EVT_JPEG_DONE | EVT_TX_DONE);
        
        /* Calculate buffer indices for this cycle - 2 JPEG buffers with 1-cycle TX lag */
        uint8_t cap_buf = cycle_num % FRAME_BUFFER_COUNT;
        uint8_t jpeg_in = (cycle_num + FRAME_BUFFER_COUNT - 1) % FRAME_BUFFER_COUNT;
        uint8_t jpeg_out = (cycle_num + JPEG_BUFFER_COUNT - 1) % JPEG_BUFFER_COUNT;  /* Cycle 1→buf0, 2→buf1, 3→buf0 */
        uint8_t tx_buf = (cycle_num + JPEG_BUFFER_COUNT - 2) % JPEG_BUFFER_COUNT;    /* Cycle 2→buf0, 3→buf1 */

#ifndef STATIC_IMAGE
        /* Start workers */
        set_flags = EVT_CAPTURE_START;
        expected_flags = EVT_CAPTURE_DONE;
        current_capture_buf = framebuffer[cap_buf];
#else
        set_flags = 0;
        expected_flags = 0;
#endif
        
        /* JPEG compression pipeline */
        if (cycle_num > 0) {
#ifndef STATIC_IMAGE
            set_flags |= EVT_JPEG_START;
            expected_flags |= EVT_JPEG_DONE;
#endif
            current_jpeg_src_buf = framebuffer[jpeg_in];
            current_jpeg_dst_buf = jpeg_buffer[jpeg_out] + FRAME_HEADER_SIZE;
        }
        
        /* TX compressed JPEG data - start from cycle 2 with 1-cycle lag */
        if (cycle_num > 1 && jpeg_sizes[tx_buf] > 0) {
            set_flags |= EVT_TX_START;
            expected_flags |= EVT_TX_DONE;
            current_tx_buf = jpeg_buffer[tx_buf];
            current_tx_size = jpeg_sizes[tx_buf];
        }

#ifndef STATIC_IMAGE
        osEventFlagsSet(master_event_flags, EVT_CAPTURE_START);
#endif
        if (set_flags & EVT_JPEG_START) {
            osEventFlagsSet(master_event_flags, EVT_JPEG_START);
        }
        if (set_flags & EVT_TX_START) {
            osEventFlagsSet(master_event_flags, EVT_TX_START);
        }
        if (set_flags != 0) {
            flags = osEventFlagsWait(master_event_flags, expected_flags, osFlagsWaitAll, PIPELINE_CYCLE_MS);
        }
        cycle_time = HAL_GetTick() - cycle_start;

#ifndef STATIC_IMAGE
        /* Store JPEG size */
        if (cycle_num > 0 && (flags & EVT_JPEG_DONE)) {
            jpeg_sizes[jpeg_out] = current_jpeg_size;
        }
#endif
        
        /* Log cycle completion */
        if (flags & osFlagsError) {
            uprintf("!!! Frame %lu TIMEOUT: %lums !!!\r\n", cycle_num, cycle_time);
        } else {
            uprintf("+++ Frame %lu time: %lums !!!\r\n", cycle_num, cycle_time);
        }
        
        cycle_num++;
    }
}
