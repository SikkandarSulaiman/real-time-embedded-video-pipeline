#include "spi_channel.h"
#include "log.h"
#include "msg_queue.h"
#include "task_queues.h"
#include "message_router.h"
#include "shared_buffers.h"
#include "message.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <linux/spi/spidev.h>
#include <pthread.h>
#include <time.h>
#include <wiringPi.h>

/* SPI Configuration */
#define SPI_COM_SPEED (16000000U)
#define SPI_HS_SPEED (1000000U)
#define SPI_BITS_PER_WORD (8U)

/* GPIO Configuration */
#define SPI_SIGNAL_PIN_WPI 3
#define SPI_SIGNAL_LOW 0
#define SPI_SIGNAL_HIGH 1
#define SPI_HS_BYTE (0xABU)

/* SPI channel private data */
typedef struct {
    spi_config_t config;
    int fd;
    volatile uint8_t edge_detected;
    
    /* Task queue for this channel (receives commands from coordinator/main) */
    msg_queue_t task_queue;
    
    /* Worker thread */
    pthread_t worker_thread;
    volatile bool worker_running;
} spi_channel_priv_t;

static spi_channel_priv_t spi_priv = {
    .config = SPI_DEFAULT_CONFIG,
    .fd = -1,
    .task_queue = NULL,
    .worker_thread = 0,
    .worker_running = false,
};

static uint8_t spi_placehold_buffer[4*1024U];

/* GPIO ISR for slave ready signal */
static void slave_ready_edge_isr(void) {
    spi_priv.edge_detected = 1;
}

static uint64_t monotonic_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ((uint64_t)ts.tv_sec * 1000000ULL) + (uint64_t)(ts.tv_nsec / 1000ULL);
}

/* Wait for STM32 slave to assert ready signal */
static int spi_wait_for_slave_ready(bool allow_timeout) {
    uint32_t edge_detection_timeout = 1000000U;

    LOG_DEBUG("Starting slave wait");
    uint64_t start_us = monotonic_us();
    uint64_t elapsed_us = 0U;
    while (1) {
        int pin_state = digitalRead(SPI_SIGNAL_PIN_WPI);
        int pin_low = (pin_state == SPI_SIGNAL_LOW);
        elapsed_us = monotonic_us() - start_us;
        int edge_ok = (allow_timeout && (elapsed_us >= edge_detection_timeout)) ||
                      spi_priv.edge_detected;

        if (pin_low && edge_ok) break;

        usleep(1);
    }
    LOG_DEBUG("Slave RDY detected after %llu us", (unsigned long long)elapsed_us);
    spi_priv.edge_detected = 0;
    return 0;
}

static int spi_channel_open(void) {
    spi_channel_priv_t *priv = &spi_priv;
    uint8_t mode = SPI_MODE_0;
    uint8_t bits_per_word = SPI_BITS_PER_WORD;
    uint32_t max_speed = SPI_COM_SPEED;
    
    /* Open SPI device */
    priv->fd = open(priv->config.device, O_RDWR);
    if (priv->fd < 0) {
        LOG_ERROR("Failed to open SPI device: %s", priv->config.device);
        return -1;
    }
    
    /* Configure SPI mode */
    if (ioctl(priv->fd, SPI_IOC_WR_MODE, &mode) < 0) {
        LOG_ERROR("Failed to set SPI mode");
        close(priv->fd);
        return -1;
    }
    
    /* Configure bits per word */
    if (ioctl(priv->fd, SPI_IOC_WR_BITS_PER_WORD, &bits_per_word) < 0) {
        LOG_ERROR("Failed to set SPI bits per word");
        close(priv->fd);
        return -1;
    }
    
    /* Configure max speed */
    if (ioctl(priv->fd, SPI_IOC_WR_MAX_SPEED_HZ, &max_speed) < 0) {
        LOG_ERROR("Failed to set SPI speed");
        close(priv->fd);
        return -1;
    }
    
    /* Setup GPIO for handshake signal */
    if (wiringPiSetup() == -1) {
        LOG_ERROR("Failed to initialize wiringPi");
        close(priv->fd);
        return -1;
    }
    
    pinMode(SPI_SIGNAL_PIN_WPI, INPUT);
    
    if (wiringPiISR(SPI_SIGNAL_PIN_WPI, INT_EDGE_RISING, &slave_ready_edge_isr) == -1) {
        LOG_ERROR("Failed to setup GPIO ISR");
        close(priv->fd);
        return -1;
    }

    priv->edge_detected = 1;
    LOG_INFO("SPI: GPIO handshake enabled on pin %d", SPI_SIGNAL_PIN_WPI);
    
    LOG_INFO("SPI channel opened: %s @ %u Hz", priv->config.device, max_speed);
    return 0;
}

