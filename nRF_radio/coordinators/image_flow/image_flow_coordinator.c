/**
 * Image Flow Coordinator for nRF/Zephyr
 * Migrated from Raspberry Pi radio_v2 with buffer collision fix
 * Handles image data pipeline with double-buffered SPI RX and TCP TX
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include "shared_buffers.h"
#include "../coordinators/coordinators.h"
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

/* Frame state - tracks current frame transfer */
typedef struct {
    /* Frame info */
    uint32_t frame_size;       /* Image data size (without header) */
    uint32_t total_size;       /* Total transfer size (header + image data) */

    /* Separate RX and TX tracking */
    uint32_t bytes_received;   /* Total bytes received from SPI */
    uint32_t bytes_sent;       /* Total bytes sent via TCP */
    uint8_t next_rx_buf;       /* Next buffer for SPI RX: 0 or 1 */
    uint8_t next_tx_buf;       /* Next buffer for TCP TX: 0 or 1 */

    /* Frame lifecycle state */
    bool frame_in_progress;    /* True when frame is actively being transferred */

    /* Timing */
    uint64_t start_time_ms;
} frame_state_t;

typedef struct {
    bool streaming;            /* True when IFC is actively passing frames */
    bool frame_pass_received;  /* Flag set when FRAME_PASS received, cleared after frame starts */
    frame_state_t frame;       /* Current frame state */
    uint32_t frame_count;      /* Total frames received in this session */
} image_flow_state_t;

static image_flow_state_t image_flow_state = {0};

/* Thread control */
static struct k_thread ifc_thread_data;
static K_THREAD_STACK_DEFINE(ifc_thread_stack, IFC_THREAD_STACK_SIZE);
static bool ifc_running = false;

static void frame_state_reset(frame_state_t *f) {
    memset(f, 0, sizeof(*f));
}

static void request_next_chunk(frame_state_t *f) {
    if (f->bytes_received >= f->total_size) {
        return;  /* All data received */
    }

    /* Calculate chunk size based on what's already received */
    uint32_t bytes_remaining = f->total_size - f->bytes_received;
    uint32_t chunk;

    if (f->bytes_received == 0) {
        chunk = 4;  /* Header - first chunk */
        LOG_DBG("IFC: requesting HEADER (%u bytes) into RX buf %d", chunk, f->next_rx_buf);
    } else {
        chunk = (bytes_remaining > CHUNK_SIZE) ? CHUNK_SIZE : bytes_remaining;
        LOG_DBG("IFC: requesting chunk %u bytes into RX buf %d (received=%u, total=%u)",
                chunk, f->next_rx_buf, f->bytes_received, f->total_size);
    }

    /* Send request to SPI with buffer and size */
    MSG_T req;
    msg_init(&req);
    req.src_task = TASK_IMAGE_FLOW_COORD;
    req.dest_task = TASK_SPI_CHANNEL;
    req.cmd = CMD_EXEC;
    req.param = PARAM_EXEC_RECV_BUFFER;
    req.shared_buf.index = (f->next_rx_buf == 0) ? SHARED_BUF_IMG0 : SHARED_BUF_IMG1;
    req.shared_buf.size = chunk;
    req.priority = PRIO_NORMAL;
    k_msgq_put(&spi_channel_queue, &req, K_NO_WAIT);
}

