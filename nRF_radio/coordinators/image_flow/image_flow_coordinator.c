/**
 * Image Flow Coordinator for nRF/Zephyr
 * Migrated from Raspberry Pi radio_v2 with buffer collision fix
 * Handles image data pipeline with double-buffered SPI RX and TCP TX
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include "shared_buffers.h"
#include "coordinators.h"
#include "../utils/message_router.h"
#include "message.h"
#include <stdbool.h>
#include <string.h>

LOG_MODULE_REGISTER(image_flow_coord, LOG_LEVEL_DBG);

/* Frame size limits */
#define MAX_JPEG_FRAME_SIZE (256 * 1024)
#define MIN_JPEG_FRAME_SIZE (1024)
#define CHUNK_SIZE          (4 * 1024)  /* Double buffer size for receiving */

/* Thread stack size */
#define IFC_THREAD_STACK_SIZE 2560
#define IFC_THREAD_PRIORITY 6

/* Message queue */
#define QUEUE_SIZE 32
#define MSG_SIZE sizeof(MSG_T)

K_MSGQ_DEFINE(image_flow_task_queue, MSG_SIZE, QUEUE_SIZE, 4);

/* External queues (defined elsewhere) */
extern struct k_msgq spi_channel_queue;
extern struct k_msgq tcp_channel_queue;
extern struct k_msgq control_flow_task_queue;

/* Pipeline state - simplified */
typedef struct {
    /* Frame info from control message */
    uint32_t frame_size;
    uint32_t bytes_remaining;
    uint32_t bytes_received;  /* Track actual bytes received for verification */

    /* Double-buffer indices */
    uint8_t rx_buf;      /* 0 or 1: which buffer to RX into */
    uint8_t tx_buf;      /* 0 or 1: which buffer is being TX'd */

    /* Pipeline flags */
    bool rx_pending;     /* RX request sent, waiting for completion */
    bool tx_pending;     /* TX request sent, waiting for completion */
    bool header_sent;    /* Header already transmitted */

    /* Ready buffer for TX */
    uint8_t ready_buf;   /* 0 or 1: buffer ready for TX */
    uint32_t ready_size; /* Size of data in ready buffer */
    bool has_ready;      /* Ready buffer available */

    /* Timing */
    uint64_t start_time_ms; /* Frame transfer start timestamp */
} pipeline_t;

typedef struct {
    bool streaming;
    bool frame_in_progress;  /* True when actively processing a frame */
    bool frame_pass_received; /* Flag set when FRAME_PASS received, cleared after pipeline starts */
    pipeline_t pipe;
    uint32_t frame_count;  /* Total frames received in this session */
} image_flow_state_t;

static image_flow_state_t image_flow_state = {0};

/* Thread control */
static struct k_thread ifc_thread_data;
static K_THREAD_STACK_DEFINE(ifc_thread_stack, IFC_THREAD_STACK_SIZE);
static bool ifc_running = false;

static void pipeline_reset(pipeline_t *p) {
    memset(p, 0, sizeof(*p));
    p->tx_buf = 0xFF;  /* No buffer in TX */
}

static void request_chunk(pipeline_t *p, uint32_t size) {
    MSG_T req;
    msg_init(&req);
    req.src_task = TASK_IMAGE_FLOW_COORD;
    req.dest_task = TASK_SPI_CHANNEL;
    req.cmd = CMD_EXEC;
    req.param = PARAM_EXEC_RECV;
    req.shared_buf.index = (p->rx_buf == 0) ? SHARED_BUF_IMG0 : SHARED_BUF_IMG1;
    req.shared_buf.size = size;
    req.p2 = (p->frame_size == p->bytes_remaining) ? 1 : 0;  /* First chunk if full frame remaining */
    req.priority = PRIO_NORMAL;
    
    k_msgq_put(&spi_channel_queue, &req, K_NO_WAIT);
    p->rx_pending = true;
}

