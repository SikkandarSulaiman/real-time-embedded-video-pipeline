/**
 * SPI Channel for nRF/Zephyr
 * Migrated from Raspberry Pi radio_v2
 * Handles SPI communication with WCEPCB (STM32)
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include "message.h"
#include "shared_buffers.h"
#include "../utils/message_router.h"
#include "../coordinators/control_flow/gpio_handler.h"
#include <string.h>
#include "../coordinators/coordinators.h"
#ifdef nRF_STATIC_IMAGE
#include "../include/big_jpeg.h"
#endif

/* External buffer synchronizer queue */
extern struct k_msgq buffer_synchronizer;

LOG_MODULE_REGISTER(spi_channel, LOG_LEVEL_DBG);

/* GPIO Configuration - TX Ready signal */
#define TX_READY_GPIO_NODE DT_NODELABEL(tx_ready_signal)
#define TX_READY_GPIO_SPEC GPIO_DT_SPEC_GET(TX_READY_GPIO_NODE, gpios)

/* SPI Configuration */
#define SPI_OPERATION (SPI_WORD_SET(8) | SPI_TRANSFER_MSB)
#define SPI_FREQUENCY 16000000  /* 16 MHz */
#define MY_SPI_MASTER DT_NODELABEL(my_spi_master)

/* Thread configuration */
#define SPI_THREAD_STACK_SIZE 2560
#define SPI_THREAD_PRIORITY 7

/* Message queue */
#define QUEUE_SIZE 32
#define MSG_SIZE sizeof(MSG_T)

K_MSGQ_DEFINE(spi_channel_queue, MSG_SIZE, QUEUE_SIZE, 4);

/* External queues (defined in control_flow_coordinator.c) */
extern struct k_msgq external_rx_queue;
extern struct k_msgq external_tx_queue;
extern struct k_msgq control_flow_task_queue;
extern struct k_msgq image_flow_task_queue;

/* SPI channel state */
typedef struct {
    const struct device *spi_dev;
    struct spi_config spi_cfg;
    struct gpio_dt_spec tx_ready_gpio;       /* P0.23: Radio signals STM32 TX ready (output) */
    bool initialized;
} spi_channel_state_t;

static spi_channel_state_t spi_state = {0};

/* Thread control */
static struct k_thread spi_thread_data;
static K_THREAD_STACK_DEFINE(spi_thread_stack, SPI_THREAD_STACK_SIZE);
static bool spi_running = false;

/**
 * Early initialization: Set TX_READY GPIO HIGH before main system init
 * Call this from main() to prevent false interrupts on STM32
 */
int spi_tx_ready_gpio_early_init(void) {
    struct gpio_dt_spec tx_ready = TX_READY_GPIO_SPEC;
    int ret;
    
    if (!device_is_ready(tx_ready.port)) {
        LOG_ERR("TX ready GPIO port not ready");
        return -1;
    }
    
    /* Configure as OUTPUT_ACTIVE to start HIGH from boot */
    ret = gpio_pin_configure_dt(&tx_ready, GPIO_OUTPUT_ACTIVE);
    if (ret < 0) {
        LOG_ERR("Failed to configure TX ready GPIO: %d", ret);
        return -1;
    }
    
    /* Pin is now HIGH - prevents false triggers on STM32 (falling-edge only) */
    LOG_INF("TX_READY GPIO P0.%d configured HIGH (early init)", tx_ready.pin);
    
    return 0;
}

/**
 * Initialize SPI hardware
 */
static int spi_hw_init(void) {
    spi_channel_state_t *state = &spi_state;
    
    /* Get SPI device */
    state->spi_dev = DEVICE_DT_GET(MY_SPI_MASTER);
    if (!device_is_ready(state->spi_dev)) {
        LOG_ERR("SPI device not ready");
        return -1;
    }
    
    /* Configure SPI */
    state->spi_cfg.operation = SPI_OPERATION;
    state->spi_cfg.frequency = SPI_FREQUENCY;
    state->spi_cfg.slave = 0;
    
    /* Get TX Ready GPIO spec (already configured in early_init) */
    state->tx_ready_gpio = (struct gpio_dt_spec)TX_READY_GPIO_SPEC;
    
    /* Verify GPIO is ready (should already be configured from early init) */
    if (!device_is_ready(state->tx_ready_gpio.port)) {
        LOG_ERR("TX ready GPIO port not ready");
        return -1;
    }

    state->initialized = true;
    LOG_INF("SPI hardware initialized @ %u Hz", SPI_FREQUENCY);
    return 0;
}

