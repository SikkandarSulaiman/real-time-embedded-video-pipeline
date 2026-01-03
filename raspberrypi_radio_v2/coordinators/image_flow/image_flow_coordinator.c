#include "image_flow_coordinator.h"
#include "../../utils/log.h"
#include "../../utils/threading.h"
#include "../../utils/task_queues.h"
#include "../../utils/msg_queue.h"
#include "../../utils/shared_buffers.h"
#include "../../common/message/message.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/* Frame size limits */
#define MAX_JPEG_FRAME_SIZE (256 * 1024)
#define MIN_JPEG_FRAME_SIZE (1024)

#define SPI_FRAME_HEADER_SIZE 3U
#define IMG_CHUNK_SIZE        (4 * 1024U)
#define IMG_BUFFER_COUNT      2
#define IMG_VALIDATE_JPEG     1
#define IMG_MEASURE_FRAME_TIME 1

typedef struct {
    pthread_t coord_thread;

    volatile bool coord_running;
    volatile bool streaming;

    /* Single message queue for control and channel responses */
    msg_queue_t task_queue;
} image_flow_state_t;

static image_flow_state_t image_flow_state = {0};

static int image_flow_prepare(image_flow_state_t *state) {
    memset(state, 0, sizeof(*state));

    state->task_queue = g_image_flow_task_queue;
    if (!state->task_queue) {
        LOG_ERROR("Image flow task queues not initialized");
        return -1;
    }

    return 0;
}

static void send_request(MSG_PTR msg, msg_queue_t dst_queue) {
    msg->ack = 0;
    msg_queue_put(dst_queue, msg, 0, 100);
}

static void send_response(MSG_PTR msg, int8_t ack_val) {
    msg->ack = ack_val;
    msg_queue_t reply_q = get_task_queue_by_id(msg->src_task);
    if (reply_q) {
        msg_queue_put(reply_q, msg, 0, 100);
    }
}

typedef struct {
    uint32_t frame_remaining;
    uint32_t total_size;
    uint32_t bytes_received;
    uint32_t ready_len;
    uint8_t  next_rx_buf;
    int8_t   ready_buf_idx;
    int8_t   rx_inflight_buf;
    int8_t   tx_buf_idx;
    bool     waiting_size;
    bool     rx_in_flight;
    bool     tx_in_flight;
    bool     frame_done_notified;
#if IMG_MEASURE_FRAME_TIME
    bool     frame_time_active;
    bool     frame_time_reported;
    struct timespec frame_start;
#endif
#if IMG_VALIDATE_JPEG
    bool     jpeg_checked;
    bool     first_captured;
    uint8_t  first_bytes[10];
    uint8_t  first_len;
    uint8_t  last_bytes[20];
    uint8_t  last_len;
#endif
} flow_runtime_t;

static void flow_reset(flow_runtime_t *rt) {
    rt->frame_remaining = 0;
    rt->total_size = 0;
    rt->bytes_received = 0;
    rt->ready_len = 0;
    rt->next_rx_buf = 0;
    rt->ready_buf_idx = -1;
    rt->rx_inflight_buf = -1;
    rt->tx_buf_idx = -1;
    rt->waiting_size = false; /* waiting for 16B control */
    rt->rx_in_flight = false;
    rt->tx_in_flight = false;
    rt->frame_done_notified = false;
#if IMG_MEASURE_FRAME_TIME
    rt->frame_time_active = false;
    rt->frame_time_reported = false;
#endif
#if IMG_VALIDATE_JPEG
    rt->jpeg_checked = false;
    rt->first_captured = false;
    rt->first_len = 0;
    rt->last_len = 0;
#endif
}

#if IMG_MEASURE_FRAME_TIME
static uint64_t elapsed_us(const struct timespec *start, const struct timespec *end) {
    uint64_t start_us = ((uint64_t)start->tv_sec * 1000000ULL) + (uint64_t)(start->tv_nsec / 1000ULL);
    uint64_t end_us = ((uint64_t)end->tv_sec * 1000000ULL) + (uint64_t)(end->tv_nsec / 1000ULL);
    return end_us - start_us;
}
#endif

#if IMG_VALIDATE_JPEG
static void log_bytes(const char *label, const uint8_t *buf, uint32_t len) {
    if (!buf || len == 0) {
        LOG_INFO("%s: <empty>", label);
        return;
    }

    printf("%s:", label);
    for (uint32_t i = 0; i < len; i++) {
        printf(" %02X", buf[i]);
    }
    printf("\n");
}

