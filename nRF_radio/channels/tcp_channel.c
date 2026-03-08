/**
 * TCP Channel for nRF/Zephyr
 * Migrated from Raspberry Pi radio_v2
 * Handles TCP communication with receiver (Python)
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/socket.h>
#include "message.h"
#include "shared_buffers.h"
#include "../utils/message_router.h"
#include <string.h>
#include <errno.h>

LOG_MODULE_REGISTER(tcp_channel, LOG_LEVEL_DBG);

/* TCP Configuration */
#ifndef CONFIG_APP_TCP_SERVER_IP
#define CONFIG_APP_TCP_SERVER_IP "192.168.1.100"
#endif
#ifndef CONFIG_APP_TCP_SERVER_PORT
#define CONFIG_APP_TCP_SERVER_PORT 60010
#endif

/* Thread configuration */
#define TCP_THREAD_STACK_SIZE 3072
#define TCP_THREAD_PRIORITY 8
#define TCP_RECONNECT_INTERVAL_MS 1500

/* Message queue */
#define QUEUE_SIZE 64
#define MSG_SIZE sizeof(MSG_T)

K_MSGQ_DEFINE(tcp_channel_queue, MSG_SIZE, QUEUE_SIZE, 4);

/* External queues */
extern struct k_msgq control_flow_task_queue;
extern struct k_msgq image_flow_task_queue;

/* External buffer synchronizer queue */
extern struct k_msgq buffer_synchronizer;

/* TCP channel state */
typedef struct {
    int socket_fd;
    char server_ip[64];
    uint16_t server_port;
    bool connected;
    bool auto_reconnect;
} tcp_channel_state_t;

static tcp_channel_state_t tcp_state = {
    .socket_fd = -1,
    .connected = false,
    .auto_reconnect = true,
};
static bool tcp_open_requested = false;

/* Thread control */
static struct k_thread tcp_thread_data;
static K_THREAD_STACK_DEFINE(tcp_thread_stack, TCP_THREAD_STACK_SIZE);
static bool tcp_running = false;



/**
 * Connect to TCP server
 */