/**
 * Send data via SPI
 */
static int spi_send(const uint8_t *data, uint32_t len) {
    spi_channel_state_t *state = &spi_state;
    
    if (!state->initialized || !data || len == 0) {
        return -1;
    }
    
    /* Small stack buffer for dummy RX data (we discard received data) */
    uint8_t dummy_rx[16];
    
    struct spi_buf tx_buf = {
        .buf = (void *)data,
        .len = len
    };
    
    struct spi_buf rx_buf = {
        .buf = dummy_rx,
        .len = sizeof(dummy_rx)  /* Only need small buffer, Zephyr handles the rest */
    };
    
    const struct spi_buf_set tx_bufs = {
        .buffers = &tx_buf,
        .count = 1
    };
    
    const struct spi_buf_set rx_bufs = {
        .buffers = &rx_buf,
        .count = 1
    };
    
    /* Generate single falling-edge pulse for STM32 (pin is HIGH by default) */
    gpio_pin_set_dt(&state->tx_ready_gpio, 0);  /* HIGH->LOW: triggers STM32 falling-edge interrupt */
    k_sleep(K_MSEC(1000));  /* Hold LOW for 4 ms to ensure STM32 detects it */
    int ret = spi_transceive(state->spi_dev, &state->spi_cfg, &tx_bufs, &rx_bufs);
    gpio_pin_set_dt(&state->tx_ready_gpio, 1);  /* Return to HIGH (idle state) immediately */
    
    
    if (ret < 0) {
        LOG_ERR("SPI send failed: %d", ret);
        return -1;
    }
    
    return 0;
}

/**
 * Receive data via SPI
 */
static int spi_recv(uint8_t *data, uint32_t len) {
    spi_channel_state_t *state = &spi_state;
    
    if (!state->initialized || !data || len == 0) {
        return -1;
    }
    
    /* Use destination buffer for TX too - we're overwriting it anyway with RX data */
    struct spi_buf tx_buf = {
        .buf = data,
        .len = len
    };
    
    struct spi_buf rx_buf = {
        .buf = data,
        .len = len
    };
    
    const struct spi_buf_set tx_bufs = {
        .buffers = &tx_buf,
        .count = 1
    };
    
    const struct spi_buf_set rx_bufs = {
        .buffers = &rx_buf,
        .count = 1
    };
    
    int ret = spi_transceive(state->spi_dev, &state->spi_cfg, &tx_bufs, &rx_bufs);
    
    if (ret < 0) {
        LOG_ERR("SPI recv failed: %d", ret);
        return -1;
    }
    
    return 0;
}

/**
 * Handle CMD_EXEC operations
 */
