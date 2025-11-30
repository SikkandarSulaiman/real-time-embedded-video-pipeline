/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/** @file
 * @brief WiFi Camera Demo
 */

#include <zephyr/logging/log.h>
// LOG_MODULE_REGISTER(WiFiCam, CONFIG_LOG_DEFAULT_LEVEL);
LOG_MODULE_REGISTER(WiFiCam, LOG_LEVEL_DBG);

#if defined(CLOCK_FEATURE_HFCLK_DIVIDE_PRESENT) || NRF_CLOCK_HAS_HFCLK192M
#include <nrfx_clock.h>
#endif

#include <stdio.h>
#include <string.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/sys/atomic.h>   /* 调试计数用 (For debug counting) */
// #include <zephyr/drivers/video.h>
// #include <zephyr/drivers/video/arducam_mega.h>

#include "app_bluetooth.h"
#include "socket_util.h"
#include "oldfixed_image.h"

/* to receive CMOS image */
#include "image_capture.h"
#include "socket_client.h"
/* create a message queue and register it to image capture thread */
K_MSGQ_DEFINE(img_chunk_ble_tx_q, sizeof(img_tx_command_t), 8, 4);
K_MSGQ_DEFINE(img_chunk_socket_tx_q, sizeof(img_tx_command_t), 8, 4);
/* debug probe pins */
const struct gpio_dt_spec p01 = GPIO_DT_SPEC_GET(DT_ALIAS(p01), gpios);
const struct gpio_dt_spec p02 = GPIO_DT_SPEC_GET(DT_ALIAS(p02), gpios);

/**********External Resources START**************/
extern struct sockaddr_in pc_addr;
/**********External Resources END**************/

#define RESET_CAMERA               0xFF
#define SET_PICTURE_RESOLUTION     0x01
#define SET_VIDEO_RESOLUTION       0x02
#define SET_BRIGHTNESS             0x03
#define SET_CONTRAST               0x04
#define SET_SATURATION             0x05
#define SET_EV                     0x06
#define SET_WHITEBALANCE           0x07
#define SET_SPECIAL_EFFECTS        0x08
#define SET_FOCUS_ENABLE           0x09
#define SET_EXPOSURE_GAIN_ENABLE   0x0A
#define SET_WHITE_BALANCE_ENABLE   0x0C
#define SET_MANUAL_GAIN            0x0D
#define SET_MANUAL_EXPOSURE        0x0E
#define GET_CAMERA_INFO            0x0F
#define TAKE_PICTURE               0x10
#define SET_SHARPNESS              0x11
#define DEBUG_WRITE_REGISTER       0x12
#define STOP_STREAM                0x21
#define GET_FRM_VER_INFO           0x30
#define GET_SDK_VER_INFO           0x40
#define SET_IMAGE_QUALITY          0x50
#define SET_LOWPOWER_MODE          0x60

extern const uint8_t fixed_image_data[FIXED_IMAGE_SIZE];

/* ========== 客户端与命令 ========= (Client and Commands) */
enum client_type {
    client_type_NONE,
    client_type_BLE,
    client_type_SOCKET
};
enum app_command_type {
    APPCMD_CAM_COMMAND, APPCMD_TAKE_PICTURE, APPCMD_START_STOP_STREAM, APPCMD_SOCKET_RX
};
struct app_command_t {
    enum app_command_type type;
    enum client_type mode;
    uint8_t cam_cmd;
    /* 放大，避免 socket 回调中的数据被截断 (Enlarged to avoid data truncation in socket callback) */
    uint8_t data[128];
};
K_MSGQ_DEFINE(msgq_app_commands, sizeof(struct app_command_t), 8, 4);

struct client_state {
    uint8_t req_stream      : 1;
    uint8_t req_stream_stop : 1;
    uint8_t stream_active   : 1;
};
 struct client_state client_state_ble    = {0};
 struct client_state client_state_socket = {0};

/* ========== 速率统计 & 调试计数 ========= (Rate Statistics & Debug Counting) */
static void on_timer_count_bytes_func(struct k_timer *timer);
K_TIMER_DEFINE(m_timer_count_bytes, on_timer_count_bytes_func, NULL);
static int counted_bytes_sent = 0;
/* 近 1 秒发送/填充的块数（仅 Socket），用于速率打印 (Number of blocks sent/filled in nearly 1 second (Socket only), used for rate printing) */
static atomic_t dbg_chunks_sent   = ATOMIC_INIT(0);
static atomic_t dbg_chunks_filled = ATOMIC_INIT(0);