static int spi_channel_close(void) {
    spi_channel_priv_t *priv = &spi_priv;
    
    if (priv->fd >= 0) {
        close(priv->fd);
        priv->fd = -1;
    }
    
    LOG_INFO("SPI channel closed");
    return 0;
}

static int spi_channel_send(const uint8_t *data, uint32_t len, uint32_t timeout_ms) {
    (void)timeout_ms;
    spi_channel_priv_t *priv = &spi_priv;
    
    if (!data || len == 0) return -1;
    
    /* Wait for slave ready */
    if (spi_wait_for_slave_ready(true) < 0) {
        return -1;
    }
    
    /* Prepare SPI transfer */
    uint8_t *tx_buf = (uint8_t *)data;
    uint8_t *rx_buf = spi_placehold_buffer;
    
    struct spi_ioc_transfer tr = {
        .tx_buf = (unsigned long)tx_buf,
        .rx_buf = (unsigned long)rx_buf,
        .speed_hz = SPI_COM_SPEED,
        .len = len,
    };
    
    /* Perform transfer */
    if (ioctl(priv->fd, SPI_IOC_MESSAGE(1), &tr) < 0) {
        LOG_ERROR("SPI send failed");
        return -1;
    }
    
    return 0;
}

static int spi_channel_recv(uint8_t *data, uint32_t max_len, uint32_t *out_len, uint32_t timeout_ms, bool allow_timeout) {
    (void)timeout_ms;
    spi_channel_priv_t *priv = &spi_priv;
    
    if (!data || !out_len || max_len == 0) return -1;
    
    /* Wait for slave ready */
    if (spi_wait_for_slave_ready(allow_timeout) < 0) {
        return -1;
    }
    
    /* Prepare SPI transfer */
    uint8_t *tx_buf = spi_placehold_buffer;
    
    struct spi_ioc_transfer tr = {
        .tx_buf = (unsigned long)tx_buf,
        .rx_buf = (unsigned long)data,
        .speed_hz = SPI_COM_SPEED,
        .len = max_len,
    };
    
    /* Perform transfer */
    if (ioctl(priv->fd, SPI_IOC_MESSAGE(1), &tr) < 0) {
        LOG_ERROR("SPI recv failed");
        return -1;
    }

    *out_len = max_len;
    return 0;
}

int spi_channel_setup(const spi_config_t *config) {
    spi_channel_priv_t *priv = &spi_priv;
    
    if (!config) {
        return -1;
    }
    
    memset(priv, 0, sizeof(spi_channel_priv_t));
    memcpy(&priv->config, config, sizeof(spi_config_t));
    priv->fd = -1;
    
    LOG_INFO("SPI channel configured: %s", config->device);
    return 0;
}

/* ===== Message Queue Worker Thread Implementation ===== */

/* Handler for CMD_EXEC operations */
static void handle_exec(MSG_T *msg) {
    switch (msg->param) {
        case PARAM_EXEC_OPEN:
            LOG_DEBUG("SPI worker: OPEN command");
            msg->ack = (spi_channel_open() == 0) ? 1 : -1;
            break;
            
        case PARAM_EXEC_CLOSE:
            LOG_DEBUG("SPI worker: CLOSE command");
            msg->ack = (spi_channel_close() == 0) ? 1 : -1;
            break;
            
        case PARAM_EXEC_SEND:
            LOG_DEBUG("SPI worker: SEND command %d", msg->p2);
            msg->ack = -1;
            if (msg->p2 > 0) {
                const uint8_t *buffer_addr;
                if (msg->p2 <= 4) {
                    /* Small data (≤4 bytes) stored in payload field */
                    buffer_addr = (const uint8_t *)&msg->payload[0];
                    LOG_DEBUG("SPI worker: sending %u bytes from inline payload", msg->p2);
                } else {
                    /* Large data uses shared buffer */
                    buffer_addr = (const uint8_t *)shared_buf_get((uint8_t)msg->val1_u32);
                    if (!buffer_addr) {
                        LOG_ERROR("SPI worker: invalid send buffer id %u", msg->val1_u32);
                        msg->ack = -1;
                        break;
                    }
                    LOG_DEBUG("SPI worker: sending %u bytes from shared buffer %u", msg->p2, msg->val1_u32);
                }
                int rc = spi_channel_send(buffer_addr, msg->p2, 0);
                msg->ack = (rc == 0) ? 1 : -1;
            } else {
                LOG_ERROR("SPI worker: invalid send payload");
            }
            break;
            
        case PARAM_EXEC_RECV:
            LOG_DEBUG("SPI worker: RECV command %d", msg->p2);
            msg->ack = -1;
            {
                uint32_t req_len = msg->p2;
                uint32_t out_len = 0;
                uint8_t *buffer_addr;
                
                if (req_len > 0) {
                    if (req_len <= 4) {
                        /* Small data (≤4 bytes) stored in payload field */
                        buffer_addr = (uint8_t *)&msg->payload[0];
                        LOG_DEBUG("SPI worker: receiving %u bytes into inline payload", req_len);
                    } else {
                        /* Large data uses shared buffer */
                        buffer_addr = shared_buf_get((uint8_t)msg->val1_u32);
                        if (!buffer_addr) {
                            LOG_ERROR("SPI worker: invalid recv buffer id %u", msg->val1_u32);
                            break;
                        }
                        LOG_DEBUG("SPI worker: receiving %u bytes into shared buffer %u", req_len, msg->val1_u32);
                    }
                    
                    /* Control messages (16 bytes) use timeout, large data doesn't */
                    bool allow_timeout = (req_len == sizeof(MSG_T));
                    int rc = spi_channel_recv(buffer_addr, req_len, &out_len, 0, allow_timeout);
                    msg->ack = (rc == 0) ? 1 : -1;
                    msg->p2 = (uint16_t)out_len;
                }
            }
            break;
            
        default:
            LOG_WARN("SPI worker: unknown EXEC param 0x%02X", msg->param);
            msg->ack = -1;
            break;
    }
}