static void update_last_bytes(flow_runtime_t *rt, const uint8_t *buf, uint32_t len) {
    if (len >= 20U) {
        memcpy(rt->last_bytes, buf + len - 20U, 20U);
        rt->last_len = 20U;
        return;
    }

    if (rt->last_len < 20U) {
        uint32_t space = 20U - rt->last_len;
        if (len >= space) {
            memcpy(rt->last_bytes + rt->last_len, buf, space);
            rt->last_len = 20U;
            if (len > space) {
                memcpy(rt->last_bytes, buf + len - 20U, 20U);
            }
        } else {
            memcpy(rt->last_bytes + rt->last_len, buf, len);
            rt->last_len += (uint8_t)len;
        }
        return;
    }

    memmove(rt->last_bytes, rt->last_bytes + len, 20U - len);
    memcpy(rt->last_bytes + (20U - len), buf, len);
}

static void track_jpeg_markers(flow_runtime_t *rt, const uint8_t *buf, uint32_t len) {
    if (!rt->first_captured) {
        uint32_t take = (len >= 10U) ? 10U : len;
        memcpy(rt->first_bytes, buf, take);
        rt->first_len = (uint8_t)take;
        rt->first_captured = true;
    }
    update_last_bytes(rt, buf, len);
}

static void validate_jpeg_markers(flow_runtime_t *rt) {
    bool start_ok = (rt->first_len >= 2U &&
                     rt->first_bytes[0] == 0xFFU &&
                     rt->first_bytes[1] == 0xD8U);
    bool end_ok = (rt->last_len >= 2U &&
                   rt->last_bytes[rt->last_len - 2U] == 0xFFU &&
                   rt->last_bytes[rt->last_len - 1U] == 0xD9U);

    log_bytes("JPEG first 10 bytes", rt->first_bytes, rt->first_len);
    log_bytes("JPEG last 20 bytes", rt->last_bytes, rt->last_len);

    if (!start_ok || !end_ok) {
        LOG_WARN("JPEG markers invalid: start=%d end=%d", start_ok, end_ok);
    } else {
        LOG_INFO("JPEG markers valid");
    }
}
#endif

static void request_chunk(image_flow_state_t *state,
                          flow_runtime_t *rt,
                          uint8_t buf_idx,
                          uint32_t chunk_len) {
    (void)state;
    MSG_T rx = {0};
    uint8_t buf_id = (buf_idx == 0U) ? SHARED_BUF_IMG0 : SHARED_BUF_IMG1;
    msg_init(&rx);
    rx.msg_id = MSG_RADIO_IFC_SPI_RECV;
    rx.priority = PRIO_NORMAL;
    rx.val1_u32 = buf_id;
    rx.p2 = (uint16_t)chunk_len;
#if IMG_MEASURE_FRAME_TIME
    if (!rt->frame_time_active &&
        !rt->frame_time_reported &&
        rt->total_size > 0 &&
        rt->bytes_received == 0) {
        clock_gettime(CLOCK_MONOTONIC, &rt->frame_start);
        rt->frame_time_active = true;
    }
#endif
    send_request(&rx, g_spi_channel_task_queue);
    rt->rx_in_flight = true;
    rt->rx_inflight_buf = (int8_t)buf_idx;
    if (rt->frame_remaining >= chunk_len) {
        rt->frame_remaining -= chunk_len;
    } else {
        rt->frame_remaining = 0;
    }
}

static void send_header_over_tcp(image_flow_state_t *state, flow_runtime_t *rt) {
    (void)state;
    MSG_T tx = {0};
    msg_init(&tx);
    tx.msg_id = MSG_RADIO_IFC_TCP_SEND;
    tx.priority = PRIO_NORMAL;
    tx.val1_u32 = SHARED_BUF_HDR;
    tx.p2 = SPI_FRAME_HEADER_SIZE;
    send_request(&tx, g_tcp_channel_task_queue);
    rt->tx_in_flight = true;
    rt->tx_buf_idx = -1;
}

static void send_chunk_over_tcp(image_flow_state_t *state,
                                flow_runtime_t *rt,
    uint8_t buf_idx,
    uint32_t len) {
    (void)state;
    MSG_T tx = {0};
    uint8_t buf_id = (buf_idx == 0U) ? SHARED_BUF_IMG0 : SHARED_BUF_IMG1;
    msg_init(&tx);
    tx.msg_id = MSG_RADIO_IFC_TCP_SEND;
    tx.priority = PRIO_NORMAL;
    tx.val1_u32 = buf_id;
    tx.p2 = (uint16_t)len;
    send_request(&tx, g_tcp_channel_task_queue);
    rt->tx_in_flight = true;
    rt->tx_buf_idx = (int8_t)buf_idx;
}

static void stop_stream(image_flow_state_t *state, flow_runtime_t *rt) {
    state->streaming = false;
    flow_reset(rt);
}

