#include "gpio_handler.h"
#include "log.h"
#include "msg_queue.h"
#include "task_queues.h"
#include "message.h"
#include <wiringPi.h>

/* Forward declaration */
static void ctrl_frame_rx_available_isr(void);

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
    recv_msg.priority = PRIO_HIGH;
    
    /* Queue to SPI channel (non-blocking from ISR) */
    extern msg_queue_t g_spi_channel_task_queue;
    msg_queue_put(g_spi_channel_task_queue, &recv_msg, PRIO_HIGH, 0);
}

int gpio_ctrl_frame_handler_init(void) {
    LOG_INFO("Initializing GPIO interrupt for control frame reception...");
    
    /* wiringPi should already be initialized by SPI channel */
    pinMode(CTRL_FRAME_RX_AVAILABLE_PIN_WPI, INPUT);
    
    /* Setup interrupt on negative edge (HIGH→LOW indicates data ready) */
    if (wiringPiISR(CTRL_FRAME_RX_AVAILABLE_PIN_WPI, INT_EDGE_FALLING, &ctrl_frame_rx_available_isr) == -1) {
        LOG_ERROR("Failed to setup control frame GPIO ISR on pin %d", CTRL_FRAME_RX_AVAILABLE_PIN_WPI);
        return -1;
    }
    
    LOG_INFO("Control frame GPIO interrupt handler initialized (pin %d)", CTRL_FRAME_RX_AVAILABLE_PIN_WPI);
    return 0;
}

void gpio_ctrl_frame_handler_cleanup(void) {
    /* wiringPi doesn't provide ISR cleanup, but we can disable by overwriting with NULL handler */
    LOG_INFO("GPIO control frame handler cleaned up");
}
