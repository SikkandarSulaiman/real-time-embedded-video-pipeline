#include "control_flow_coordinator.h"
#include "../../utils/log.h"
#include "../../utils/msg_queue.h"
#include "../../utils/threading.h"
#include "../../utils/task_queues.h"
#include "../../utils/shared_buffers.h"
#include "../../common/message/message.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdbool.h>

/* Control flow state */
typedef struct {
    pthread_t thread;
    bool running;
    bool waiting_spi;
    bool image_in_progress;

    /* Task queue */
    msg_queue_t task_queue;

    /* Control frame buffer (16 bytes) */
    MSG_T ctrl_rx;

    /* Statistics */
    uint32_t commands_received;
    uint32_t commands_sent;
    uint32_t errors;
} control_flow_state_t;

static control_flow_state_t control_flow_state = {0};

static bool ctrl_msg_valid(const MSG_T *msg) {
    return msg &&
           msg->start_byte == MSG_START_BYTE &&
           msg->end_byte == MSG_END_BYTE;
}

static int control_flow_prepare(control_flow_state_t *state) {
    memset(state, 0, sizeof(*state));

    state->task_queue = g_control_flow_task_queue;
    if (!state->task_queue) {
        LOG_ERROR("Control flow: task queue not initialized");
        return -1;
    }

    return 0;
}

static void request_16b_control(control_flow_state_t *state) {
    MSG_T req = {0};
    msg_init(&req);
    req.msg_id = MSG_RADIO_CFC_SPI_RECV;
    req.priority = PRIO_NORMAL;
    req.val1_u32 = SHARED_BUF_CTRL;
    req.p2 = SHARED_CTRL_SIZE;
    msg_queue_put(g_spi_channel_task_queue, &req, req.priority, 100);
    state->waiting_spi = true;
}

/* Control flow coordinator thread */
void* control_flow_coordinator_thread(void *arg) {
    (void)arg;
    control_flow_state_t *state = &control_flow_state;
    
    LOG_INFO("Control flow coordinator thread started");
    
    while (state->running) {
        MSG_T msg = {0};
        uint8_t prio = 0;
        int ret = msg_queue_get(state->task_queue, &msg, &prio, 100);

        if (ret < 0) {
            continue;
        }

        /* Control messages from main */
        if (msg.msg_id == MSG_RADIO_MAIN_CFC_INIT ||
            msg.msg_id == MSG_RADIO_MAIN_CFC_START ||
            msg.msg_id == MSG_RADIO_MAIN_CFC_STOP) {
            msg.ack = 1;
            msg_queue_t reply_q = get_task_queue_by_id(msg.src_task);
            if (reply_q) {
                msg_queue_put(reply_q, &msg, msg.priority, 100);
            }
            if (msg.msg_id == MSG_RADIO_MAIN_CFC_START && !state->waiting_spi) {
                request_16b_control(state);
            }
            if (msg.msg_id == MSG_RADIO_MAIN_CFC_STOP) {
                state->waiting_spi = false;
                state->image_in_progress = false;
            }
            continue;
        }

        /* Route based on source */
        if (msg.msg_id == MSG_RADIO_CFC_SPI_RECV) {
            if (msg.ack > 0 && state->waiting_spi) {
                state->waiting_spi = false;
                uint8_t *ctrl = shared_buf_get(SHARED_BUF_CTRL);
                if (ctrl) {
                    memcpy(&state->ctrl_rx, ctrl, sizeof(MSG_T));
                }
                LOG_INFO("Control flow: 16B message received");
                print_msg_decoded(&state->ctrl_rx);
                print_msg(&state->ctrl_rx);
                if (!ctrl_msg_valid(&state->ctrl_rx)) {
                    LOG_WARN("Control flow: invalid 16B message, re-arming");
                    request_16b_control(state);
                    continue;
                }
                /* Forward control to image flow if it's a content delivery */
                if (state->ctrl_rx.type == TYPE_CONTENT_DELIVERY ||
                    state->ctrl_rx.msg_id == MSG_WCEPCB_RADIO_EXEC_TRIGGER_JPEG_RX) {
                    state->image_in_progress = true;
                    msg_queue_put(g_image_flow_task_queue, &state->ctrl_rx, PRIO_NORMAL, 100);
                    state->commands_received++;
                } else {
                    /* Not an image control, resume control RX */
                    request_16b_control(state);
                }
            } else {
                LOG_WARN("Control flow: SPI_RECV ack=%d unexpected", msg.ack);
                print_msg_decoded(&msg);
                print_msg(&msg);
                state->waiting_spi = false;
                request_16b_control(state);
            }
        } else if (msg.msg_id == MSG_RADIO_IFC_CFC_IMG_DONE) {
            /* Image finished; re-open 16B control listening */
            state->image_in_progress = false;
            if (!state->waiting_spi) {
                request_16b_control(state);
            }
        } else {
            LOG_WARN("Control flow: unhandled msg cmd=0x%02X from task=0x%02X", msg.cmd, msg.src_task);
        }
    }
    
    LOG_INFO("Control flow coordinator thread stopped");
    return NULL;
}

/* API Implementation */
static int control_flow_init(void) {
    if (control_flow_prepare(&control_flow_state) != 0) {
        return -1;
    }
    LOG_INFO("Control flow coordinator initialized");
    return 0;
}

static int control_flow_start(void) {
    control_flow_state_t *state = &control_flow_state;

    if (control_flow_prepare(state) != 0) {
        return -1;
    }
    state->running = true;
    state->waiting_spi = false;
    state->image_in_progress = false;
    
    if (thread_create(&state->thread, control_flow_coordinator_thread, NULL, "control_flow") != 0) {
        LOG_ERROR("Failed to create control flow thread");
        state->running = false;
        return -1;
    }
    
    LOG_INFO("Control flow coordinator started");
    return 0;
}

static int control_flow_stop(void) {
    control_flow_state_t *state = &control_flow_state;
    
    state->running = false;
    
    if (state->thread) {
        thread_join(state->thread);
        state->thread = 0;
    }
    
    LOG_INFO("Control flow coordinator stopped");
    return 0;
}

/* Public API */
const struct control_flow_coordinator_ops control_flow_coordinator = {
    .init = control_flow_init,
    .start = control_flow_start,
    .stop = control_flow_stop,
    .set_spi_channel = NULL,
    .set_network_channel = NULL,
    .send_command = NULL,
    .process_rx_data = NULL,
};
