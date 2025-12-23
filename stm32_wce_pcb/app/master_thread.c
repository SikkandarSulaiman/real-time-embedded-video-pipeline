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
    uint32_t flags, set_flags, expected_flags = 0;
    uint32_t cycle_start, cycle_time = 0;

    if (master_event_flags == NULL) {
        uprintf("%s:%d, Master event flags not initialized!\r\n", __FILE__, __LINE__);
        return;
    }

    Camera_Init_Sequence();
    uprintf("%s:%d, Pipeline started: 3 buffers, %dms timeout\r\n", __FILE__, __LINE__, PIPELINE_CYCLE_MS);
    osEventFlagsClear(master_event_flags, 0xFFFFFFFF);
    
    while (1) {
        cycle_start = HAL_GetTick();
        osEventFlagsClear(master_event_flags, EVT_CAPTURE_DONE | EVT_JPEG_DONE | EVT_TX_DONE);
        
        /* Calculate buffer indices for this cycle */
        uint8_t cap_buf = cycle_num % FRAME_BUFFER_COUNT;
        uint8_t jpeg_in = (cycle_num + FRAME_BUFFER_COUNT - 1) % FRAME_BUFFER_COUNT;
        uint8_t jpeg_out = (cycle_num + JPEG_BUFFER_COUNT - 1) % JPEG_BUFFER_COUNT;  /* Cycle 1 → buf 0 */
        uint8_t tx_buf = (cycle_num + JPEG_BUFFER_COUNT - 2) % JPEG_BUFFER_COUNT;    /* Cycle 2 → buf 0 */
        
        /* Start workers */
        set_flags = EVT_CAPTURE_START;
        expected_flags = EVT_CAPTURE_DONE;
        current_capture_buf = framebuffer[cap_buf];
        
        /* JPEG compression pipeline */
        if (cycle_num > 0) {
#if 0
            set_flags |= EVT_JPEG_START;
            expected_flags |= EVT_JPEG_DONE;
#endif
            current_jpeg_src_buf = framebuffer[jpeg_in];
            current_jpeg_dst_buf = jpeg_buffer[jpeg_out];
        }
        
        /* TX compressed JPEG data */
        if (cycle_num > 1 && jpeg_sizes[tx_buf] > 0) {
#if 0
            set_flags |= EVT_TX_START;
            expected_flags |= EVT_TX_DONE;
#endif
            current_tx_buf = jpeg_buffer[tx_buf];
            current_tx_size = jpeg_sizes[tx_buf];
        }

        osEventFlagsSet(master_event_flags, EVT_CAPTURE_START);
        if (set_flags & EVT_JPEG_START) {
            osEventFlagsSet(master_event_flags, EVT_JPEG_START);
        }
        if (set_flags & EVT_TX_START) {
            osDelay(5);
            osEventFlagsSet(master_event_flags, EVT_TX_START);
        }
        flags = osEventFlagsWait(master_event_flags, expected_flags, osFlagsWaitAll, PIPELINE_CYCLE_MS);
        cycle_time = HAL_GetTick() - cycle_start;

        /* Store JPEG size */
        if (cycle_num > 0 && (flags & EVT_JPEG_DONE)) {
            jpeg_sizes[jpeg_out] = current_jpeg_size;
        }
        
        /* Log cycle completion */
        if (flags & osFlagsError) {
            uprintf("!!! Frame %lu TIMEOUT: %lums !!!\r\n", cycle_num, cycle_time);
        } else {
            uprintf("+++ Frame %lu time: %lums !!!\r\n", cycle_num, cycle_time);
        }
        
        cycle_num++;
    }
}