static int tcp_connect_internal(void) {
    struct sockaddr_in server_addr;
    
    if (tcp_state.connected) {
        return 0;
    }
    
    tcp_state.socket_fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (tcp_state.socket_fd < 0) {
        int err = errno;
        LOG_ERR("TCP: Failed to create socket: %d (%s)", err, strerror(err));
        return -1;
    }
    
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(tcp_state.server_port);
    
    if (zsock_inet_pton(AF_INET, tcp_state.server_ip, &server_addr.sin_addr) <= 0) {
        LOG_ERR("TCP: Invalid server address: %s", tcp_state.server_ip);
        close(tcp_state.socket_fd);
        tcp_state.socket_fd = -1;
        return -1;
    }
    
    LOG_INF("TCP: Connecting to %s:%u...", tcp_state.server_ip, tcp_state.server_port);
    
    if (connect(tcp_state.socket_fd, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        int err = errno;
        LOG_ERR("TCP: Failed to connect to server: %d (%s)", err, strerror(err));
        close(tcp_state.socket_fd);
        tcp_state.socket_fd = -1;
        return -1;
    }
    
    tcp_state.connected = true;
    LOG_INF("TCP: Connected successfully");
    return 0;
}

/**
 * Send data via TCP
 */
static int tcp_send(const uint8_t *data, uint32_t len) {
    if (!tcp_state.connected) {
        if (tcp_state.auto_reconnect) {
            if (tcp_connect_internal() < 0) {
                return -1;
            }
        } else {
            return -1;
        }
    }

    if (len == 4) {
        LOG_DBG("TCP: Header bytes: [0]=0x%02X [1]=0x%02X [2]=0x%02X [3]=0x%02X", 
                data[0], data[1], data[2], data[3]);
    }

    /* Send data */
    uint32_t total_sent = 0;
    while (total_sent < len) {
        ssize_t sent = send(tcp_state.socket_fd, data + total_sent, len - total_sent, 0);
        if (sent <= 0) {
            int err = errno;
            LOG_ERR("TCP: Failed to send data: %d (%s)", err, strerror(err));
            tcp_state.connected = false;
            close(tcp_state.socket_fd);
            tcp_state.socket_fd = -1;
            return -1;
        }
        total_sent += sent;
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
            LOG_DBG("TCP: OPEN command");
            tcp_open_requested = true;
            if (tcp_state.connected) {
                msg->ack = 1;
                break;
            }

            while (tcp_running && tcp_open_requested && !tcp_state.connected) {
                if (tcp_connect_internal() == 0) {
                    break;
                }
                k_sleep(K_MSEC(TCP_RECONNECT_INTERVAL_MS));
            }

            msg->ack = tcp_state.connected ? 1 : -1;
            break;
            
        case PARAM_EXEC_CLOSE:
            LOG_DBG("TCP: CLOSE command");
            tcp_open_requested = false;
            if (tcp_state.socket_fd >= 0) {
                close(tcp_state.socket_fd);
                tcp_state.socket_fd = -1;
            }
            tcp_state.connected = false;
            msg->ack = 1;
            break;
            
        case PARAM_EXEC_SEND:
            LOG_DBG("TCP: SEND command (legacy), len=%u", msg->p2);
            msg->ack = -1;
            {
                uint32_t len = msg->p2;
                const uint8_t *buffer_addr = NULL;
                
                if (len > 0) {
                    if (len <= 4) {
                        /* Small data (≤4 bytes) stored in payload field */
                        buffer_addr = (const uint8_t *)&msg->payload[0];
                        LOG_DBG("TCP: sending %u bytes from inline payload", len);
                    } else {
                        /* Large data uses shared buffer */
                        buffer_addr = shared_buf_get((uint8_t)msg->val1_u32);
                        if (!buffer_addr) {
                            LOG_ERR("TCP: invalid send buffer id %u", msg->val1_u32);
                            break;
                        }
                        LOG_DBG("TCP: sending %u bytes from shared buffer %u", len, msg->val1_u32);
                    }
                    
                    int rc = tcp_send(buffer_addr, len);
                    msg->ack = (rc == 0) ? 1 : -1;
                    msg->p2 = (uint16_t)len;
                } else {
                    LOG_ERR("TCP: invalid send len %u", len);
                }
            }
            break;
            
        case PARAM_EXEC_SEND_QUEUE:
            /* Check buffer_synchronizer for ready buffers and transmit */
            LOG_DBG("TCP: SEND_QUEUE command");
            msg->ack = -1;
            {
                MSG_T sync_msg;
                if (k_msgq_get(&buffer_synchronizer, &sync_msg, K_FOREVER) == 0) {
                    /* Got a buffer ready to transmit */
                    uint8_t buf_idx = sync_msg.shared_buf.index;
                    uint32_t size = sync_msg.shared_buf.size;
                    
                    const uint8_t *buffer_addr = shared_buf_get(buf_idx);
                    if (buffer_addr && size > 0) {
                        LOG_DBG("TCP: transmitting %u bytes from buffer %u (via synchronizer)", size, buf_idx);
                        int rc = tcp_send(buffer_addr, size);
                        
                        /* Fill response message with shared_buf fields for IFC */
                        msg->ack = (rc == 0) ? 1 : -1;
                        msg->shared_buf.index = buf_idx;
                        msg->shared_buf.size = size;
                    } else {
                        LOG_ERR("TCP: invalid buffer from synchronizer: idx=%u, size=%u", buf_idx, size);
                        msg->ack = -1;
                    }
                } else {
                    LOG_DBG("TCP: SEND_QUEUE - no buffer ready in synchronizer");
                    msg->ack = 0;  /* No error, just nothing to send */
                }
            }
            break;
            
        case PARAM_EXEC_RECV:
            LOG_DBG("TCP: RECV command");
            msg->ack = -1;
            LOG_WRN("TCP: RECV not implemented");
            break;
            
        default:
            LOG_WRN("TCP: unknown EXEC param 0x%02X", msg->param);
            msg->ack = -1;
            break;
    }
}

/**
 * TCP worker thread - processes requests from message queue
 */
static void tcp_channel_worker_thread(void *arg1, void *arg2, void *arg3) {
    ARG_UNUSED(arg1);
    ARG_UNUSED(arg2);
    ARG_UNUSED(arg3);
    
    MSG_T msg;
    bool initialized = false;
    
    LOG_INF("TCP: Thread created - waiting for INIT");
    
    while (tcp_running) {
        /* Wait for messages (500ms timeout) */
        int ret = k_msgq_get(&tcp_channel_queue, &msg, K_MSEC(500));
        if (ret != 0) {
            continue;
        }
        
        /* Handle message based on command */
        switch (msg.cmd) {
            case CMD_INIT:
                if (!initialized) {
                    LOG_INF("TCP: INIT");
                    initialized = true;
                    LOG_INF("TCP: INIT complete");
                    msg.ack = 1;
                } else {
                    LOG_DBG("TCP: INIT - Already initialized");
                    msg.ack = 1;
                }
                break;
                
            case CMD_START:
                if (initialized) {
                    LOG_INF("TCP: START");
                    msg.ack = 1;
                } else {
                    LOG_ERR("TCP: START failed - not initialized");
                    msg.ack = -1;
                }
                break;
                
            case CMD_STOP:
                LOG_DBG("TCP: STOP");
                tcp_running = false;
                msg.ack = 1;
                break;
                
            case CMD_EXEC:
                /* Delegate to handler function */
                handle_exec(&msg);
                break;
                
            default:
                LOG_WRN("TCP: unsupported cmd 0x%02X", msg.cmd);
                msg.ack = -1;
                break;
        }
        
        /* Route response back to sender if this was a command from another task */
        /* Only route if TCP is NOT the originator */
        if (msg.ack != 0 && msg.src_task != TASK_TCP_CHANNEL) {
            route_message(&msg);
        }
    }
    
    LOG_INF("TCP channel worker thread stopped");
}

/**
 * Initialize TCP channel
 */
int tcp_channel_init(void) {
    /* Setup server configuration */
    strncpy(tcp_state.server_ip, CONFIG_APP_TCP_SERVER_IP, sizeof(tcp_state.server_ip) - 1);
    tcp_state.server_ip[sizeof(tcp_state.server_ip) - 1] = '\0';
    tcp_state.server_port = CONFIG_APP_TCP_SERVER_PORT;
    
    tcp_running = true;
    
    /* Create worker thread */
    k_thread_create(&tcp_thread_data, tcp_thread_stack,
                    K_THREAD_STACK_SIZEOF(tcp_thread_stack),
                    tcp_channel_worker_thread,
                    NULL, NULL, NULL,
                    TCP_THREAD_PRIORITY, 0, K_NO_WAIT);
    
    k_thread_name_set(&tcp_thread_data, "tcp_channel");
    
    LOG_INF("TCP channel initialized for %s:%u", tcp_state.server_ip, tcp_state.server_port);
    return 0;
}

/**
 * Get TCP channel queue (for other modules to send messages)
 */
struct k_msgq* tcp_channel_get_queue(void) {
    return &tcp_channel_queue;
}

/**
 * Check if TCP is connected
 */
bool tcp_channel_is_connected(void) {
    return tcp_state.connected;
}

/**
 * Set TCP enabled/disabled
 */
int tcp_channel_set_enabled(bool enable) {
    tcp_open_requested = enable;
    if (!enable && tcp_state.socket_fd >= 0) {
        close(tcp_state.socket_fd);
        tcp_state.socket_fd = -1;
        tcp_state.connected = false;
    }
    return 0;
}
