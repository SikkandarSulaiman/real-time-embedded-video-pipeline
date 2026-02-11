#include "master_thread.h"
#include "serial_log.h"
#include "ov5640.h"
#include "cam_hal.h"
#include "ov5640_hal_adapter.h"
#include "utils.h"
#include <string.h>
#include "big_jpeg.h"

extern TIM_HandleTypeDef htim2;

osEventFlagsId_t master_event_flags = NULL;

__attribute__((section(".raw_buffers"))) uint8_t framebuffer[FRAME_BUFFER_COUNT][FRAME_BUFFER_SIZE];

/* 2 JPEG buffers in different memory domains */
__attribute__((section(".jpeg_buffer_0"))) uint8_t jpeg_buffer_mem0[JPEG_BUFFER_SIZE];  /* RAM_D2 - SRAM1/2/3 */
__attribute__((section(".jpeg_buffer_1"))) uint8_t jpeg_buffer_mem1[JPEG_BUFFER_SIZE];  /* RAM_D3 - SRAM4 */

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

    if (master_event_flags == NULL) {
        uprintf("%s:%d, Master event flags not initialized!\r\n", __FILE__, __LINE__);
        return;
    }

    HAL_TIM_Base_Start(&htim2);
    // Camera_Init_Sequence();
    osDelay(5000); // Wait for other modules to initialize
    OV5640_LED(0);
    osDelay(5000);
    OV5640_LED(1);
    memcpy(jpeg_buffer_mem0, fixed_image_data, FIXED_IMAGE_SIZE);
    memcpy(jpeg_buffer_mem1, fixed_image_data, FIXED_IMAGE_SIZE);
    jpeg_sizes[0] = FIXED_IMAGE_SIZE;
    jpeg_sizes[1] = FIXED_IMAGE_SIZE;
    uprintf("%s:%d, Static Pipeline started: %dms timeout\r\n", __FILE__, __LINE__, PIPELINE_CYCLE_MS);
    osEventFlagsClear(master_event_flags, 0xFFFFFFFF);
    
    while (1) {
        cycle_start = HAL_GetTick();
        osEventFlagsClear(master_event_flags, EVT_CAPTURE_DONE | EVT_JPEG_DONE | EVT_TX_DONE);

        /* Start workers */
        set_flags = EVT_TX_START;
        expected_flags = EVT_TX_DONE;
        current_tx_buf = jpeg_buffer[0];
        current_tx_size = jpeg_sizes[0];

        osEventFlagsSet(master_event_flags, EVT_TX_START);
        osThreadYield();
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
