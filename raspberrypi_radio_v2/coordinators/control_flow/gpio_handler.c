#include "gpio_handler.h"
#include "log.h"
#include "msg_queue.h"
#include "task_queues.h"
#include "message.h"
#include <wiringPi.h>
#include <stdbool.h>

/* Forward declarations */
static void ctrl_frame_rx_available_isr(void);
static void image_data_ready_isr(void);

/**
 * GPIO ISR for control frame ready signal (negative edge)
 * 
 * Called when WCEPCB sets control frame ready pin LOW.
 * Immediately queues PARAM_EXEC_RECV_QUEUE to SPI channel.
 */
static void ctrl_frame_rx_available_isr(void) {
    /* Create PARAM_EXEC_RECV_QUEUE message to SPI channel */
    MSG_T recv_msg;
    msg_init(&recv_msg);
    recv_msg.src_task = TASK_CONTROL_FLOW_COORD;
    recv_msg.dest_task = TASK_SPI_CHANNEL;
    recv_msg.cmd = CMD_EXEC;
    recv_msg.param = PARAM_EXEC_RECV_QUEUE;
    recv_msg.priority = PRIO_NORMAL;
    
    /* Queue to SPI channel (non-blocking from ISR) */
    extern msg_queue_t g_spi_channel_task_queue;
    msg_queue_put(g_spi_channel_task_queue, &recv_msg, PRIO_NORMAL, 0);
}

/**
 * GPIO ISR for image frame ready signal (negative edge)
 * 
 * Called when WCEPCB sets PD12 LOW to indicate image data is ready.
 * Queues FRAME_PASS directly to IFC to minimize latency.
 */
static void image_data_ready_isr(void) {
    /* Create FRAME_PASS message to IFC */
    MSG_T frame_pass;
    msg_init(&frame_pass);
    frame_pass.dest_task = TASK_IMAGE_FLOW_COORD;
    frame_pass.cmd = CMD_EXEC;
    frame_pass.param = PARAM_EXEC_FRAME_PASS;
    frame_pass.priority = PRIO_HIGH;

    /* Queue directly to IFC (non-blocking from ISR) */
    extern msg_queue_t g_image_flow_task_queue;
    msg_queue_put(g_image_flow_task_queue, &frame_pass, PRIO_HIGH, 0);
}

int gpio_ctrl_frame_handler_init(void) {
    LOG_INFO("Initializing GPIO interrupts...");
    
    /* wiringPi should already be initialized by SPI channel */
    pinMode(SPI_CTRL_FRAME_RX_READY_PIN_WPI, INPUT);
    pinMode(SPI_IMAGE_FRAME_RX_READY_PIN_WPI, INPUT);  /* Image data ready signal input */
    
    /* Setup interrupt on negative edge (HIGH→LOW indicates data ready) */
    if (wiringPiISR(SPI_CTRL_FRAME_RX_READY_PIN_WPI, INT_EDGE_FALLING, &ctrl_frame_rx_available_isr) == -1) {
        LOG_ERROR("Failed to setup control frame GPIO ISR on pin %d", SPI_CTRL_FRAME_RX_READY_PIN_WPI);
        return -1;
    }
    
    /* Setup interrupt on negative edge (HIGH→LOW indicates image data ready from PD12) */
    if (wiringPiISR(SPI_IMAGE_FRAME_RX_READY_PIN_WPI, INT_EDGE_FALLING, &image_data_ready_isr) == -1) {
        LOG_ERROR("Failed to setup image data ready GPIO ISR on pin %d", SPI_IMAGE_FRAME_RX_READY_PIN_WPI);
        return -1;
    }
    
    LOG_INFO("Control frame GPIO interrupt initialized (pin %d)", SPI_CTRL_FRAME_RX_READY_PIN_WPI);
    LOG_INFO("Image data ready GPIO interrupt initialized (pin %d)", SPI_IMAGE_FRAME_RX_READY_PIN_WPI);
    return 0;
}

void gpio_ctrl_frame_handler_cleanup(void) {
    /* wiringPi doesn't provide ISR cleanup, but we can disable by overwriting with NULL handler */
    LOG_INFO("GPIO control frame handler cleaned up");
}
