/**
 * GPIO Handler for nRF/Zephyr
 * Migrated from Raspberry Pi radio_v2
 * Handles GPIO interrupts for control and image frame reception
 */

#include "gpio_handler.h"
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include "message.h"
#include "coordinators.h"

LOG_MODULE_REGISTER(gpio_handler, LOG_LEVEL_DBG);

/* External message queues */
extern struct k_msgq spi_channel_queue;
extern struct k_msgq control_flow_task_queue;
extern struct k_msgq image_flow_task_queue;

/* GPIO state */
typedef struct {
    struct gpio_dt_spec ctrl_rx_ready_gpio;  /* P0.2: STM32 signals control frame ready (input) */
    struct gpio_dt_spec img_rx_ready_gpio;   /* P0.3: STM32 signals image frame ready (input) */
    struct gpio_callback ctrl_rx_cb_data;
    struct gpio_callback img_rx_cb_data;
    bool initialized;
} gpio_handler_state_t;

static gpio_handler_state_t gpio_state = {0};

/* Forward declarations */
static void ctrl_frame_rx_ready_isr(const struct device *dev, struct gpio_callback *cb, uint32_t pins);
static void img_frame_rx_ready_isr(const struct device *dev, struct gpio_callback *cb, uint32_t pins);

/**
 * GPIO ISR for control frame ready signal (falling edge)
 * 
 * Called when WCEPCB sets P0.2 LOW to indicate control frame ready.
 * Immediately queues PARAM_EXEC_RECV_QUEUE to SPI channel for reception.
 */
static void ctrl_frame_rx_ready_isr(const struct device *dev, struct gpio_callback *cb, uint32_t pins)
{
    ARG_UNUSED(dev);
    ARG_UNUSED(cb);
    ARG_UNUSED(pins);
    
    /* Create PARAM_EXEC_RECV_QUEUE message to SPI channel */
    MSG_T recv_msg = {0};
    recv_msg.src_task = TASK_CONTROL_FLOW_COORD;
    recv_msg.dest_task = TASK_SPI_CHANNEL;
    recv_msg.cmd = CMD_EXEC;
    recv_msg.param = PARAM_EXEC_RECV_QUEUE;
    recv_msg.priority = PRIO_NORMAL;
    recv_msg.ack = 0;
    
    /* Queue to SPI channel (non-blocking from ISR) */
    k_msgq_put(&spi_channel_queue, &recv_msg, K_NO_WAIT);
}

/**
 * GPIO ISR for image frame ready signal (falling edge)
 * 
 * Called when WCEPCB sets P0.3 LOW to indicate image data ready.
 * Queues PARAM_EXEC_FRAME_PASS directly to IFC to minimize latency.
 */
static void img_frame_rx_ready_isr(const struct device *dev, struct gpio_callback *cb, uint32_t pins)
{
    ARG_UNUSED(dev);
    ARG_UNUSED(cb);
    ARG_UNUSED(pins);
    
    /* Create PARAM_EXEC_FRAME_PASS message to IFC */
    MSG_T frame_pass = {0};
    frame_pass.dest_task = TASK_IMAGE_FLOW_COORD;
    frame_pass.cmd = CMD_EXEC;
    frame_pass.param = PARAM_EXEC_FRAME_PASS;
    frame_pass.priority = PRIO_HIGH;
    frame_pass.ack = 0;
    
    /* Queue directly to IFC (non-blocking from ISR) */
    k_msgq_put(&image_flow_task_queue, &frame_pass, K_NO_WAIT);
}

/**
 * Initialize GPIO interrupt handlers
 * Called during CMD_START (Stage 3) after all init stages are complete
 */
