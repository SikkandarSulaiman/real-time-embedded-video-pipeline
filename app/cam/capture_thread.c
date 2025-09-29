#include "stdio.h"
#include "string.h"
#include "stdint.h"

#include "capture_thread.h"
#include "serial_log.h"
#include "cam_hal.h"
#include "utils.h"

#include "ov5640.h"
#include "ov5640_hal_adapter.h"

#include "stm32h7xx_hal.h"
#include "cmsis_os2.h"


extern uint8_t g_frame_captured;
extern volatile uint32_t dma_bytes_copied;
extern SPI_HandleTypeDef hspi2;
extern I2C_HandleTypeDef hi2c1;

#define FPS_MEASUREMENT 0
#define FRAME_BUFFER_SIZE  (41*1024) // 164KB
#define IMG_WIDTH  640
#define IMG_HEIGHT 480

#define CAPTURE_INTERVAL_MS 1000
#define MIN_CMOS_KEEP_ON_CAPTURE_INTERVAL_MS 100
#define CAPTURE_QUEUE_SIZE 8
typedef enum {
    CAPQ_START_SNAP = 0,
    CAPQ_FRAME_READY,
    CAPQ_MAX
} capq_cmd_t;
typedef struct {
    capq_cmd_t cmd;
    uint32_t payload;
} capture_message_t;

__attribute__((section(".framebuffer"))) static uint32_t framebuffer[2][FRAME_BUFFER_SIZE];
static osMessageQueueId_t capture_queue = NULL;
static osTimerId_t capture_timer = NULL;
typedef struct {
    uint8_t is_cmos_on : 1;
} capture_state_t;
static capture_state_t capture_state = {
    .is_cmos_on = 0
};

HAL_StatusTypeDef tx_spi_wrapper(SPI_HandleTypeDef *hspi, uint8_t *pData, uint32_t Size)
{
    HAL_StatusTypeDef ret = HAL_OK;
    uint8_t frame_size[3] = {0};
    uint32_t offset = 0U, chunk_size = (4*1024U);
    
    frame_size[0] = (Size >> 16) & 0xFF;
    frame_size[1] = (Size >> 8) & 0xFF;
    frame_size[2] = Size & 0xFF;
    delay_us(10);
    SPI_SIGNAL_PIN_LOW();
    ret = HAL_SPI_Transmit(hspi, frame_size, 3, HAL_MAX_DELAY);
    SPI_SIGNAL_PIN_HIGH();
    while (offset < Size)
    {
        if ((Size - offset) < chunk_size)
        {
            chunk_size = Size - offset;
        }
        delay_us(10);
        SPI_SIGNAL_PIN_LOW();
        ret = HAL_SPI_Transmit(hspi, pData + offset, chunk_size, HAL_MAX_DELAY);
        SPI_SIGNAL_PIN_HIGH();
        offset += chunk_size;
    }
    
    return ret;
}

void notify_frame_rx(uint32_t frame_size)
{
    capture_message_t tx_msg;
    osStatus_t status;

    tx_msg.cmd = CAPQ_FRAME_READY;
    tx_msg.payload = frame_size;
    status = osMessageQueuePut(capture_queue, &tx_msg, 0, 0);
    if (osOK != status) {
        uprintf("%s:%d, Failed to post message to capture queue\r\n", __func__, __LINE__);
    }
}

// Timer callback function to send periodic capture commands
void capture_timer_callback(void *argument)
{
    capture_message_t tx_msg;
    osStatus_t status;
    
    tx_msg.cmd = CAPQ_START_SNAP;
    tx_msg.payload = 0; // No payload needed for start snap command
    
    status = osMessageQueuePut(capture_queue, &tx_msg, 0, 0);
    if (osOK != status) {
        uprintf("%s:%d, Failed to send CAPQ_START_SNAP to capture queue\r\n", __func__, __LINE__);
    }
}

// Function to set the capture timer period (in milliseconds)
osStatus_t set_capture_timer_period(uint32_t period_ms)
{
    osStatus_t status = osOK;
    
    if (capture_timer != NULL) {
        // Stop the timer first
        status = osTimerStop(capture_timer);
        if (osOK == status) {
            // Start with new period
            status = osTimerStart(capture_timer, period_ms);
            if (osOK == status) {
                uprintf("%s:%d, Capture timer period set to %lu ms\r\n", __func__, __LINE__, period_ms);
            } else {
                uprintf("%s:%d, Failed to restart timer with new period\r\n", __func__, __LINE__);
            }
        } else {
            uprintf("%s:%d, Failed to stop timer\r\n", __func__, __LINE__);
        }
    } else {
        status = osErrorResource;
        uprintf("%s:%d, Timer not initialized\r\n", __func__, __LINE__);
    }
    
    return status;
}