static void send_chunk(pipeline_t *p, uint8_t buf_id, uint32_t size) {
    MSG_T req;
    msg_init(&req);
    req.src_task = TASK_IMAGE_FLOW_COORD;
    req.dest_task = TASK_TCP_CHANNEL;
    req.cmd = CMD_EXEC;
    req.param = PARAM_EXEC_SEND;
    req.val1_u32 = buf_id;
    req.p2 = size;
    
    k_msgq_put(&tcp_channel_queue, &req, K_NO_WAIT);
    p->tx_pending = true;
}

static void send_header(pipeline_t *p, uint32_t frame_size) {
    /* Send header from shared buffer */
    MSG_T req;
    msg_init(&req);
    req.src_task = TASK_IMAGE_FLOW_COORD;
    req.dest_task = TASK_TCP_CHANNEL;
    req.cmd = CMD_EXEC;
    req.param = PARAM_EXEC_SEND;
    req.val1_u32 = frame_size;
    req.p2 = 4;  /* 4 bytes for uint32_t */
    
    k_msgq_put(&tcp_channel_queue, &req, K_NO_WAIT);
    p->tx_pending = true;
}

/* Pipeline driver - request chunk N while transmitting chunk N-1 */
static void drive_pipeline(pipeline_t *p) {
    /* Transmit ready buffer if TX is idle and we have data ready */
    if (!p->tx_pending && p->has_ready) {
        uint8_t buf_id = (p->ready_buf == 0) ? SHARED_BUF_IMG0 : SHARED_BUF_IMG1;
        LOG_DBG("IFC: TX start - size=%u, buf=%d, remaining=%u", 
                 p->ready_size, p->ready_buf, p->bytes_remaining);
        send_chunk(p, buf_id, p->ready_size);
        p->tx_buf = p->ready_buf;
        p->has_ready = false;
    }

    /* Request next chunk if RX is idle and data remains */
    LOG_DBG("IFC: bytes remaining %u, rx_pending=%d", p->bytes_remaining, p->rx_pending);
    if (!p->rx_pending && p->bytes_remaining > 0) {
        /* BUFFER COLLISION FIX: don't request into buffer that's still in TX */
        if (p->tx_pending && p->rx_buf == p->tx_buf) {
            LOG_DBG("IFC: Deferring RX request - RX buf=%d conflicts with TX buf=%d", 
                     p->rx_buf, p->tx_buf);
            /* Will retry after TX completes */
        } else {
            uint32_t chunk = (p->bytes_remaining > CHUNK_SIZE) ? CHUNK_SIZE : p->bytes_remaining;
            LOG_DBG("IFC: requesting %u bytes into buf %d", chunk, p->rx_buf);
            request_chunk(p, chunk);
            p->bytes_remaining -= chunk;
        }
    }
}

