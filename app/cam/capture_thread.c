#include "stdio.h"
#include "string.h"
#include "stdint.h"

#include "capture_thread.h"
#include "serial_log.h"
#include "tx_thread.h"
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
static void put_capture_frame_msg(uint8_t buf_index);
static void put_new_msg_with_id(MSG_ID_T msg_id);
static osStatus_t set_capture_timer_period(uint32_t period_ms);
static void capture_timer_callback(void *argument);

// Forward declarations for optimizations
void ov5640_apply_all_optimizations(void);
void ov5640_rgb565_fast_mode(void);
void ov5640_rgb565_ultra_fast_mode(void);
void dcmi_dma_optimize_for_speed(uint32_t mem0addr, uint32_t mem1addr, uint32_t memsize, uint32_t memblen, uint32_t meminc);

#define FPS_MEASUREMENT 0
#define FRAME_BUFFER_SIZE  (41*1024) // 164KB
#define IMG_WIDTH  320
#define IMG_HEIGHT 240

#define CAPTURE_INTERVAL_MS 2500
#define MIN_CMOS_KEEP_ON_CAPTURE_INTERVAL_MS 100
#define CAPTURE_QUEUE_SIZE 8

#define capture_frame_default_buf()     put_capture_frame_msg(0)
#define capture_frame_next_buf()        put_capture_frame_msg(1)
// #define capture_frame_in_buf(buf_i)     put_new_msg_with_id(MSG_CAPTURE_FRAME)
#define start_stream()                  put_new_msg_with_id(MSG_START_STREAM)
#define stop_stream()                   put_new_msg_with_id(MSG_STOP_STREAM)
#define start_periodic_capture()        put_new_msg_with_id(MSG_PERIODIC_CAPTURE_ON)
#define stop_periodic_capture()         put_new_msg_with_id(MSG_PERIODIC_CAPTURE_OFF)
#define set_tx_wait()                   put_new_msg_with_id(MSG_WAIT_FOR_TX_COMPLETE)

__attribute__((section(".framebuffer"))) static uint32_t framebuffer[2][FRAME_BUFFER_SIZE];
static osMessageQueueId_t capture_queue = NULL;
static osTimerId_t capture_timer = NULL;
typedef struct {
    uint8_t is_cmos_on : 1;
    uint8_t is_periodic_capature_on : 1;
    uint8_t is_stream_on : 1;
    uint8_t pivot : 1;
    uint8_t rx_channel_active : 2; /* 2 bit for 2 buffers */
    uint8_t tx_channel_active : 2;
    uint32_t last_cap_start_tick;
    uint8_t frame_count;
} capture_state_t;
static capture_state_t capture_state = {
    .is_cmos_on = 0,
    .is_periodic_capature_on = 0,
    .is_stream_on = 0,
    .pivot = 0,
    .rx_channel_active = 0,
    .tx_channel_active = 0,
    .frame_count = 0
};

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
    // capture_frame_default_buf();
    capture_frame_next_buf();
}

static void put_capture_frame_msg(uint8_t next_buf)
{
    MSG_T put_msg;
    osStatus_t status;

    msg_init(&put_msg);
    put_msg.msg_id = MSG_CAPTURE_FRAME;
    if (next_buf) {
        put_msg.buf_index.available = 1;
        put_msg.buf_index.val = capture_state.pivot & 1;
        ++capture_state.pivot;
    }
    status = osMessageQueuePut(capture_queue, &put_msg, 0, 0);
    if (osOK != status) {
        uprintf("%s:%d, Failed to post message to capture queue\r\n", __func__, __LINE__);
    }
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
    // 1. Stop streaming first
    // ov5640_write_reg(0x4202, 0x0F);  // Stop streaming
    osDelay(10);    
    ov5640_write_reg(0x3008, 0x42);  // Software standby
    osDelay(10);    
    OV5640_PWDN(1);
    
    capture_state.is_cmos_on = 0;
}

static void turn_on_cmos(void)
{
    OV5640_PWDN(0);
    osDelay(10);    
    osDelay(20);    
    ov5640_write_reg(0x3008, 0x02);  // Exit standby
    osDelay(10);
    OV5640_LED(1);
    capture_state.is_cmos_on = 1;
}

