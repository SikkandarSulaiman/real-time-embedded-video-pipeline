#include "stdio.h"
#include "string.h"
#include "stdint.h"

#include "capture_thread.h"
#include "serial_log.h"
#include "message.h"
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
extern TIM_HandleTypeDef htim2;

static void turn_off_cmos(void);
static void turn_on_cmos(void);
static void put_new_msg_with_id(MSG_ID_T msg_id);
static osStatus_t set_capture_timer_period(uint32_t period_ms);
static void capture_timer_callback(void *argument);

#define FPS_MEASUREMENT 0
#define FRAME_BUFFER_SIZE  (41*1024) // 164KB
#define IMG_WIDTH  640
#define IMG_HEIGHT 480

#define CAPTURE_INTERVAL_MS 5000
#define MIN_CMOS_KEEP_ON_CAPTURE_INTERVAL_MS 100
#define CAPTURE_QUEUE_SIZE 8

#define capture_one_frame()         put_new_msg_with_id(MSG_CAPTURE_FRAME)
#define start_stream()              put_new_msg_with_id(MSG_START_STREAM)
#define stop_stream()               put_new_msg_with_id(MSG_STOP_STREAM)
#define start_periodic_capture()    put_new_msg_with_id(MSG_PERIODIC_CAPTURE_ON)
#define stop_periodic_capture()     put_new_msg_with_id(MSG_PERIODIC_CAPTURE_OFF)

__attribute__((section(".framebuffer"))) static uint32_t framebuffer[2][FRAME_BUFFER_SIZE];
static osMessageQueueId_t capture_queue = NULL;
static osTimerId_t capture_timer = NULL;
typedef struct {
    uint8_t is_cmos_on : 1;
    uint8_t is_periodic_capature_on : 1;
    uint8_t is_stream_on : 1;
    uint8_t reserved : 5;
    uint32_t last_cap_tick;
} capture_state_t;
static capture_state_t capture_state = {
    .is_cmos_on = 0,
    .is_periodic_capature_on = 0,
    .is_stream_on = 0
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
    MSG_T put_msg;
    osStatus_t status;

    msg_init(&put_msg);
    put_msg.msg_id = MSG_NOTIFY_DCMI_FRAME_READY;
    put_msg.val_u32 = frame_size;
    status = osMessageQueuePut(capture_queue, &put_msg, 0, 0);
    if (osOK != status) {
        uprintf("%s:%d, Failed to post message to capture queue\r\n", __func__, __LINE__);
    }
}

// Timer callback function to send periodic capture commands
static void capture_timer_callback(void *argument)
{
    UNUSED(argument);
    if (!capture_state.is_cmos_on) {
        turn_on_cmos();
    }
    capture_one_frame();
}

static void put_new_msg_with_id(MSG_ID_T msg_id)
{
    MSG_T put_msg;
    osStatus_t status;

    msg_init(&put_msg);
    put_msg.msg_id = msg_id;
    status = osMessageQueuePut(capture_queue, &put_msg, 0, 0);
    if (osOK != status) {
        uprintf("%s:%d, Failed to post message to capture queue\r\n", __func__, __LINE__);
    }
}

// Function to set the capture timer period (in milliseconds)
static osStatus_t set_capture_timer_period(uint32_t period_ms)
{
    osStatus_t status = osOK;
    
    if (capture_timer != NULL) {
        if (osTimerIsRunning(capture_timer)) {
            osTimerStop(capture_timer);
        }
        osTimerStop(capture_timer);
        status = osTimerStart(capture_timer, period_ms);
        if (osOK != status) {
            uprintf("%s:%d, Failed to restart timer with new period\r\n", __func__, __LINE__);
        }
    } else {
        status = osErrorResource;
        uprintf("%s:%d, Timer not initialized\r\n", __func__, __LINE__);
    }
    
    return status;
}

#if 1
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
    // ov5640_write_reg(0x3008, 0x42);  /* Software standby mode, bit[6] = 1 */
    OV5640_PWDN(1);
    osDelay(10);
    capture_state.is_cmos_on = 0;
}

static void turn_on_cmos(void)
{
    // ov5640_write_reg(0x3008, 0x02);  /* Normal operation, bit[6] = 0 */
    OV5640_PWDN(0);
    osDelay(10);
    OV5640_LED(1);
    capture_state.is_cmos_on = 1;
}

void capture_thread_entry(void* argument)
{
    uint32_t frame_size = 0;
    uint32_t frame_count = 0;
    MSG_T rx_msg;
    osStatus_t status;

    /* TIM2 used for delay_us() function */
    HAL_TIM_Base_Start(&htim2);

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
    uprintf("%s:%d, OV5640 and DCMI driver init successful.\r\n", __func__, __LINE__);

    dcmi_dma_init((uint32_t)framebuffer[0], 0, FRAME_BUFFER_SIZE, DMA_MDATAALIGN_WORD, DMA_MINC_ENABLE);
    ov5640_image_window_set(0, 0, IMG_WIDTH, IMG_HEIGHT);
    ov5640_outsize_set(0, 0, IMG_WIDTH, IMG_HEIGHT);
    capture_state.is_cmos_on = 1;

    OV5640_LED(0);
    delay_ms(1000);
    OV5640_LED(1);

    uprintf("%s:%d, Size of message %d\r\n", __func__, __LINE__, sizeof(MSG_T));

    uint8_t pivot = 0;
    #if FPS_MEASUREMENT == 1
    uint32_t frame_count = 0;
    uint32_t last_tick = HAL_GetTick();
    #endif

    capture_queue = osMessageQueueNew(CAPTURE_QUEUE_SIZE, sizeof(MSG_T), NULL);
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

    start_periodic_capture();

    while (1) {
        status = osMessageQueueGet(capture_queue, &rx_msg, NULL, osWaitForever);
        if (osOK == status) {
            switch (rx_msg.msg_id) {
                case MSG_CAPTURE_FRAME:
                    volatile uint32_t ticks = HAL_GetTick();
                    dcmi_start();
                    break;

                case MSG_PERIODIC_CAPTURE_ON:
                    capture_state.is_stream_on = 0;
                    if (!capture_state.is_periodic_capature_on) {
                        capture_state.is_periodic_capature_on = 1;
                        set_capture_timer_period(CAPTURE_INTERVAL_MS);
                    }
                    break;
                
                case MSG_PERIODIC_CAPTURE_OFF:
                    capture_state.is_periodic_capature_on = 0;
                    set_capture_timer_period(osWaitForever);
                    break;

                case MSG_START_STREAM:
                    capture_state.is_periodic_capature_on = 0;
                    if (!capture_state.is_stream_on) {
                        capture_state.is_stream_on = 1;
                        if (!capture_state.is_cmos_on) {
                            turn_on_cmos();
                        }
                        capture_one_frame();
                    }
                    break;

                case MSG_STOP_STREAM:
                    capture_state.is_stream_on = 0;
                    break;

                case MSG_NOTIFY_DCMI_FRAME_READY:
                    frame_size = rx_msg.val_u32;
                    dcmi_stop();
                    if (capture_state.is_stream_on) {
                        capture_one_frame();
                    } else { /* for periodic on, timer will start frame so it can be turned off here */
                        turn_off_cmos();
                    }
                    uprintf("Captured frame %d size: %lu bytes, calculated size%d\r\n", ++frame_count, frame_size, find_jpeg_end((uint8_t *)framebuffer[0], FRAME_BUFFER_SIZE));
                    tx_spi_wrapper(&hspi2, (uint8_t *)framebuffer[0], frame_size);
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