/* ========== Socket 帧头/尾模板 ========= (Socket Frame Header/Footer Template) */
static uint8_t socket_head_and_tail[] = {0xff, 0xaa, 0x00, 0xff, 0xbb};

/* ========== 前置声明（修复隐式声明报错） ========= (Forward Declarations - Fix implicit declaration errors) */
static void client_request_single_capture(struct client_state *state);
static void client_request_stream_start_stop(struct client_state *state, bool start);
static int  client_check_start_request(struct client_state *state);
static int  client_check_stop_request(struct client_state *state);

/* ========== 发送函数 ========= */
static inline void cam_send_picture_data_socket(const uint8_t *data, int length)
{
    counted_bytes_sent += length;
    while (length >= 1024) {
        cam_send(data, 1024);
        data += 1024;
        length -= 1024;
    }
    if (length > 0) cam_send(data, length);
}
static inline void cam_send_picture_data_ble(const uint8_t *data, int length)
{
    counted_bytes_sent += length;
    app_bt_send_picture_data(data, length);
}

/* 修正：不要 &socket_head_and_tail 这种“数组指针” (Correction: Do not use &socket_head_and_tail "array pointer") */
static void cam_to_pc_command_send(uint8_t type, uint8_t *buffer, uint32_t length)
{
    socket_head_and_tail[2] = type;
    cam_send(socket_head_and_tail, 3);
    if (length != 0) {
    cam_send((uint8_t *)&length, 4); /* 注意端序：此处是小端；PC 需匹配 (Note endianness: little-endian here; PC must match) */
        cam_send(buffer, length);
    }
    cam_send(&socket_head_and_tail[3], 2);
    LOG_DBG("cam_to_pc_command_send: type=0x%02x len=%u", type, (unsigned)length);
}

/* ========== 信息上报 ========= */
static int report_mega_info(void)
{
    static const char info[] =
        "ReportCameraInfo\r\n"
        "Camera Type:Virtual\r\n"
        "Camera Support Resolution:96x96,320x240,640x480,1280x720,2048x1536\r\n"
        "Camera Support special effects:0\r\n"
        "Camera Support Focus:0\r\n"
        "Camera Exposure Value Max:0\r\n"
        "Camera Exposure Value Min:0\r\n"
        "Camera Gain Value Max:0\r\n"
        "Camera Gain Value Min:0\r\n"
        "Camera Support Sharpness:0\r\n";
    uint32_t len = strlen(info);
    cam_to_pc_command_send(0x02, (uint8_t *)info, len);
    return 0;
}

/* ========== 命令接收 ========= */
static uint8_t recv_process(uint8_t *buff)
{
    LOG_INF("recv_process: cmd %x, data %x", buff[0], buff[1]);
    switch (buff[0]) {
    case SET_PICTURE_RESOLUTION:
        LOG_INF("camcmd: SET_PICTURE_RESOLUTION");
        break;
    case SET_VIDEO_RESOLUTION:
        LOG_INF("camcmd: SET_VIDEO_RESOLUTION");
        if (!client_state_socket.stream_active) {
            client_request_stream_start_stop(&client_state_socket, true);
        }
        break;
    case GET_CAMERA_INFO:
        report_mega_info();
        break;
    case TAKE_PICTURE:
        LOG_INF("Take picture");
        client_request_single_capture(&client_state_socket);
        break;
    case STOP_STREAM:
        if (client_state_socket.stream_active) {
            LOG_INF("Stop video stream");
            client_request_stream_start_stop(&client_state_socket, false);
        }
        break;
    default:
        break;
    }
    return buff[0];
}

/* ========== 客户端请求/状态 ========= */
static void client_request_single_capture(struct client_state *state)
{
    if (!state->stream_active) {
        state->req_stream = 1;
    state->req_stream_stop = 1; /* 单帧完成即停 (Stop after single frame is completed) */
    }
}
static void client_request_stream_start_stop(struct client_state *state, bool start)
{
    if (start) state->req_stream = 1;
    else       state->req_stream_stop = 1;
}
static int client_check_start_request(struct client_state *state)
{
    if (state->req_stream && !state->stream_active) {
        state->req_stream = 0;
        state->stream_active = 1;
        return 1;
    }
    return 0;
}
static int client_check_stop_request(struct client_state *state)
{
    if (state->req_stream_stop && state->stream_active) {
        state->req_stream_stop = 0;
        state->stream_active = 0;
        return 1;
    }
    return 0;
}

