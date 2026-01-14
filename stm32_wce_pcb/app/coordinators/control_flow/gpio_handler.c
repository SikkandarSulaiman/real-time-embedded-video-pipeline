#include "gpio_handler.h"
#include "control_flow_coordinator.h"
#include "message.h"
#include "serial_log.h"
#include "cmsis_os.h"
#include "main.h"

/* External queue reference */
extern osMessageQueueId_t spi_channel_queue;

/**
 * GPIO EXTI Callback for control frame ready interrupt
 * Called when Radio signals it has data ready (PD13 falling edge)
 */
void ctrl_frame_rx_available_isr(void)
{
    static uint32_t isr_count = 0;
    isr_count++;
    
    if (spi_channel_queue == NULL) {
        return;
    }

    /* Create PARAM_EXEC_RECV_QUEUE message to trigger SPI reception */
    MSG_T recv_msg;
    msg_init(&recv_msg);
    recv_msg.src_task = TASK_CONTROL_FLOW_COORD;
    recv_msg.dest_task = TASK_SPI_CHANNEL;
    recv_msg.cmd = CMD_EXEC;
    recv_msg.param = PARAM_EXEC_RECV_QUEUE;
    recv_msg.priority = PRIO_NORMAL;

    /* Queue message from ISR context */
    osMessageQueuePut(spi_channel_queue, &recv_msg, PRIO_NORMAL, 0);
    
    uprintf("%s:%d, GPIO ISR: Control frame interrupt #%lu\r\n", __FILE__, __LINE__, isr_count);
}

/**
 * Initialize GPIO handler for control frame interrupts
 */
void gpio_ctrl_frame_handler_init(void)
{
    /* PD13 is already configured in MX_GPIO_Init() as:
     * - Mode: GPIO_MODE_IT_FALLING (interrupt on falling edge)
     * - Pull: GPIO_PULLUP
     * - EXTI15_10_IRQn enabled with priority 5
     * 
     * PD11 will be configured dynamically by SPI channel when needed
     */
    
    uprintf("%s:%d, GPIO: Control frame handler initialized (PD13 interrupt)\r\n", __FILE__, __LINE__);
}