static void handle_exec(MSG_T *msg) {
    if (!msg) return;
    
    switch (msg->param) {
        case PARAM_EXEC_OPEN:
            LOG_DBG("SPI: OPEN command");
            msg->ack = (spi_hw_init() == 0) ? 1 : -1;
            break;
            
        case PARAM_EXEC_CLOSE:
            LOG_DBG("SPI: CLOSE command");
            spi_state.initialized = false;
            msg->ack = 1;
            break;
            
        case PARAM_EXEC_SEND:
            LOG_DBG("SPI: SEND command, size=%u", msg->shared_buf.size);
            msg->ack = -1;
            {
                uint8_t buffer_index = msg->shared_buf.index;
                const uint8_t *buffer_addr = shared_buf_get(buffer_index);
                uint32_t buffer_size = msg->shared_buf.size;
                
                if (buffer_addr && buffer_size > 0) {
                    LOG_DBG("SPI: sending %u bytes from shared buffer %u", buffer_size, buffer_index);
                    int rc = spi_send(buffer_addr, sizeof(MSG_T));
                    msg->ack = (rc == 0) ? 1 : -1;
                    LOG_DBG("SPI: SEND completed with ack=%d", msg->ack);
                } else {
                    LOG_ERR("SPI: invalid send buffer or payload");
                }
            }
            break;
            
        case PARAM_EXEC_SEND_QUEUE:
            /* Dequeue from external_tx_queue and send via SPI */
            LOG_DBG("SPI: SEND_QUEUE command");
            msg->ack = -1;
            {
                MSG_T tx_msg;
                
                /* Dequeue message to send */
                if (k_msgq_get(&external_tx_queue, &tx_msg, K_NO_WAIT) == 0) {
                    LOG_DBG("SPI: SEND_QUEUE dequeued message id=0x%08X", tx_msg.msg_id);
                    int rc = spi_send((uint8_t*)&tx_msg, sizeof(MSG_T));
                    msg->ack = (rc == 0) ? 1 : -1;
                    LOG_DBG("SPI: SEND_QUEUE completed, ack=%d", msg->ack);
                } else {
                    LOG_WRN("SPI: SEND_QUEUE - no message in queue");
                    msg->ack = -1;
                }
            }
            break;
            
        case PARAM_EXEC_RECV:
            LOG_DBG("SPI: RECV command (legacy), size=%u", msg->shared_buf.size);
            msg->ack = -1;
            {
                uint32_t req_len = msg->shared_buf.size;
                uint8_t *buffer_addr = shared_buf_get(msg->shared_buf.index);
                
                if (buffer_addr && req_len > 0) {
                    LOG_DBG("SPI: receiving %u bytes into shared buffer %u", req_len, msg->shared_buf.index);
                    int rc = spi_recv(buffer_addr, req_len);
                    msg->ack = (rc == 0) ? 1 : -1;
                    msg->p2 = (uint16_t)req_len;
                } else {
                    LOG_ERR("SPI: invalid recv buffer");
                }
            }
            break;
            
        case PARAM_EXEC_RECV_QUEUE:
            /* Receive into buffer and push to synchronizer for image data pipeline */
            LOG_DBG("SPI: RECV_QUEUE command (image pipeline)");
            msg->ack = -1;
            {
                uint32_t req_len = msg->shared_buf.size;
                uint8_t *buffer_addr = shared_buf_get(msg->shared_buf.index);

                LOG_DBG("SPI: REQ_LEN=%u for buffer index %u address %p", req_len, msg->shared_buf.index, (void*)buffer_addr);
                
                if (buffer_addr && req_len > 0) {
#ifdef nRF_STATIC_IMAGE
                    /* Static image mode: handle header and image data */
                    static uint32_t offset = 0;
                    
                    LOG_DBG("SPI: RECV_QUEUE req_len=%u, buf_idx=%u", req_len, msg->shared_buf.index);
                    
                    /* CRITICAL: Check if synchronizer has space BEFORE filling buffer */
                    while (k_msgq_num_used_get(&buffer_synchronizer) >= 2) {
                        LOG_DBG("SPI: buffer_synchronizer full (2/2), waiting for TCP to consume...");
                        k_msleep(1);  /* Wait for TCP to dequeue */
                    }
                    LOG_DBG("SPI: synchronizer has space, proceeding with buffer fill");
                    
                    if (req_len == 4) {
                        /* First chunk: Generate 4-byte header with frame size */
                        buffer_addr[0] = (FIXED_IMAGE_SIZE) & 0xFF;
                        buffer_addr[1] = (FIXED_IMAGE_SIZE >> 8) & 0xFF;
                        buffer_addr[2] = (FIXED_IMAGE_SIZE >> 16) & 0xFF;
                        buffer_addr[3] = (FIXED_IMAGE_SIZE >> 24) & 0xFF;
                        
                        LOG_INF("SPI: Generated header: [0]=0x%02X [1]=0x%02X [2]=0x%02X [3]=0x%02X (FIXED_IMAGE_SIZE=%u)",
                                buffer_addr[0], buffer_addr[1], buffer_addr[2], buffer_addr[3], FIXED_IMAGE_SIZE);
                        
                        msg->ack = 1;
                        offset = 0;  /* Reset offset for image data */
                    } else {
                        /* Subsequent chunks: memcpy image data */
                        uint32_t copy_len = req_len;
                        if (offset + copy_len > FIXED_IMAGE_SIZE) {
                            copy_len = FIXED_IMAGE_SIZE - offset;
                        }
                        
                        if (copy_len > 0) {
                            memcpy(buffer_addr, &fixed_image_data[offset], copy_len);
                            offset += copy_len;
                            msg->ack = 1;
                            LOG_DBG("SPI: memcpy %u bytes (offset=%u) into buffer %u", 
                                    copy_len, offset - copy_len, msg->shared_buf.index);
                        } else {
                            msg->ack = -1;
                        }
                    }
                    
                    /* Push to buffer_synchronizer (should never block since we checked space) */
                    if (msg->ack > 0) {
                        MSG_T sync_msg = {0};
                        sync_msg.shared_buf.index = msg->shared_buf.index;
                        sync_msg.shared_buf.size = req_len;
                        int ret = k_msgq_put(&buffer_synchronizer, &sync_msg, K_NO_WAIT);
                        if (ret != 0) {
                            LOG_ERR("SPI: Failed to enqueue to synchronizer (should never happen!)");
                            msg->ack = -1;
                        } else {
                            /* Keep shared_buf fields in ACK for IFC tracking */
                            msg->shared_buf.size = req_len;
                        }
                    }
#else
                    LOG_DBG("SPI: receiving %u bytes into shared buffer %u", req_len, msg->shared_buf.index);
                    int rc = spi_recv(buffer_addr, req_len);
                    
                    if (rc == 0) {
                        msg->ack = 1;
                        msg->shared_buf.size = req_len;  /* Keep in shared_buf for IFC */
                        
                        /* Push to buffer_synchronizer for TCP to consume */
                        MSG_T sync_msg = {0};
                        sync_msg.payload[0] = msg->shared_buf.index;
                        sync_msg.p2 = req_len;
                        k_msgq_put(&buffer_synchronizer, &sync_msg, K_NO_WAIT);
                    } else {
                        msg->ack = -1;
                    }
#endif
                } else {
                    LOG_ERR("SPI: invalid recv buffer");
                }
            }
            break;
            
        default:
            LOG_WRN("SPI: unknown EXEC param 0x%02X", msg->param);
            msg->ack = -1;
            break;
    }
}