/* ========== BLE 回调 ========= */
static void register_app_command(const struct app_command_t *command)
{
    if (k_msgq_put(&msgq_app_commands, command, K_NO_WAIT) != 0) {
        LOG_ERR("Command buffer full!");
    }
}
static void app_bt_connected_callback(void)    { LOG_INF("Bluetooth connection established"); }
static void app_bt_ready_callback(void)        { LOG_INF("Bluetooth client ready"); }
static void app_bt_disconnected_callback(void)
{
    LOG_INF("Bluetooth disconnected");
    client_state_ble.req_stream = 0;
    client_state_ble.req_stream_stop = 0;
    client_state_ble.stream_active = 0;
}
static void app_bt_take_picture_callback(void)
{
    static struct app_command_t cmd = {.type = APPCMD_TAKE_PICTURE, .mode = client_type_BLE};
    register_app_command(&cmd);
}
static void app_bt_enable_stream_callback(bool enable)
{
    static struct app_command_t cmd = {.type = APPCMD_START_STOP_STREAM, .mode = client_type_BLE};
    cmd.data[0] = enable ? 1 : 0;
    register_app_command(&cmd);
}
static void app_bt_change_resolution_callback(uint8_t resolution)
{
    static struct app_command_t cmd = {.type = APPCMD_CAM_COMMAND, .cam_cmd = SET_PICTURE_RESOLUTION};
    cmd.data[0] = 0x10 | (resolution & 0xF);
    register_app_command(&cmd);
}
const struct app_bt_cb app_bt_callbacks = {
    .connected        = app_bt_connected_callback,
    .ready            = app_bt_ready_callback,
    .disconnected     = app_bt_disconnected_callback,
    .take_picture     = app_bt_take_picture_callback,
    .enable_stream    = app_bt_enable_stream_callback,
    .change_resolution= app_bt_change_resolution_callback,
};

/* ========== 速率统计 ========= */
static void on_timer_count_bytes_func(struct k_timer *timer)
{
    // if (counted_bytes_sent > 0) {
    //     int kbps   = (counted_bytes_sent * 8) / 1024;
    //     int chunks = atomic_set(&dbg_chunks_sent, 0);   /* 读出并清零 */
    //     int filled = atomic_set(&dbg_chunks_filled, 0); /* 读出并清零 */
    //     LOG_INF("Data transferred: %i kbps | chunks(sent=%d filled=%d) | pos=%u/%u "
    //             "| rd=%u wr=%u rdy[0]=%u rdy[1]=%u len[0]=%u len[1]=%u",
    //             kbps, chunks, filled,
    //             (unsigned)s_img_pos_sock, (unsigned)FIXED_IMAGE_SIZE,
    //             (unsigned)s_pp_sock.rd, (unsigned)s_pp_sock.wr,
    //             (unsigned)s_pp_sock.ready[0], (unsigned)s_pp_sock.ready[1],
    //             (unsigned)s_pp_sock.len[0], (unsigned)s_pp_sock.len[1]);
    //     counted_bytes_sent = 0;
    // }
}

/* ========== Socket RX ========= */
void socket_rx_callback(uint8_t *data, uint16_t len)
{
    static struct app_command_t app_cmd_socket = {.type = APPCMD_SOCKET_RX};
    LOG_DBG("SOCKET RX callback");
    uint16_t cpy = len > sizeof(app_cmd_socket.data) ? sizeof(app_cmd_socket.data) : len;
    memcpy(app_cmd_socket.data, data, cpy);
    register_app_command(&app_cmd_socket);
}