int gpio_ctrl_frame_handler_init(void) {
    int ret;
    
    LOG_INF("Initializing GPIO interrupt handlers...");
    
    /* 1. Configure Control Frame RX Ready GPIO (P0.2 input from STM32 PA5) */
    gpio_state.ctrl_rx_ready_gpio = (struct gpio_dt_spec)GPIO_DT_SPEC_GET(DT_NODELABEL(ctrl_frame_rx_ready), gpios);
    
    if (!device_is_ready(gpio_state.ctrl_rx_ready_gpio.port)) {
        LOG_ERR("Control RX ready GPIO port not ready");
        return -1;
    }
    
    ret = gpio_pin_configure_dt(&gpio_state.ctrl_rx_ready_gpio, GPIO_INPUT);
    if (ret < 0) {
        LOG_ERR("Failed to configure control RX ready GPIO: %d", ret);
        return -1;
    }
    
    ret = gpio_pin_interrupt_configure_dt(&gpio_state.ctrl_rx_ready_gpio, GPIO_INT_EDGE_FALLING);
    if (ret < 0) {
        LOG_ERR("Failed to configure control RX interrupt: %d", ret);
        return -1;
    }
    
    gpio_init_callback(&gpio_state.ctrl_rx_cb_data, ctrl_frame_rx_ready_isr, BIT(gpio_state.ctrl_rx_ready_gpio.pin));
    gpio_add_callback(gpio_state.ctrl_rx_ready_gpio.port, &gpio_state.ctrl_rx_cb_data);
    LOG_INF("Control frame RX ready interrupt configured on P0.%d", gpio_state.ctrl_rx_ready_gpio.pin);
    
    /* 2. Configure Image Frame RX Ready GPIO (P0.3 input from STM32 PD12) */
    gpio_state.img_rx_ready_gpio = (struct gpio_dt_spec)GPIO_DT_SPEC_GET(DT_NODELABEL(img_frame_rx_ready), gpios);
    
    if (!device_is_ready(gpio_state.img_rx_ready_gpio.port)) {
        LOG_ERR("Image RX ready GPIO port not ready");
        return -1;
    }
    
    ret = gpio_pin_configure_dt(&gpio_state.img_rx_ready_gpio, GPIO_INPUT);
    if (ret < 0) {
        LOG_ERR("Failed to configure image RX ready GPIO: %d", ret);
        return -1;
    }
    
    ret = gpio_pin_interrupt_configure_dt(&gpio_state.img_rx_ready_gpio, GPIO_INT_EDGE_FALLING);
    if (ret < 0) {
        LOG_ERR("Failed to configure image RX interrupt: %d", ret);
        return -1;
    }
    
    gpio_init_callback(&gpio_state.img_rx_cb_data, img_frame_rx_ready_isr, BIT(gpio_state.img_rx_ready_gpio.pin));
    gpio_add_callback(gpio_state.img_rx_ready_gpio.port, &gpio_state.img_rx_cb_data);
    LOG_INF("Image frame RX ready interrupt configured on P0.%d", gpio_state.img_rx_ready_gpio.pin);
    
    gpio_state.initialized = true;
    LOG_INF("GPIO interrupt handlers initialized successfully");
    
    /* Check if ctrl_frame_rx_ready line is already LOW (STM32 already sent control message) */
    int pin_state = gpio_pin_get_dt(&gpio_state.ctrl_rx_ready_gpio);
    if (pin_state == 0) {
        /* Line is LOW - STM32 initialized first and has a control message waiting */
        LOG_INF(">>> SYNC: Control frame already pending (P0.2 is LOW) - triggering immediate read <<<");
        
        /* Queue RECV_QUEUE message to SPI channel to read the waiting control message */
        MSG_T recv_msg;
        msg_init(&recv_msg);
        recv_msg.src_task = TASK_CONTROL_FLOW_COORD;
        recv_msg.dest_task = TASK_SPI_CHANNEL;
        recv_msg.cmd = CMD_EXEC;
        recv_msg.param = PARAM_EXEC_RECV_QUEUE;
        recv_msg.priority = PRIO_HIGH;
        
        k_sleep(K_MSEC(1000));  /* Short delay to ensure SPI channel is ready before queuing */   
        if (k_msgq_put(&spi_channel_queue, &recv_msg, K_NO_WAIT) == 0) {
            LOG_INF(">>> SYNC: Immediate control message read triggered - devices synced <<<");
        } else {
            LOG_ERR("Failed to queue immediate control message read");
        }
    } else {
        LOG_INF("No pending control frame (P0.2 is HIGH) - waiting for STM32");
    }
    
    return 0;
}

/**
 * Cleanup GPIO interrupt handlers
 */
void gpio_ctrl_frame_handler_cleanup(void) {
    if (!gpio_state.initialized) {
        return;
    }
    
    /* Disable interrupts */
    gpio_pin_interrupt_configure_dt(&gpio_state.ctrl_rx_ready_gpio, GPIO_INT_DISABLE);
    gpio_pin_interrupt_configure_dt(&gpio_state.img_rx_ready_gpio, GPIO_INT_DISABLE);
    
    /* Remove callbacks */
    gpio_remove_callback(gpio_state.ctrl_rx_ready_gpio.port, &gpio_state.ctrl_rx_cb_data);
    gpio_remove_callback(gpio_state.img_rx_ready_gpio.port, &gpio_state.img_rx_cb_data);
    
    gpio_state.initialized = false;
    LOG_INF("GPIO interrupt handlers cleaned up");
}
