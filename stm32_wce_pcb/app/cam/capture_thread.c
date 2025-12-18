#include <stdio.h>
#include <string.h>
#include <stdint.h>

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
extern JPEG_HandleTypeDef hjpeg;

static void turn_off_cmos(void);
static void turn_on_cmos(void);
static void put_capture_frame_msg(uint8_t buf_index);
static void put_new_msg_with_id(MSG_ID_T msg_id);
static void capture_timer_callback(void *argument);

/* Format selection: 0=RGB565, 1=JPEG, 2=YUV422 */
#define ACTIVE_CAPTURE_FORMAT 2
#define HW_JPEG_ENCODE 1
#if ACTIVE_CAPTURE_FORMAT == 1
#define IMG_RES_VGA
#else
#define IMG_RES_QVGA
#endif

#define LOW_FPS 0
#define CAPTURE_INTERVAL_MS 1000
#define FRAME_BUFFER_SIZE  (41*1024) // 164KB
#define CAPTURE_QUEUE_SIZE 8
#define JPEG_QUALITY 75
#define JPEG_OUTPUT_SIZE (64*1024)

#if defined(IMG_RES_QVGA)
#define IMG_WIDTH  320
#define IMG_HEIGHT 240
#elif defined(IMG_RES_VGA)
#define IMG_WIDTH  640
#define IMG_HEIGHT 480
#else
#error "Image resolution not defined"
#endif

#define capture_frame_default_buf()     put_capture_frame_msg(0)
#define capture_frame_next_buf()        put_capture_frame_msg(1)
#define start_stream()                  put_new_msg_with_id(MSG_START_STREAM)
#define stop_stream()                   put_new_msg_with_id(MSG_STOP_STREAM)
#define start_periodic_capture()        put_new_msg_with_id(MSG_PERIODIC_CAPTURE_ON)
#define stop_periodic_capture()         put_new_msg_with_id(MSG_PERIODIC_CAPTURE_OFF)
#define sync_tx_wait()                  put_new_msg_with_id(MSG_WAIT_FOR_TX_COMPLETE)
#define async_tx_wait()                 wait_for_tx_complete()
#define CMOS_START_CAPTURE()            ov5640_write_reg(0x4202, 0x00)
#define CMOS_STOP_CAPTURE()             ov5640_write_reg(0x4202, 0x0F)