/* ========== main ========= */
int main(void)
{
    int err;
    int ret;
    uint32_t sent_bytes = 0;

#if defined(CLOCK_FEATURE_HFCLK_DIVIDE_PRESENT) || NRF_CLOCK_HAS_HFCLK192M
    /* hardcode to 128MHz */
    nrfx_clock_divider_set(NRF_CLOCK_DOMAIN_HFCLK, NRF_CLOCK_HFCLK_DIV_1);
#endif
    k_sleep(K_SECONDS(1));
    printk("Starting %s with CPU frequency: %d MHz\n", CONFIG_BOARD, SystemCoreClock / MHZ(1));

    ret = app_bt_init(&app_bt_callbacks);
    if (ret < 0) {
        LOG_ERR("Error initializing Bluetooth");
        return -1;
    }

    net_util_set_callback(socket_rx_callback);
    k_timer_start(&m_timer_count_bytes, K_MSEC(1000), K_MSEC(1000));

    // k_sleep(K_SECONDS(15));
    // start_image_transfer();

    img_tx_command_t img_tx_cmd;

    while (1) {
        struct app_command_t new_command;
        if (k_msgq_get(&msgq_app_commands, &new_command, K_USEC(50)) == 0) {
            switch (new_command.type) {
            case APPCMD_TAKE_PICTURE:
                LOG_INF("TAKE PICTURE");
                /* BLE 单帧 (BLE single frame) */
                client_request_single_capture(&client_state_ble);
                break;
            case APPCMD_CAM_COMMAND:
                if (new_command.cam_cmd == SET_PICTURE_RESOLUTION) {
                    LOG_INF("Change resolution to 0x%x", new_command.data[0]);
                }
                break;
            case APPCMD_START_STOP_STREAM: {
                bool enable = new_command.data[0] > 0;
                if (enable) {
                    LOG_INF("Starting BLE stream!");
                    client_request_stream_start_stop(&client_state_ble, true);
                } else {
                    LOG_INF("Stopping BLE stream");
                    client_request_stream_start_stop(&client_state_ble, false);
                }
                break;
            }
            case APPCMD_SOCKET_RX: {
                uint8_t socket_cmd_buf[CAM_COMMAND_MAX_SIZE - 2];
                ret = process_socket_rx_buffer(new_command.data, socket_cmd_buf);
                if (ret > 0) {
                    LOG_INF("Valid command received. Length:%d", ret);
                    LOG_HEXDUMP_INF(socket_cmd_buf, ret, "Data: ");
                    recv_process(socket_cmd_buf);
                } else {
                    LOG_INF("Invalid SOCKET command received:%d", ret);
                }
                break;
            }
            default:
                break;
            }
        }

		if (k_msgq_get(&img_chunk_socket_tx_q, &img_tx_cmd, K_MSEC(1)) == 0) {
			err = 0;
            switch (img_tx_cmd.cmdtype) {
                case IMG_TX_CMD_HEADER:
                    LOG_DBG("Sending picture header: %d bytes", img_tx_cmd.frame_size);
                    sent_bytes = 0;
                    uint8_t header[] = {0xFF, 0xAA, 0x01};
                    cam_send(header, sizeof(header));
                    cam_send((uint8_t *)&img_tx_cmd.frame_size, 4);
                    break;
                case IMG_TX_CMD_DATA:
                    LOG_DBG("Sending data chunk %d, size %d bytes", img_tx_cmd.chunk_num, img_tx_cmd.len);
                    sent_bytes += cam_send(img_tx_cmd.data, img_tx_cmd.len);
                    break;
                case IMG_TX_CMD_FOOTER:
                    LOG_DBG("Sending picture footer");
                    uint8_t footer[] = {0xFF, 0xBB};
                    cam_send(footer, sizeof(footer));
                    break;
                default:
                    break;
            }
            k_sem_give(img_tx_cmd.tx_complete_sem);
		}

        if (k_msgq_get(&img_chunk_ble_tx_q, &img_tx_cmd, K_MSEC(1)) == 0) {
			err = 0;
            switch (img_tx_cmd.cmdtype) {
                case IMG_TX_CMD_HEADER:
                    sent_bytes = 0;
                    LOG_DBG("Sending picture header: %d bytes", img_tx_cmd.frame_size);
                    app_bt_send_picture_header(img_tx_cmd.frame_size);
                    break;
                case IMG_TX_CMD_DATA:
                    app_bt_send_picture_data(img_tx_cmd.data, img_tx_cmd.len);
                    sent_bytes += img_tx_cmd.len;
                    break;
                case IMG_TX_CMD_FOOTER:
                    LOG_DBG("Sent image data total %d bytes", sent_bytes);
                    break;
                default:
                    break;
            }
            k_sem_give(img_tx_cmd.tx_complete_sem);
		}

    }
    return 0;
}