/**
 * SPI worker thread - processes requests from message queue
 */
static void spi_channel_worker_thread(void *arg1, void *arg2, void *arg3) {
    ARG_UNUSED(arg1);
    ARG_UNUSED(arg2);
    ARG_UNUSED(arg3);
    
    MSG_T msg;
    
    LOG_INF("SPI channel worker thread started");
    
    /* Initialize hardware */
    if (spi_hw_init() != 0) {
        LOG_ERR("SPI: Failed to initialize hardware");
        return;
    }
    
    while (spi_running) {
        /* Wait for messages (500ms timeout) */
        int ret = k_msgq_get(&spi_channel_queue, &msg, K_MSEC(500));
        
        if (ret != 0) {
            /* Timeout, continue */
            continue;
        }
        
        /* Handle message based on command */
        switch (msg.cmd) {
            case CMD_INIT:
                LOG_DBG("SPI: INIT");
                msg.ack = 1;
                break;
                
            case CMD_START:
                LOG_DBG("SPI: START");
                msg.ack = 1;
                break;
                
            case CMD_STOP:
                LOG_DBG("SPI: STOP");
                spi_running = false;
                msg.ack = 1;
                break;
                
            case CMD_EXEC:
                /* Delegate to handler function */
                handle_exec(&msg);
                break;
                
            default:
                LOG_WRN("SPI: unsupported cmd 0x%02X", msg.cmd);
                msg.ack = -1;
                break;
        }
        
        /* Route response back to sender if this was a command from another task */
        /* Only route if SPI is NOT the originator */
        if (msg.ack != 0 && msg.src_task != TASK_SPI_CHANNEL) {
            route_message(&msg);
        }
    }
    
    LOG_INF("SPI channel worker thread stopped");
}

/**
 * Initialize SPI channel
 */
int spi_channel_init(void) {
    spi_running = true;
    
    /* Create worker thread */
    k_thread_create(&spi_thread_data, spi_thread_stack,
                    K_THREAD_STACK_SIZEOF(spi_thread_stack),
                    spi_channel_worker_thread,
                    NULL, NULL, NULL,
                    SPI_THREAD_PRIORITY, 0, K_NO_WAIT);
    
    k_thread_name_set(&spi_thread_data, "spi_channel");
    
    LOG_INF("SPI channel initialized");
    return 0;
}

/**
 * Get SPI channel queue (for other modules to send messages)
 */
struct k_msgq* spi_channel_get_queue(void) {
    return &spi_channel_queue;
}