#if 0
static uint32_t find_jpeg_end(uint8_t *buffer, uint32_t buffer_size)
{
    uint32_t jpeg_size = buffer_size;
    for (uint32_t i = 16*1024; i < buffer_size-1; i++) {
        if ((buffer[i] == 0xFF) && (buffer[i+1] == 0xD9)) {
            jpeg_size = i+2+1; // Include the EOI marker and +1 to for 0-based index
            break;
        }
    }
    return jpeg_size;
}
#endif

static void turn_off_cmos(void)
{
    OV5640_LED(0);
    OV5640_PWDN(0);
    osDelay(10);
    capture_state.is_cmos_on = 0;
}

static void turn_on_cmos(void)
{
    OV5640_PWDN(1);
    osDelay(10);
    OV5640_LED(1);
    capture_state.is_cmos_on = 1;
}

void capture_thread_entry(void* argument)
{
    uint32_t frame_size = 0;
    uint32_t frame_count = 0;
    capture_message_t rx_msg;
    osStatus_t status;

    ov5640_hw_init();
    while (ov5640_init())
    {
        uprintf("%s:%d, OV5640 init failed.", __func__, __LINE__);
        HAL_Delay(1000);
    }

    ov5640_rgb565_mode();
    ov5640_focus_init();
    ov5640_jpeg_mode();
    ov5640_light_mode(0);
    ov5640_color_saturation(3);
    ov5640_brightness(4);
    ov5640_contrast(3);
    ov5640_sharpness(33);
    ov5640_focus_constant();
    dcmi_init();
    uprintf("%s:%d, OV5640 and DCMI driver init successful.", __func__, __LINE__);

    dcmi_dma_init((uint32_t)framebuffer[0], 0, FRAME_BUFFER_SIZE, DMA_MDATAALIGN_WORD, DMA_MINC_ENABLE);
    ov5640_image_window_set(0, 0, IMG_WIDTH, IMG_HEIGHT);
    ov5640_outsize_set(0, 0, IMG_WIDTH, IMG_HEIGHT);
    capture_state.is_cmos_on = 1;

    OV5640_LED(0);
    delay_ms(1000);
    OV5640_LED(1);

    // dcmi_start();

    uint8_t pivot = 0;
    #if FPS_MEASUREMENT == 1
    uint32_t frame_count = 0;
    uint32_t last_tick = HAL_GetTick();
    #endif

    capture_queue = osMessageQueueNew(CAPTURE_QUEUE_SIZE, sizeof(capture_message_t), NULL);
    if (capture_queue == NULL) {
        uprintf("%s:%d, Failed to create capture queue\r\n", __func__, __LINE__);
        return;
    }

    /* Create and start the periodic capture timer (1000ms = 1 second period) */
    capture_timer = osTimerNew(capture_timer_callback, osTimerPeriodic, NULL, NULL);
    if (capture_timer == NULL) {
        uprintf("%s:%d, Failed to create capture timer\r\n", __func__, __LINE__);
        return;
    }
    status = osTimerStart(capture_timer, CAPTURE_INTERVAL_MS);
    if (osOK != status) {
        uprintf("%s:%d, Failed to start capture timer\r\n", __func__, __LINE__);
        return;
    }
    uprintf("%s:%d, Capture timer started with %dms period\r\n", __func__, __LINE__, CAPTURE_INTERVAL_MS);

    while (1) {
        status = osMessageQueueGet(capture_queue, &rx_msg, NULL, osWaitForever);
        if (osOK == status) {
            switch (rx_msg.cmd) {
                case CAPQ_START_SNAP:
                    volatile uint32_t ticks = HAL_GetTick();
                    // if (!capture_state.is_cmos_on) {
                    //     turn_on_cmos();
                    // }
                    dcmi_start();
                    break;

                case CAPQ_FRAME_READY:
                    frame_size = rx_msg.payload;
                    dcmi_stop();
                    // if (CAPTURE_INTERVAL_MS >= 100) {
                    //     turn_off_cmos();
                    // }
                    uprintf("Captured frame %d size: %lu bytes\r\n", ++frame_count, frame_size);
                    break;
                
                default:
                    break;
            }
        }
    }

#if 0
    // loop time: found to be 3 to 5 ms
    // Loop inteval: 103ms approx
    while (1) {
        
        if (g_frame_captured) {
            frame_size = dma_bytes_copied;
            dcmi_stop();
            *((uint32_t *)0x40020034) = (uint32_t)(framebuffer[pivot&1]);
            uprintf("Captured frame %d size: %lu bytes\r\n", ++frame_count, frame_size);
            dcmi_start();
            // tx_spi_wrapper(&hspi2, (uint8_t *)framebuffer[!(pivot&1)], frame_size);
            pivot++;
            
#if FPS_MEASUREMENT == 1
            /* FPS measurement */
            frame_count++;
            uint32_t now = HAL_GetTick();
            if (now - last_tick >= 1000) {
                uprintf("FPS: %lu, last captured image size %lu\r\n", frame_count, frame_size);
                frame_count = 0;
                last_tick = now;
            }
#endif
        }
        delay_ms(1);
    }
#endif
}