static void drive_pipeline(image_flow_state_t *state, flow_runtime_t *rt) {
    /* TX any ready chunk */
    if (rt->ready_buf_idx >= 0 && !rt->tx_in_flight) {
        send_chunk_over_tcp(state, rt, (uint8_t)rt->ready_buf_idx, rt->ready_len);
        rt->ready_buf_idx = -1;
        rt->ready_len = 0;
    }

    /* Request next chunk if RX is free and data remains */
    if (!rt->rx_in_flight && rt->ready_buf_idx < 0 && rt->frame_remaining > 0) {
        uint8_t candidate = rt->next_rx_buf;
        if (rt->tx_in_flight && candidate == (uint8_t)rt->tx_buf_idx) {
            candidate ^= 1U; /* avoid clobbering the buffer in TX */
        }
        uint32_t chunk = (rt->frame_remaining > IMG_CHUNK_SIZE) ? IMG_CHUNK_SIZE : rt->frame_remaining;
        request_chunk(state, rt, candidate, chunk);
        rt->next_rx_buf = candidate ^ 1U;
    }

    /* If frame is fully drained and idle, request the next frame size */
    if (rt->frame_remaining == 0 &&
        !rt->rx_in_flight &&
        !rt->tx_in_flight &&
        rt->ready_buf_idx < 0 &&
        !rt->waiting_size) {
        if (!rt->frame_done_notified) {
            MSG_T done = {0};
            msg_init(&done);
            done.msg_id = MSG_RADIO_IFC_CFC_IMG_DONE;
            done.ack = 1;
            msg_queue_put(g_control_flow_task_queue, &done, PRIO_NORMAL, 100);
            rt->frame_done_notified = true;
        }
        rt->waiting_size = true; /* Wait for next control from control flow/SPI */
    }
}