__attribute__((section(".framebuffer"))) static uint32_t framebuffer[2][FRAME_BUFFER_SIZE];
__attribute__((section(".jpeg_output"))) static uint8_t jpeg_output_buffer[2][JPEG_OUTPUT_SIZE];
static osMessageQueueId_t capture_queue = NULL;
static osTimerId_t capture_timer = NULL;
static osTimerId_t fps_timer = NULL;
typedef struct {
    uint8_t is_cmos_on : 1;
    uint8_t is_cmos_capturing : 1;
    uint8_t is_periodic_capature_on : 1;
    uint8_t is_stream_on : 1;
    uint8_t pivot : 1;
    uint8_t rx_channel_active : 1;
    uint8_t tx_channel_active : 1;
    uint8_t reserved : 1;
    uint32_t last_cap_start_tick;
    uint32_t frame_count;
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
static uint32_t last_frame_cap_time_ms = 0;

void notify_frame_rx(uint32_t frame_size)
{
    MSG_T put_msg;
    osStatus_t os_status;

    /* Mark end of DCMI capture (this is called from the DCMI/DMA interrupt) */
    timestamp_mark(TSLOT_DCMI_CAPTURE_END);
    last_frame_cap_time_ms = timestamp_get_elapsed(TSLOT_DCMI_CAPTURE_START);
    
    msg_init(&put_msg);
    put_msg.msg_id = MSG_NOTIFY_DCMI_FRAME_READY;
    put_msg.val_u32 = frame_size;
    os_status = osMessageQueuePut(capture_queue, &put_msg, 0, 0);
    if (osOK != os_status) {
        uprintf("%s:%d, Failed to post message to capture queue\r\n", __func__, __LINE__);
    }
}

static void capture_timer_callback(void *argument)
{
    UNUSED(argument);
    capture_frame_default_buf();
}

static void fps_timer_callback(void *argument)
{
    UNUSED(argument);
    static uint32_t last_frame_count = 0;
    uprintf("FPS: %d\r\n", capture_state.frame_count - last_frame_count);
    last_frame_count = capture_state.frame_count;
}

static void put_capture_frame_msg(uint8_t next_buf)
{
    MSG_T put_msg;
    osStatus_t os_status;

    msg_init(&put_msg);
    put_msg.msg_id = MSG_CAPTURE_FRAME;
    if (next_buf) {
        put_msg.buf_index.available = 1;
        put_msg.buf_index.val = capture_state.pivot & 1;
        ++capture_state.pivot;
    }
    os_status = osMessageQueuePut(capture_queue, &put_msg, 0, 0);
    if (osOK != os_status) {
        uprintf("%s:%d, Failed to post message to capture queue\r\n", __func__, __LINE__);
    }
}

static void put_new_msg_with_id(MSG_ID_T msg_id)
{
    MSG_T put_msg;
    osStatus_t os_status;

    msg_init(&put_msg);
    put_msg.msg_id = msg_id;
    os_status = osMessageQueuePut(capture_queue, &put_msg, 0, 0);
    if (osOK != os_status) {
        uprintf("%s:%d, Failed to post message to capture queue\r\n", __func__, __LINE__);
    }
}

static void turn_off_cmos(void)
{
    OV5640_LED(0);
    ov5640_write_reg(0x4202, 0x0F);  // Stop streaming
    capture_state.is_cmos_capturing = 0;
    delay_ms(10);    
    ov5640_write_reg(0x3008, 0x42);  // Software standby
    delay_ms(10);
    OV5640_PWDN(1);
    capture_state.is_cmos_on = 0;
}

static void turn_on_cmos(void)
{
    OV5640_LED(1);
    OV5640_PWDN(0);
    delay_ms(30);
    ov5640_write_reg(0x3008, 0x02);  // Exit standby
    delay_ms(10);
    ov5640_write_reg(0x4202, 0x00);  // Start streaming
    capture_state.is_cmos_capturing = 1;
    capture_state.is_cmos_on = 1;
}

void capture_thread_entry(void* argument)
{
    MSG_T rx_msg;
    osStatus_t os_status;
    HAL_StatusTypeDef hal_status;

    /* TIM2 used for delay_us() function */
    HAL_TIM_Base_Start(&htim2);

    ov5640_hw_init();
    while (ov5640_init())
    {
        uprintf("%s:%d, OV5640 init failed.", __func__, __LINE__);
        HAL_Delay(1000);
    }

#if ACTIVE_CAPTURE_FORMAT == 1
    ov5640_jpeg_mode();
#elif ACTIVE_CAPTURE_FORMAT == 2
    ov5640_yuv422_mode();
#else
    ov5640_rgb565_mode();
#endif

    ov5640_focus_init();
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

    fps_timer = osTimerNew(fps_timer_callback, osTimerPeriodic, NULL, NULL);
    if (capture_timer == NULL) {
        uprintf("%s:%d, Failed to create capture timer\r\n", __func__, __LINE__);
    } else {
        (void)osTimerStart(fps_timer, 1000);
    }

    delay_ms(1000);
    
#if LOW_FPS == 1
    start_periodic_capture();
#else
    start_stream();
#endif
    dcmi_start();
    capture_state.pivot++;
    capture_state.last_cap_start_tick = HAL_GetTick();

    while (1) {
        os_status = osMessageQueueGet(capture_queue, &rx_msg, NULL, osWaitForever);
        if (osOK == os_status) {
            switch (rx_msg.msg_id) {
                case MSG_CAPTURE_FRAME:
                    volatile uint32_t ticks = HAL_GetTick();
                    if (capture_state.rx_channel_active) break; /* Drop new frame request if dcmi is active */
                    if (rx_msg.buf_index.available) *((uint32_t *)0x40020034) = (uint32_t)framebuffer[rx_msg.buf_index.val];
                    capture_state.rx_channel_active = 1;
                    HAL_GPIO_WritePin(GPIOD, rx_msg.buf_index.val ? GPIO_PIN_12 : GPIO_PIN_13, GPIO_PIN_SET);
                    if (!capture_state.is_cmos_on) turn_on_cmos(); /* make sure cmos is on, useful in periodic capture */
                    capture_state.last_cap_start_tick = ticks;
                    
                    /* Mark START of DCMI capture phase RIGHT BEFORE dcmi_start() for accurate timing */
                    timestamp_mark(TSLOT_DCMI_CAPTURE_START);
                    dcmi_start();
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
                    }
                    break;

                case MSG_STOP_STREAM:
                    capture_state.is_stream_on = 0;
                    break;

                case MSG_NOTIFY_DCMI_FRAME_READY:
                    uint32_t frame_size = rx_msg.val_u32;
                    dcmi_stop();
                    
#if TIMING_DEBUG_VERBOSE
                    uprintf("DCMI capture completed in %u ms\r\n", last_frame_cap_time_ms);
#endif
                    
                    capture_state.rx_channel_active = 0;
                    uint8_t recvd_buf_index = 0;
                    if (capture_state.is_stream_on) {
                        capture_frame_next_buf();
                        sync_tx_wait();
                        recvd_buf_index = capture_state.frame_count & 1;
                    } else {
                        // turn_off_cmos();
                    }
                    ++capture_state.frame_count;
#if ACTIVE_CAPTURE_FORMAT == 2 && HW_JPEG_ENCODE == 1
                    /* Mark start of JPEG encoding phase */
                    timestamp_mark(TSLOT_HW_JPEG_ENC_START);
                    
                    hal_status = JPEG_EncodeImage(&hjpeg, (uint8_t *)framebuffer[recvd_buf_index], jpeg_output_buffer[recvd_buf_index], JPEG_OUTPUT_SIZE, &frame_size);
                    
                    /* Mark end of JPEG encoding phase */
                    timestamp_mark(TSLOT_HW_JPEG_ENC_END);
                    
                    if (hal_status != HAL_OK) break;
                    SCB_CleanDCache_by_Addr((uint32_t*)jpeg_output_buffer[recvd_buf_index], frame_size);
                    
#if TIMING_DEBUG_VERBOSE
                    uint32_t jpeg_time_ms = timestamp_get_elapsed(TSLOT_HW_JPEG_ENC_START);
                    uprintf("JPEG compression: %u ms (size=%u bytes)\r\n", jpeg_time_ms, frame_size);
#endif
                    request_frame_tx(jpeg_output_buffer[recvd_buf_index], frame_size);
#else
                    request_frame_tx((uint8_t *)framebuffer[recvd_buf_index], frame_size);
#endif
                    HAL_GPIO_WritePin(GPIOD, recvd_buf_index ? GPIO_PIN_12 : GPIO_PIN_13, GPIO_PIN_RESET);
                    if (capture_state.is_periodic_capature_on) {
                        async_tx_wait();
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
}