/* Handler for CMD_EXEC operations */
static void handle_exec(MSG_T *msg, image_flow_state_t *state) {
    frame_state_t *f = &state->frame;

    switch (msg->param) {
        case PARAM_EXEC_IMAGE_READY:
            /* Handle IMAGE_READY - store frame size and start pipeline */
            LOG_DBG("IFC: IMAGE_READY received, streaming=%d, frame_in_progress=%d", 
                    state->streaming, state->frame.frame_in_progress);
            
            if (!state->streaming) {
                LOG_WRN("IFC: IMAGE_READY ignored - not streaming");
                break;
            }

            if (state->frame.frame_in_progress) {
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

                /* Store frame size and reset frame state */
                frame_state_reset(&state->frame);
                state->frame.frame_size = size;
                state->frame.total_size = size + 4;  /* Add 4-byte header */
                state->frame_count++;

                /* Record start time */
                state->frame.start_time_ms = k_uptime_get();

                /* Wait for FRAME_PASS */
                if (state->frame_pass_received) {
                    LOG_INF("IFC: IMAGE_READY: FRAME_PASS already received, starting transfer");
                    state->frame_pass_received = false;
                    state->frame.frame_in_progress = true;  /* Mark frame active */

                    /* Request first chunk */
                    request_next_chunk(&state->frame);
                } else {
                    LOG_DBG("IFC: IMAGE_READY: waiting for FRAME_PASS");
                }

            }
            break;

        case PARAM_EXEC_FRAME_PASS:
            /* Handle FRAME_PASS from image data ready ISR */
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
            if (state->frame.frame_size > 0 && !state->frame.frame_in_progress) {
                LOG_INF("IFC: FRAME_PASS: IMAGE_READY already received, starting transfer (size=%u)", state->frame.frame_size);

                state->frame.frame_in_progress = true;  /* Mark frame active */

                /* Request first chunk */
                request_next_chunk(&state->frame);
            } else {
                /* IMAGE_READY not received yet - set flag to trigger when it arrives */
                LOG_DBG("IFC: FRAME_PASS: received before IMAGE_READY, setting flag");
                state->frame_pass_received = true;
            }
            break;

        case PARAM_EXEC_RECV_BUFFER:
            /* Handle SPI RX completion - buffer already pushed to synchronizer */
            if (!state->streaming || msg->ack == 0) {
                break;
            }

            if (msg->ack < 0) {
                LOG_ERR("IFC: SPI RX failed");
                state->streaming = false;
                state->frame.frame_in_progress = false;
                frame_state_reset(f);
                break;
            }

            uint32_t rx_size = msg->shared_buf.size;
            uint8_t buf_idx = msg->shared_buf.index;

            /* Update bytes received */
            f->bytes_received += rx_size;
            LOG_DBG("IFC: SPI completed RX of %u bytes into buf %u (total received=%u/%u)",
                    rx_size, buf_idx, f->bytes_received, f->total_size);

            /* Toggle RX buffer after successful receive */
            f->next_rx_buf = 1 - f->next_rx_buf;
            LOG_DBG("IFC: next RX buffer toggled to %u", f->next_rx_buf);

            /* Request TCP to transmit from synchronizer */
            MSG_T req;
            msg_init(&req);
            req.src_task = TASK_IMAGE_FLOW_COORD;
            req.dest_task = TASK_TCP_CHANNEL;
            req.cmd = CMD_EXEC;
            req.param = PARAM_EXEC_SEND_QUEUE;
            req.priority = PRIO_NORMAL;
            k_msgq_put(&tcp_channel_queue, &req, K_NO_WAIT);

            /* DON'T request next chunk here - wait for TX to complete first to avoid race */
            break;

        case PARAM_EXEC_SEND_QUEUE:
            /* Handle TCP TX completion - just track bytes sent */
            if (!state->streaming) {
                break;
            }

            /* ack=0 means no buffer was available in synchronizer, not an error */
            if (msg->ack == 0) {
                LOG_DBG("IFC: SEND_QUEUE - no buffer ready");
                break;
            }

            if (msg->ack < 0) {
                LOG_ERR("IFC: TCP TX failed");
                state->streaming = false;
                state->frame.frame_in_progress = false;
                frame_state_reset(f);
                break;
            }

            /* Update bytes sent using shared_buf fields */
            {
                uint32_t tx_size = msg->shared_buf.size;
                uint8_t tx_buf_idx = msg->shared_buf.index;
                f->bytes_sent += tx_size;
                LOG_DBG("IFC: TCP completed TX of %u bytes from buf %u (total sent=%u/%u)",
                        tx_size, tx_buf_idx, f->bytes_sent, f->total_size);

                /* Toggle TX buffer after TX completes */
                f->next_tx_buf = 1 - f->next_tx_buf;
                LOG_DBG("IFC: next TX buffer toggled to %u", f->next_tx_buf);
            }

            /* Check if frame transfer is complete */
            if (f->bytes_sent >= f->total_size) {
                uint64_t end_time_ms = k_uptime_get();
                uint64_t elapsed_ms = end_time_ms - f->start_time_ms;

                LOG_INF("IFC: frame %u complete (%u bytes) in %llums",
                        state->frame_count, f->bytes_sent, elapsed_ms);

                /* Mark frame as complete */
                state->frame.frame_in_progress = false;
                LOG_INF("IFC: frame_in_progress cleared, ready for next frame");

                /* Acknowledge FRAME_PASS back to CFC to indicate completion */
                MSG_T ack_msg;
                msg_init(&ack_msg);
                ack_msg.src_task = TASK_IMAGE_FLOW_COORD;
                ack_msg.dest_task = TASK_CONTROL_FLOW_COORD;
                ack_msg.cmd = CMD_EXEC;
                ack_msg.param = PARAM_EXEC_FRAME_PASS;
                ack_msg.ack = 1;
                k_msgq_put(&control_flow_task_queue, &ack_msg, K_NO_WAIT);

                frame_state_reset(f);
            } else {
                /* Frame not complete - request next chunk now that buffer is free */
                request_next_chunk(f);
            }
            /* Note: No need to request more chunks - SPI side handles that */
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
    bool initialized = false;

    LOG_INF("IFC: Thread created - waiting for INIT");

    while (ifc_running) {
        int ret = k_msgq_get(&image_flow_task_queue, &msg, K_MSEC(500));

        if (ret != 0) {
            /* Timeout - continue */
            continue;
        }

        /* Process message based on command */
        switch (msg.cmd) {
            case CMD_INIT:
                if (!initialized) {
                    LOG_INF("IFC: INIT - Initializing image flow coordinator");
                    memset(&image_flow_state, 0, sizeof(image_flow_state));
                    initialized = true;
                    LOG_INF("IFC: INIT complete");
                    msg.ack = 1;
                } else {
                    LOG_DBG("IFC: INIT - Already initialized");
                    msg.ack = 1;
                }
                break;

            case CMD_START:
                if (initialized) {
                    LOG_INF("IFC: START - Activating streaming");
                    state->streaming = true;
                    frame_state_reset(&state->frame);
                    msg.ack = 1;
                } else {
                    LOG_ERR("IFC: START failed - not initialized");
                    msg.ack = -1;
                }
                break;

            case CMD_STOP:
                /* Handle STOP - stop streaming */
                LOG_INF("IFC: STOP streaming");
                state->streaming = false;
                state->frame.frame_in_progress = false;
                frame_state_reset(&state->frame);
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
    ifc_running = true;

    /* Create thread - it will wait for CMD_INIT */
    k_thread_create(&ifc_thread_data, ifc_thread_stack,
                    K_THREAD_STACK_SIZEOF(ifc_thread_stack),
                    image_flow_coordinator_thread,
                    NULL, NULL, NULL,
                    IFC_THREAD_PRIORITY, 0, K_NO_WAIT);

    k_thread_name_set(&ifc_thread_data, "image_flow");

    return 0;
}

/**
 * Get IFC task queue (for other modules to send messages)
 */
struct k_msgq* image_flow_coordinator_get_queue(void) {
    return &image_flow_task_queue;
}