/* Image flow coordinator thread - single message queue, single thread */
void* image_flow_coordinator_thread(void *arg) {
    (void)arg;
    image_flow_state_t *state = &image_flow_state;
    flow_runtime_t rt;

    flow_reset(&rt);
    LOG_INFO("Image flow coordinator thread started");

    while (state->coord_running) {
        MSG_T msg = {0};
        uint8_t prio = 0;
        int ret = msg_queue_get(state->task_queue, &msg, &prio, 100);

        if (ret < 0) {
            continue;
        }

        /* Control messages (ack == 0 and from main) */
        if (msg.ack == 0 &&
            (msg.msg_id == MSG_RADIO_MAIN_IFC_INIT ||
             msg.msg_id == MSG_RADIO_MAIN_IFC_START ||
             msg.msg_id == MSG_RADIO_MAIN_IFC_STOP)) {
            int8_t ack_val = -1;
            switch (msg.msg_id) {
                case MSG_RADIO_MAIN_IFC_INIT:
                    LOG_INFO("IMG_FLOW: INIT");
                    ack_val = 1;
                    break;
                case MSG_RADIO_MAIN_IFC_START:
                    state->streaming = true;
                    flow_reset(&rt);
                    rt.waiting_size = true; /* await incoming control from SPI/control flow */
                    ack_val = 1;
                    break;
                case MSG_RADIO_MAIN_IFC_STOP:
                    stop_stream(state, &rt);
                    ack_val = 1;
                    break;
                default:
                    LOG_WARN("IMG_FLOW: Unknown control msg 0x%08X", msg.msg_id);
                    ack_val = -1;
                    break;
            }
            send_response(&msg, ack_val);
            continue;
        }

        /* Channel responses (ack != 0) */
        if (msg.ack != 0) {
            switch (msg.msg_id) {
                case MSG_RADIO_IFC_SPI_RECV:
                    if (!state->streaming || msg.ack < 0) {
                        LOG_ERROR("IMG_FLOW: SPI recv failed, stopping stream");
                        stop_stream(state, &rt);
                        break;
                    }
                    if (rt.rx_in_flight) {
                        rt.rx_in_flight = false;
                        rt.ready_buf_idx = rt.rx_inflight_buf;
                        rt.ready_len = msg.p2;
                        rt.rx_inflight_buf = -1;
#if IMG_VALIDATE_JPEG
                        uint8_t buf_id = (rt.ready_buf_idx == 0) ? SHARED_BUF_IMG0 : SHARED_BUF_IMG1;
                        uint8_t *buf = shared_buf_get(buf_id);
                        if (buf && rt.ready_len > 0) {
                            rt.bytes_received += rt.ready_len;
                            track_jpeg_markers(&rt, buf, rt.ready_len);
                            if (!rt.jpeg_checked &&
                                rt.total_size > 0 &&
                                rt.bytes_received >= rt.total_size) {
                                validate_jpeg_markers(&rt);
                                rt.jpeg_checked = true;
                            }
                        }
#else
                        if (rt.ready_len > 0) {
                            rt.bytes_received += rt.ready_len;
                        }
#endif
#if IMG_MEASURE_FRAME_TIME
                        if (rt.frame_time_active &&
                            !rt.frame_time_reported &&
                            rt.total_size > 0 &&
                            rt.bytes_received >= rt.total_size) {
                            struct timespec frame_end;
                            clock_gettime(CLOCK_MONOTONIC, &frame_end);
                            uint64_t elapsed = elapsed_us(&rt.frame_start, &frame_end);
                            LOG_INFO("IMG_FLOW: frame RX time %llu us (size=%u bytes)",
                                     (unsigned long long)elapsed, rt.total_size);
                            rt.frame_time_reported = true;
                            rt.frame_time_active = false;
                        }
#endif
                    }
                    break;

                case MSG_RADIO_IFC_TCP_SEND:
                    if (!state->streaming || msg.ack < 0) {
                        LOG_ERROR("IMG_FLOW: TCP send failed, stopping stream");
                        stop_stream(state, &rt);
                        break;
                    }
                    rt.tx_in_flight = false;
                    rt.tx_buf_idx = -1;
                    break;

                default:
                    break;
            }

            /* Drive pipeline */
            if (state->streaming) {
                drive_pipeline(state, &rt);
            }
        }

        /* Content delivery control from control flow */
        if (msg.ack == 0 &&
            (msg.type == TYPE_CONTENT_DELIVERY ||
             msg.msg_id == MSG_WCEPCB_RADIO_EXEC_TRIGGER_JPEG_RX)) {
            if (!state->streaming) {
                continue;
            }
            if (!rt.waiting_size || rt.frame_remaining > 0) {
                continue;
            }
            rt.waiting_size = false;
            uint32_t size = msg.val1_u32 & 0x00FFFFFFU;
            rt.frame_remaining = size;
            rt.total_size = size;
            rt.bytes_received = 0;
#if IMG_MEASURE_FRAME_TIME
            rt.frame_time_active = false;
            rt.frame_time_reported = false;
#endif
#if IMG_VALIDATE_JPEG
            rt.jpeg_checked = false;
            rt.first_captured = false;
            rt.first_len = 0;
            rt.last_len = 0;
#endif
            uint8_t *hdr = shared_buf_get(SHARED_BUF_HDR);
            if (hdr) {
                hdr[0] = (size >> 16) & 0xFFU;
                hdr[1] = (size >> 8) & 0xFFU;
                hdr[2] = size & 0xFFU;
            }
            rt.frame_done_notified = false;
            if (rt.frame_remaining < MIN_JPEG_FRAME_SIZE ||
                rt.frame_remaining > MAX_JPEG_FRAME_SIZE) {
                LOG_ERROR("IMG_FLOW: invalid frame size %u", rt.frame_remaining);
                rt.frame_remaining = 0;
                rt.waiting_size = true;
                continue;
            }

            send_header_over_tcp(state, &rt);
            uint32_t chunk = (rt.frame_remaining > IMG_CHUNK_SIZE) ? IMG_CHUNK_SIZE : rt.frame_remaining;
            request_chunk(state, &rt, rt.next_rx_buf, chunk);
            rt.next_rx_buf ^= 1U;
        }
    }

    LOG_INFO("Image flow coordinator thread stopped");
    return NULL;
}

/* API Implementation */
static int image_flow_init(void) {
    if (image_flow_prepare(&image_flow_state) != 0) {
        return -1;
    }
    LOG_INFO("Image flow coordinator initialized");
    return 0;
}

static int image_flow_start(void) {
    image_flow_state_t *state = &image_flow_state;

    if (image_flow_prepare(state) != 0) {
        return -1;
    }
    state->coord_running = true;

    if (thread_create(&state->coord_thread, image_flow_coordinator_thread, NULL, "img_flow") != 0) {
        LOG_ERROR("Failed to create coordinator thread");
        state->coord_running = false;
        return -1;
    }

    LOG_INFO("Image flow coordinator started");
    return 0;
}

static int image_flow_stop(void) {
    image_flow_state_t *state = &image_flow_state;

    state->streaming = false;
    state->coord_running = false;

    if (state->coord_thread) {
        thread_join(state->coord_thread);
        state->coord_thread = 0;
    }

    LOG_INFO("Image flow coordinator stopped");
    return 0;
}

/* Public API */
const struct image_flow_coordinator_ops image_flow_coordinator = {
    .init = image_flow_init,
    .start = image_flow_start,
    .stop = image_flow_stop,
};