/* SPI worker thread - processes requests from message queue */
static void* spi_channel_worker_thread(void *arg) {
    (void)arg;
    uint8_t msg_prio = 0;
    MSG_T msg = {0};
    spi_channel_priv_t *priv = &spi_priv;
    
    LOG_INFO("SPI channel worker thread started");
    
    while (priv->worker_running) {
        /* Wait for internal messages on task queue (500ms timeout) */
        int ret = msg_queue_get(priv->task_queue, &msg, &msg_prio, 500);
        
        if (ret < 0) {
            /* Timeout, check running flag and continue */
            continue;
        }

        /* Handle message based on command */
        switch (msg.cmd) {
            case CMD_INIT:
                LOG_DEBUG("SPI worker: INIT");
                msg.ack = 1;
                break;
                
            case CMD_START:
                LOG_DEBUG("SPI worker: START");
                msg.ack = 1;
                break;
                
            case CMD_STOP:
                LOG_DEBUG("SPI worker: STOP");
                msg.ack = 1;
                break;
                
            case CMD_EXEC:
                /* Delegate to handler function */
                handle_exec(&msg);
                break;
                
            default:
                LOG_WARN("SPI worker: unsupported cmd 0x%02X", msg.cmd);
                msg.ack = -1;
                break;
        }
        
        /* Route response back to sender */
        if (msg.ack != 0) {
            LOG_DEBUG("SPI worker: routing response message %08X", msg.msg_id);
            route_message(&msg);
        }
    }
    
    LOG_INFO("SPI channel worker thread stopped");
    return NULL;
}

/* Get task queue for sending commands to SPI channel */
msg_queue_t channel_spi_get_task_queue(void) {
    spi_channel_priv_t *priv = &spi_priv;
    return priv->task_queue;
}

/* Start SPI channel worker thread */
int channel_spi_start_workers(void) {
    spi_channel_priv_t *priv = &spi_priv;
    
    if (priv->worker_running) {
        LOG_WARN("SPI: Workers already running");
        return 0;
    }
    
    /* Get task queue for this channel (created by task_queues_init) */
    priv->task_queue = g_spi_channel_task_queue;
    if (!priv->task_queue) {
        LOG_ERROR("SPI: Task queue not initialized");
        return -1;
    }
    
    /* Create worker thread */
    if (pthread_create(&priv->worker_thread, NULL, spi_channel_worker_thread, NULL) != 0) {
        LOG_ERROR("SPI: Failed to create worker thread");
        return -1;
    }

    priv->worker_running = true;
    LOG_INFO("SPI: Worker thread started");
    return 0;
}

/* Stop SPI channel worker thread */
int channel_spi_stop_workers(void) {
    spi_channel_priv_t *priv = &spi_priv;
    
    if (!priv->worker_running) {
        return 0;
    }
    
    priv->worker_running = false;
    
    if (priv->worker_thread) {
        pthread_join(priv->worker_thread, NULL);
        priv->worker_thread = 0;
    }
    
    LOG_INFO("SPI: Worker thread stopped");
    return 0;
}

/* Check if workers are running */
int channel_spi_workers_running(void) {
    return spi_priv.worker_running ? 1 : 0;
}

