#include "tcp_channel.h"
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
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <errno.h>
#include <pthread.h>

// #define TEMPORARILY_DISABLE_TCP

/* TCP channel state */
typedef struct {
    int socket_fd;
    char server_ip[64];
    uint16_t server_port;
    bool connected;
    bool auto_reconnect;
    
    /* Task queue for this channel (receives commands from coordinator/main) */
    msg_queue_t task_queue;
    
    /* Worker thread */
    pthread_t worker_thread;
    volatile bool worker_running;
} tcp_channel_state_t;

static tcp_channel_state_t tcp_state = {0};

static int tcp_connect_internal(void) {
    struct sockaddr_in server_addr;
    
    if (tcp_state.connected) {
        return 0;
    }
    
    tcp_state.socket_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (tcp_state.socket_fd < 0) {
        LOG_ERROR("TCP: Failed to create socket");
        return -1;
    }
    
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(tcp_state.server_port);
    
    if (inet_pton(AF_INET, tcp_state.server_ip, &server_addr.sin_addr) <= 0) {
        LOG_ERROR("TCP: Invalid server address: %s", tcp_state.server_ip);
        close(tcp_state.socket_fd);
        tcp_state.socket_fd = -1;
        return -1;
    }
    
    LOG_INFO("TCP: Connecting to %s:%u...", tcp_state.server_ip, tcp_state.server_port);

#ifndef TEMPORARILY_DISABLE_TCP
    if (connect(tcp_state.socket_fd, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        LOG_ERROR("TCP: Failed to connect to server");
        close(tcp_state.socket_fd);
        tcp_state.socket_fd = -1;
        return -1;
    }
#endif
    
    tcp_state.connected = true;
    LOG_INFO("TCP: Connected successfully");
    return 0;
}

static int tcp_channel_open(void) {
    return tcp_connect_internal();
}

static int tcp_channel_close(void) {
    if (tcp_state.socket_fd >= 0) {
        close(tcp_state.socket_fd);
        tcp_state.socket_fd = -1;
    }
    tcp_state.connected = false;
    LOG_INFO("TCP: Channel closed");
    return 0;
}

static int tcp_channel_send(const uint8_t *data, uint32_t len, uint32_t timeout_ms) {
    (void)timeout_ms;
    
    if (!tcp_state.connected) {
        if (tcp_state.auto_reconnect) {
            if (tcp_connect_internal() < 0) {
                return -1;
            }
        } else {
            return -1;
        }
    }
    
    /* Send data as-is (length already provided by caller) */
    uint32_t total_sent = 0;
    while (total_sent < len) {
        ssize_t sent = send(tcp_state.socket_fd, data + total_sent, len - total_sent, 0);
        if (sent <= 0) {
            LOG_ERROR("TCP: Failed to send data");
            tcp_state.connected = false;
            return -1;
        }
        total_sent += sent;
    }
    
    return 0;
}

static int tcp_channel_recv(uint8_t *data, uint32_t max_len, uint32_t *out_len, uint32_t timeout_ms) {
    (void)timeout_ms;
    (void)data;
    (void)max_len;
    (void)out_len;
    
    /* TCP channel is transmit-only for now */
    return -1;
}

int tcp_channel_setup(void) {
    memset(&tcp_state, 0, sizeof(tcp_channel_state_t));
    tcp_state.socket_fd = -1;
    
    /* Copy server IP safely with explicit null termination */
    size_t ip_len = strlen(TCP_RECEIVER_IP);
    if (ip_len >= sizeof(tcp_state.server_ip)) {
        ip_len = sizeof(tcp_state.server_ip) - 1;
    }
    memcpy(tcp_state.server_ip, TCP_RECEIVER_IP, ip_len);
    tcp_state.server_ip[ip_len] = '\0';
    
    tcp_state.server_port = TCP_RECEIVER_PORT;
    tcp_state.auto_reconnect = TCP_AUTO_RECONNECT;
    
    LOG_INFO("TCP: Channel configured for %s:%u", tcp_state.server_ip, tcp_state.server_port);
    return 0;
}

/* Initialize TCP channel (setup + start workers) - synchronous */
int tcp_channel_init(void) {
    if (tcp_channel_setup() != 0) {
        LOG_ERROR("TCP: Failed to setup channel");
        return -1;
    }
    
    if (channel_tcp_start_workers() != 0) {
        LOG_ERROR("TCP: Failed to start workers");
        return -1;
    }
    
    LOG_INFO("TCP channel initialized and workers started");
    return 0;
}

/* ===== Message Queue Worker Thread Implementation ===== */

/* Handler for CMD_EXEC operations */
static void handle_exec(MSG_T *msg) {
    switch (msg->param) {
        case PARAM_EXEC_OPEN:
            LOG_DEBUG("TCP worker: OPEN command");
            msg->ack = (tcp_channel_open() == 0) ? 1 : -1;
            break;

        case PARAM_EXEC_CLOSE:
            LOG_DEBUG("TCP worker: CLOSE command");
            msg->ack = (tcp_channel_close() == 0) ? 1 : -1;
            break;

        case PARAM_EXEC_SEND:
            msg->ack = 1;
#ifndef TEMPORARILY_DISABLE_TCP
            LOG_DEBUG("TCP worker: SEND command %d", msg->p2);
            msg->ack = -1;
            {
                uint32_t len = msg->p2;
                const uint8_t *buffer_addr;
                
                if (len > 0) {
                    if (len <= 4) {
                        /* Small data (≤4 bytes) stored in payload field */
                        buffer_addr = (const uint8_t *)&msg->payload[0];
                        LOG_DEBUG("TCP worker: sending %u bytes from inline payload", len);
                    } else {
                        /* Large data uses shared buffer */
                        buffer_addr = shared_buf_get((uint8_t)msg->val1_u32);
                        if (!buffer_addr) {
                            LOG_ERROR("TCP worker: invalid send buffer id %u", msg->val1_u32);
                            break;
                        }
                        if (msg->val1_u32 == SHARED_BUF_HDR) {
                            LOG_DEBUG("TCP worker: Sending header with frame size %u", *((uint32_t *)buffer_addr));
                        }
                        LOG_DEBUG("TCP worker: sending %u bytes from shared buffer %u", len, msg->val1_u32);
                    }
                    int rc = tcp_channel_send(buffer_addr, len, 0);
                    msg->ack = (rc == 0) ? 1 : -1;
                    msg->p2 = (uint16_t)len;
                } else {
                    LOG_ERROR("TCP worker: invalid send len %u", len);
                }
            }
#endif
            break;

        case PARAM_EXEC_RECV:
            LOG_DEBUG("TCP worker: RECV command %d", msg->p2);
            tcp_channel_recv(NULL, 0, NULL, 0);
            msg->ack = -1;
            LOG_WARN("TCP worker: RECV not implemented");
            break;

        default:
            LOG_WARN("TCP worker: unknown EXEC param 0x%02X", msg->param);
            msg->ack = -1;
            break;
    }
}

/* TCP worker thread - processes requests from message queue */
static void* tcp_channel_worker_thread(void *arg) {
    (void)arg;
    tcp_channel_state_t *state = &tcp_state;
    
    LOG_INFO("TCP channel worker thread started");
    
    while (state->worker_running) {
        /* Wait for internal messages on task queue (500ms timeout) */
        MSG_T msg = {0};
        uint8_t msg_prio = 0;
        int ret = msg_queue_get(state->task_queue, &msg, &msg_prio, 500);
        
        if (ret < 0) {
            /* Timeout, check running flag and continue */
            continue;
        }

        /* Handle message based on command */
        switch (msg.cmd) {
            case CMD_INIT:
                LOG_DEBUG("TCP worker: INIT");
                msg.ack = 1;
                break;
                
            case CMD_START:
                LOG_DEBUG("TCP worker: START");
                msg.ack = 1;
                break;
                
            case CMD_STOP:
                LOG_DEBUG("TCP worker: STOP");
                msg.ack = 1;
                break;
                
            case CMD_EXEC:
                /* Delegate to handler function */
                handle_exec(&msg);
                break;
                
            default:
                LOG_WARN("TCP worker: unsupported cmd 0x%02X", msg.cmd);
                msg.ack = -1;
                break;
        }
        
        /* Route response back to sender if this was a command from another task */
        /* Only route if TCP is NOT the originator */
        if (msg.ack != 0 && msg.src_task != TASK_TCP_CHANNEL) {
            route_message(&msg);
        }
    }
    
    LOG_INFO("TCP channel worker thread stopped");
    return NULL;
}

/* Get task queue for sending commands to TCP channel */
msg_queue_t channel_tcp_get_task_queue(void) {
    tcp_channel_state_t *state = &tcp_state;
    return state->task_queue;
}

/* Start TCP channel worker thread */
int channel_tcp_start_workers(void) {
    tcp_channel_state_t *state = &tcp_state;
    
    if (state->worker_running) {
        LOG_WARN("TCP: Workers already running");
        return 0;
    }
    
    /* Get task queue for this channel (created by task_queues_init) */
    state->task_queue = g_tcp_channel_task_queue;
    if (!state->task_queue) {
        LOG_ERROR("TCP: Task queue not initialized");
        return -1;
    }
    
    /* Create worker thread */
    state->worker_running = true;
    if (pthread_create(&state->worker_thread, NULL, tcp_channel_worker_thread, NULL) != 0) {
        LOG_ERROR("TCP: Failed to create worker thread");
        state->worker_running = false;
        return -1;
    }
    
    LOG_INFO("TCP: Worker thread started");
    return 0;
}

/* Stop TCP channel worker thread */
int channel_tcp_stop_workers(void) {
    tcp_channel_state_t *state = &tcp_state;
    
    if (!state->worker_running) {
        return 0;
    }
    
    state->worker_running = false;
    
    if (state->worker_thread) {
        pthread_join(state->worker_thread, NULL);
        state->worker_thread = 0;
    }
    
    LOG_INFO("TCP: Worker threads stopped");
    return 0;
}

/* Check if workers are running */
int channel_tcp_workers_running(void) {
    return tcp_state.worker_running ? 1 : 0;
}
