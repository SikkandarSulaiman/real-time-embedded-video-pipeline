#include "master_thread.h"
#include "serial_log.h"
#include "ov5640.h"
#include "cam_hal.h"
#include "ov5640_hal_adapter.h"
#include "utils.h"
#include <string.h>

extern TIM_HandleTypeDef htim2;

osEventFlagsId_t master_event_flags = NULL;

__attribute__((section(".raw_buffers"))) uint8_t framebuffer[3][FRAME_BUFFER_SIZE];
__attribute__((section(".jpeg_buffers"))) uint8_t jpeg_buffer[2][JPEG_BUFFER_SIZE];
uint32_t jpeg_sizes[2] = {0, 0};

/* Pipeline state tracking */
static uint8_t frame_idx_capture = 0;  /* Next framebuffer for capture */
static uint8_t frame_idx_jpeg = 0;     /* Framebuffer for JPEG to read */
static uint8_t jpeg_idx = 0;           /* Next JPEG buffer for output */

/* Buffer state: which stage each is in */
static uint8_t frame_ready_for_jpeg = 0xFF;  /* Frame index ready for JPEG (0xFF = none) */
static uint8_t jpeg_ready_for_tx = 0xFF;     /* JPEG index ready for TX (0xFF = none) */
static uint8_t tx_in_progress = 0;           /* TX is currently transmitting */

/* Pointers to buffers currently being used by workers */
uint8_t *current_capture_buf = NULL;
uint8_t *current_jpeg_src_buf = NULL;
uint8_t *current_jpeg_dst_buf = NULL;
uint8_t *current_tx_buf = NULL;
uint32_t current_jpeg_size = 0;
uint32_t current_tx_size = 0;

static void Camera_Init_Sequence(void)
{
    /* TIM2 used for delay_us() function */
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
    uint32_t cycle_start = 0U;
    uint32_t flags;

    if (master_event_flags == NULL) {
        uprintf("%s:%d, Master event flags not initialized!\r\n", __FILE__, __LINE__);
        return;
    }

    Camera_Init_Sequence();

    /* === Prime the pipeline === */
    /* Stage 1: Start first capture */
    current_capture_buf = framebuffer[0];
    frame_idx_capture = 1;
    osEventFlagsSet(master_event_flags, EVT_CAPTURE_START);

    cycle_start = HAL_GetTick();

    /* === Main pipeline loop === */
    /* After priming, all three stages run asynchronously.
       Throughput = max(capture_time, jpeg_time, tx_time) */
    while (1) {
        /* Wait for ANY of the three stages to complete */
        flags = osEventFlagsWait(master_event_flags, 
                                 EVT_CAPTURE_DONE | EVT_JPEG_DONE | EVT_TX_DONE,
                                 osFlagsWaitAny,
                                 osWaitForever);

        /* === Handle CAPTURE completion === */
        if (flags & EVT_CAPTURE_DONE) {
            /* Mark this frame as ready for JPEG */
            frame_ready_for_jpeg = (frame_idx_capture - 1) % 3;
            
            /* Start next capture immediately */
            current_capture_buf = framebuffer[frame_idx_capture];
            frame_idx_capture = (frame_idx_capture + 1) % 3;
            osEventFlagsSet(master_event_flags, EVT_CAPTURE_START);
        }

        /* === Handle JPEG completion === */
        if (flags & EVT_JPEG_DONE) {
            /* Store the encoded size */
            jpeg_sizes[jpeg_idx] = current_jpeg_size;
            
            /* Mark this JPEG as ready for TX */
            jpeg_ready_for_tx = jpeg_idx;
            
            /* Switch to next JPEG buffer for next encoding */
            jpeg_idx = (jpeg_idx + 1) % 2;
            
            /* Start next JPEG if a frame is waiting */
            if (frame_ready_for_jpeg != 0xFF) {
                current_jpeg_src_buf = framebuffer[frame_ready_for_jpeg];
                current_jpeg_dst_buf = jpeg_buffer[jpeg_idx];
                frame_ready_for_jpeg = 0xFF;  /* Mark as consumed */
                osEventFlagsSet(master_event_flags, EVT_JPEG_START);
            }
        }

        /* === Handle TX completion === */
        if (flags & EVT_TX_DONE) {
            tx_in_progress = 0;
            
            /* Start next TX if a JPEG is waiting */
            if (jpeg_ready_for_tx != 0xFF) {
                current_tx_buf = jpeg_buffer[jpeg_ready_for_tx];
                current_tx_size = jpeg_sizes[jpeg_ready_for_tx];
                jpeg_ready_for_tx = 0xFF;  /* Mark as consumed */
                tx_in_progress = 1;
                osEventFlagsSet(master_event_flags, EVT_TX_START);
                
                uint32_t cycle_time = HAL_GetTick() - cycle_start;
                uprintf("%s:%d, Full cycle: %lums (Target: 20ms)\r\n", __FILE__, __LINE__, cycle_time);
                cycle_start = HAL_GetTick();
            }
        }

        /* === Start JPEG if both conditions met (for initial priming) === */
        if ((frame_ready_for_jpeg != 0xFF) && 
            (jpeg_ready_for_tx == 0xFF)) {
            current_jpeg_src_buf = framebuffer[frame_ready_for_jpeg];
            current_jpeg_dst_buf = jpeg_buffer[jpeg_idx];
            frame_ready_for_jpeg = 0xFF;
            osEventFlagsSet(master_event_flags, EVT_JPEG_START);
        }

        /* === Start TX if both conditions met (for initial priming) === */
        if ((jpeg_ready_for_tx != 0xFF) && 
            (!tx_in_progress)) {
            current_tx_buf = jpeg_buffer[jpeg_ready_for_tx];
            current_tx_size = jpeg_sizes[jpeg_ready_for_tx];
            jpeg_ready_for_tx = 0xFF;
            tx_in_progress = 1;
            osEventFlagsSet(master_event_flags, EVT_TX_START);
        }

        osDelay(1);
    }
}