/* Handler for CMD_EXEC operations */
static void handle_exec(MSG_T *msg, image_flow_state_t *state) {
    pipeline_t *p = &state->pipe;

    switch (msg->param) {
        case PARAM_EXEC_IMAGE_READY:
            /* Handle IMAGE_READY from CFC - store frame size, check if FRAME_PASS already received */
            if (!state->streaming) {
                LOG_WRN("IFC: IMAGE_READY ignored - not streaming");
                break;
            }
            
            if (state->frame_in_progress) {
                LOG_WRN("IFC: IMAGE_READY rejected - frame already in progress");
                break;
            }
            
            if (msg->type == TYPE_CONTENT_DELIVERY) {
                uint32_t size = msg->val1_u32 & 0x00FFFFFF;
                
                if (size < MIN_JPEG_FRAME_SIZE || size > MAX_JPEG_FRAME_SIZE) {
                    LOG_ERR("IFC: IMAGE_READY: invalid frame size %u", size);
                    break;
                }
                
                LOG_INF("IFC: IMAGE_READY: frame size=%u", size);
                
                /* Store frame size and reset pipeline */
                pipeline_reset(&state->pipe);
                state->pipe.frame_size = size;
                state->pipe.bytes_remaining = size;
                state->frame_count++;
                state->frame_in_progress = true;
                
                /* Record start time */
                state->pipe.start_time_ms = k_uptime_get();
                
                /* Check if FRAME_PASS already received */
                if (state->frame_pass_received) {
                    LOG_INF("IFC: IMAGE_READY: FRAME_PASS already received, starting pipeline immediately");
                    state->frame_pass_received = false;
                    
                    /* Send TCP header */
                    send_header(&state->pipe, state->pipe.frame_size);
                    state->pipe.header_sent = true;
                    
                    /* Start pipeline */
                    drive_pipeline(&state->pipe);
                } else {
                    LOG_DBG("IFC: IMAGE_READY: waiting for FRAME_PASS from image data ready interrupt");
                }
            }
            break;

        case PARAM_EXEC_FRAME_PASS:
            /* Handle FRAME_PASS from image data ready ISR - check if IMAGE_READY already received */
            if (!state->streaming) {
                LOG_WRN("IFC: FRAME_PASS ignored - not streaming");
                break;
            }
            
            if (msg->ack != 0) {
                /* This is a response/acknowledgment from CFC - ignore */
                LOG_DBG("IFC: FRAME_PASS ack received, ignoring");
                break;
            }
            
            /* Check if IMAGE_READY already prepared frame */
            if (state->frame_in_progress && state->pipe.frame_size > 0) {
                LOG_INF("IFC: FRAME_PASS: IMAGE_READY already received, starting pipeline (size=%u)", state->pipe.frame_size);
                
                /* Send TCP header */
                send_header(&state->pipe, state->pipe.frame_size);
                state->pipe.header_sent = true;
                
                /* Start pipeline */
                drive_pipeline(&state->pipe);
            } else {
                /* IMAGE_READY not received yet - set flag to trigger when it arrives */
                LOG_DBG("IFC: FRAME_PASS: received before IMAGE_READY, setting flag");
                state->frame_pass_received = true;
            }
            break;

        case PARAM_EXEC_RECV:
            /* Handle SPI RX completion */
            if (!state->streaming || msg->ack == 0) {
                break;
            }

            if (msg->ack < 0) {
                LOG_ERR("IFC: SPI RX failed");
                state->streaming = false;
                state->frame_in_progress = false;
                pipeline_reset(p);
                break;
            }

            p->rx_pending = false;
            uint32_t chunk_size = msg->p2;
            LOG_DBG("IFC: received chunk %u bytes on buf%d", chunk_size, p->rx_buf);

            /* Store received chunk as ready for TX */
            p->ready_buf = p->rx_buf;
            p->ready_size = chunk_size;
            p->has_ready = true;
            p->bytes_received += chunk_size;  /* Track total received */
            
            /* BUFFER COLLISION FIX: Switch RX buffer ONLY if safe */
            /* We can only flip if the other buffer is not in use by TX */
            uint8_t next_rx_buf = (p->rx_buf == 0) ? 1 : 0;
            if (p->tx_pending && next_rx_buf == p->tx_buf) {
                LOG_WRN("IFC: *** BUFFER COLLISION PREVENTED! *** Cannot flip RX=%d to %d (TX buf=%d still pending)", 
                         p->rx_buf, next_rx_buf, p->tx_buf);
                /* Don't flip buffer - will reuse same buffer after TX completes */
            } else {
                p->rx_buf = next_rx_buf;
                LOG_DBG("IFC: RX buffer flipped to %d", p->rx_buf);
            }

            /* Continue pipeline */
            drive_pipeline(p);
            break;

        case PARAM_EXEC_SEND:
            /* Handle TCP TX completion */
            if (!state->streaming || msg->ack == 0) {
                break;
            }

            if (msg->ack < 0) {
                LOG_ERR("IFC: TCP TX failed");
                state->streaming = false;
                state->frame_in_progress = false;
                pipeline_reset(p);
                break;
            }

            p->tx_pending = false;

            /* Check if frame transfer is complete */
            if (p->bytes_remaining == 0 && !p->rx_pending) {
                uint64_t end_time_ms = k_uptime_get();
                uint64_t elapsed_ms = end_time_ms - p->start_time_ms;
                
                /* Verify received size matches expected */
                if (p->bytes_received != p->frame_size) {
                    LOG_ERR("IFC: Frame size mismatch! Expected=%u, Received=%u", 
                             p->frame_size, p->bytes_received);
                }
                
                LOG_INF("IFC: frame %u complete (%u bytes) in %llums", 
                        state->frame_count, p->bytes_received, elapsed_ms);

                /* Clear frame in progress flag */
                state->frame_in_progress = false;

                /* Acknowledge FRAME_PASS back to CFC to indicate completion */
                MSG_T ack_msg;
                msg_init(&ack_msg);
                ack_msg.src_task = TASK_IMAGE_FLOW_COORD;
                ack_msg.dest_task = TASK_CONTROL_FLOW_COORD;
                ack_msg.cmd = CMD_EXEC;
                ack_msg.param = PARAM_EXEC_FRAME_PASS;
                ack_msg.ack = 1;  /* Positive acknowledgment */
                k_msgq_put(&control_flow_task_queue, &ack_msg, K_NO_WAIT);

                pipeline_reset(p);
            } else {
                /* Continue pipeline - transmit any ready RX data */
                drive_pipeline(p);
            }
            break;

        default:
            LOG_WRN("IFC: unknown EXEC param 0x%02X", msg->param);
            break;
    }
}