void capture_thread_entry(void* argument)
{
    uint8_t pivot = 0;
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
    // ov5640_jpeg_mode();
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

    #if FPS_MEASUREMENT == 1
    uint32_t frame_count = 0;
    uint32_t last_tick = HAL_GetTick();
    #endif

#if 1
    capture_queue = osMessageQueueNew(CAPTURE_QUEUE_SIZE, sizeof(MSG_T), NULL);
    if (capture_queue == NULL) {
        uprintf("%s:%d, Failed to create capture queue\r\n", __func__, __LINE__);
        return;
    }

    capture_timer = osTimerNew(capture_timer_callback, osTimerOnce, NULL, NULL);
    if (capture_timer == NULL) {
        uprintf("%s:%d, Failed to create capture timer\r\n", __func__, __LINE__);
        return;
    }
    
    // start_periodic_capture();
    start_stream();
    dcmi_start();
    capture_state.pivot++;
    capture_state.last_cap_start_tick = HAL_GetTick();

    while (1) {
        status = osMessageQueueGet(capture_queue, &rx_msg, NULL, osWaitForever);
        if (osOK == status) {
            switch (rx_msg.msg_id) {
                case MSG_CAPTURE_FRAME:
                    volatile uint32_t ticks = HAL_GetTick();
                    if (capture_state.rx_channel_active) break; /* Drop new frame request if dcmi is active */
                    if (!capture_state.is_cmos_on) turn_on_cmos(); /* make sure cmos is on, useful in periodic capture */
                    if (rx_msg.buf_index.available) *((uint32_t *)0x40020034) = (uint32_t)framebuffer[rx_msg.buf_index.val];
                    capture_state.rx_channel_active = 1;
                    dcmi_start();
                    capture_state.last_cap_start_tick = ticks;
                    break;

                case MSG_PERIODIC_CAPTURE_ON:
                    capture_state.is_stream_on = 0;
                    if (!capture_state.is_periodic_capature_on) {
                        capture_state.is_periodic_capature_on = 1;
                    }
                    break;
                
                case MSG_PERIODIC_CAPTURE_OFF:
                    capture_state.is_periodic_capature_on = 0;
                    break;

                case MSG_START_STREAM:
                    capture_state.is_periodic_capature_on = 0;
                    if (!capture_state.is_stream_on) {
                        capture_state.is_stream_on = 1;
                        if (!capture_state.is_cmos_on) {
                            turn_on_cmos();
                        }
                    }
                    break;

                case MSG_STOP_STREAM:
                    capture_state.is_stream_on = 0;
                    break;

                case MSG_NOTIFY_DCMI_FRAME_READY:
                    frame_size = rx_msg.val_u32;
                    dcmi_stop();
                    uprintf("Captured frame %d size: %lu bytes in %d ms\r\n", ++frame_count, frame_size, HAL_GetTick() - capture_state.last_cap_start_tick);
                    capture_state.rx_channel_active = 0;
                    uint8_t recvd_buf_index = 0;
                    if (capture_state.is_stream_on) {
                        // if (capture_state.frame_count % 2) {
                        //     ++capture_state.frame_count;
                        //     capture_frame_next_buf();
                        //     break;
                        // }
                        capture_frame_next_buf();
                        // turn_off_cmos();
                        // osTimerStart(capture_timer, CAPTURE_INTERVAL_MS);
                        recvd_buf_index = capture_state.frame_count & 1;
                    } else {
                        // turn_off_cmos();
                    }
                    ++capture_state.frame_count;
                    request_frame_tx((uint8_t *)framebuffer[recvd_buf_index], frame_size);
                    set_tx_wait();
                    if (capture_state.is_periodic_capature_on) {
                        uint32_t now = HAL_GetTick();
                        uint32_t cap_ticks = now - capture_state.last_cap_start_tick;
                        int32_t ticks_to_next_cap = CAPTURE_INTERVAL_MS - cap_ticks;
                        osTimerStart(capture_timer, ticks_to_next_cap > 0 ? ticks_to_next_cap : 1);
                    }
                    break;

                case MSG_WAIT_FOR_TX_COMPLETE:
                    wait_for_tx_complete();
                    break;
                
                default:
                    break;
            }
        }
    }

#else
    dcmi_start();

    // loop time: found to be 3 to 5 ms
    // Loop inteval: 103ms approx
    while (1) {
        
        if (g_frame_captured) {
            frame_size = dma_bytes_copied;
            dcmi_stop();
            *((uint32_t *)0x40020034) = (uint32_t)(framebuffer[pivot&1]);
            uprintf("Captured frame %d size: %lu bytes\r\n", ++frame_count, frame_size);
            dcmi_start();
            tx_spi_wrapper(&hspi2, (uint8_t *)framebuffer[!(pivot&1)], frame_size);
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