/* Image flow coordinator thread - message pump with pipeline */
static void image_flow_coordinator_thread(void *arg1, void *arg2, void *arg3) {
    ARG_UNUSED(arg1);
    ARG_UNUSED(arg2);
    ARG_UNUSED(arg3);
    
    image_flow_state_t *state = &image_flow_state;
    MSG_T msg;

    LOG_INF("IFC: Image flow coordinator thread started");

    while (ifc_running) {
        int ret = k_msgq_get(&image_flow_task_queue, &msg, K_MSEC(500));

        if (ret != 0) {
            /* Timeout - continue */
            continue;
        }

        /* Process message based on command */
        switch (msg.cmd) {
            case CMD_INIT:
                /* Handle INIT - just acknowledge */
                LOG_DBG("IFC: INIT");
                msg.ack = 1;
                break;

            case CMD_START:
                /* Handle START - begin streaming */
                LOG_INF("IFC: START streaming");
                state->streaming = true;
                pipeline_reset(&state->pipe);
                msg.ack = 1;
                break;

            case CMD_STOP:
                /* Handle STOP - stop streaming */
                LOG_INF("IFC: STOP streaming");
                state->streaming = false;
                state->frame_in_progress = false;
                pipeline_reset(&state->pipe);
                msg.ack = 1;
                break;

            case CMD_EXEC:
                /* Delegate to handler function */
                handle_exec(&msg, state);
                break;

            default:
                /* Ignore unknown messages when not streaming */
                if (state->streaming) {
                    LOG_WRN("IFC: unhandled cmd 0x%02X", msg.cmd);
                }
                break;
        }

        /* Route response if acknowledged */
        /* Only route if IFC is NOT the originator (responses to IFC's requests stay here) */
        if (msg.ack > 0 && msg.src_task != TASK_IMAGE_FLOW_COORD) {
            route_message(&msg);
        }
    }

    LOG_INF("IFC: Image flow coordinator thread stopped");
}

/**
 * Initialize image flow coordinator
 */
int image_flow_coordinator_init(void) {
    memset(&image_flow_state, 0, sizeof(image_flow_state));
    ifc_running = true;

    /* Create thread */
    k_thread_create(&ifc_thread_data, ifc_thread_stack,
                    K_THREAD_STACK_SIZEOF(ifc_thread_stack),
                    image_flow_coordinator_thread,
                    NULL, NULL, NULL,
                    IFC_THREAD_PRIORITY, 0, K_NO_WAIT);
    
    k_thread_name_set(&ifc_thread_data, "image_flow");

    LOG_INF("IFC: Image flow coordinator initialized");
    return 0;
}

/**
 * Get IFC task queue (for other modules to send messages)
 */
struct k_msgq* image_flow_coordinator_get_queue(void) {
    return &image_flow_task_queue;
}
