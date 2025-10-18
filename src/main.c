/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/** @file
 * @brief WiFi Camera Demo
 */

#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(WiFiCam, CONFIG_LOG_DEFAULT_LEVEL);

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

/* ========== 仅 Wi-Fi 使用：Ping-Pong 双缓冲 =========
   - 两块固定缓存严格交替
   - 生产者：pp2_try_fill 负责把源数据尽可能写入当前写块，写满就翻转并标记 ready
   - 消费者：pp2_try_send_socket 负责把 ready 的读块发出去，发完清空并翻转
*/
#define PP_CHUNK_SZ  4096  /* 每块缓存大小，可根据协议改为 1024/1460/4096 等 (Size of each buffer block, can be changed to 1024/1460/4096 etc. according to protocol) */
typedef struct {
    uint8_t  buf[2][PP_CHUNK_SZ];
    uint16_t len[2];     /* 每块已写入的有效长度 (Valid length written in each block) */
    uint8_t  ready[2];   /* 0=空闲, 1=待发送 (0=idle, 1=ready to send) */
    uint8_t  rd;         /* 当前读块索引 (Current read block index) */
    uint8_t  wr;         /* 当前写块索引 (Current write block index) */
} ppbuf2_t;

/* 仅为 Socket 保留一套 ping-pong 双缓冲与帧状态 (Only reserve a set of ping-pong double buffers and frame state for Socket) */
static ppbuf2_t s_pp_sock;
static ppbuf2_t s_pp_ble;
static size_t   s_img_pos_sock = 0;
static size_t   s_img_pos_ble = 0;

static inline void pp2_init(ppbuf2_t *q) {
    q->len[0] = q->len[1] = 0;
    q->ready[0] = q->ready[1] = 0;
    q->rd = 0;
    q->wr = 0;
}

/* === 调试：随时打印 ping-pong 状态（放在全局变量定义之后，避免未声明引用） === (Debug: Print ping-pong state at any time, placed after global variable definitions to avoid undeclared references) */
static inline void pp2_dump_state(const char *tag, const ppbuf2_t *q)
{
    LOG_DBG("[%s] rd=%u wr=%u | len[0]=%u rdy[0]=%u | len[1]=%u rdy[1]=%u | s_img_pos=%u/%u",
            tag, q->rd, q->wr,
            (unsigned)q->len[0], (unsigned)q->ready[0],
            (unsigned)q->len[1], (unsigned)q->ready[1],
            (unsigned)s_img_pos_sock, (unsigned)FIXED_IMAGE_SIZE);
}

/* 生产者：尽可能把 src 拷入当前写块；如果两块都待发（写不进），返回 0 (Producer: Try to copy src into the current write block; if both blocks are pending (cannot write), return 0) */
/* 生产者：尽可能把 src 拷入当前写块；如果两块都待发（写不进），返回 0（不再 warn） (Producer: Try to copy src into the current write block; if both blocks are pending (cannot write), return 0 (no more warnings)) */
static size_t pp2_try_fill(ppbuf2_t *q, const uint8_t *src, size_t len)
{
    size_t total = 0;

    while (len > 0) {
    /* 两块都 ready：背压，静默返回，让消费者去清 (Both blocks are ready: backpressure, return silently, let consumer clear) */
        if (q->ready[0] && q->ready[1]) {
            return total;  /* 不再打印 WR blocked 警告 (No longer print WR blocked warning) */
        }
    /* 当前写块如果已标 ready，切到另一块 (If the current write block is marked ready, switch to the other block) */
        if (q->ready[q->wr]) {
            q->wr ^= 1;
            continue;
        }

        size_t cur  = q->len[q->wr];
        size_t room = PP_CHUNK_SZ - cur;
        if (room == 0) {
            q->ready[q->wr] = 1;   /* 填满 => 标 ready 并换块 (Filled => mark ready and switch block) */
            q->wr ^= 1;
            continue;
        }

    /* 限制一次只写“当前写块剩余空间”，避免一口气把两块都顶满 (Limit writing to the remaining space of the current write block at a time to avoid filling both blocks at once) */
        size_t chunk = (len < room) ? len : room;
        memcpy(&q->buf[q->wr][cur], src, chunk);
        q->len[q->wr] += chunk;

        src  += chunk;
        len  -= chunk;
        total += chunk;

        if (q->len[q->wr] >= PP_CHUNK_SZ) {
            q->ready[q->wr] = 1;
            q->wr ^= 1;
        }
    }
    return total;
}


/* 消费者：如果有 ready 块就发送；成功后清空并翻转读指针。返回本次发送字节数。 (Consumer: If there is a ready block, send it; after success, clear and flip the read pointer. Returns the number of bytes sent this time.) */
static size_t pp2_try_send_socket(ppbuf2_t *q)
{
    if (!q->ready[q->rd]) return 0;

    const uint8_t *p = q->buf[q->rd];
    int n = q->len[q->rd];

    int left = n;
    while (left >= 1024) {
        cam_send(p, 1024);
        p    += 1024;
        left -= 1024;
    }
    if (left > 0) {
        cam_send(p, left);
    }

    // /* 关键：给网络栈一点时间处理已提交的数据 (Key: Give the network stack some time to process the submitted data) */
    // k_yield(); /* 或者 k_sleep(K_MSEC(0)); (Or k_sleep(K_MSEC(0));) */

    q->ready[q->rd] = 0;
    q->len[q->rd]   = 0;
    q->rd ^= 1;

    counted_bytes_sent += n;
    return (size_t)n;
}

/* BLE 消费者：把 ready 的块整块交给 BLE 层发送（底层会自动按 MTU 切片） (BLE Consumer: Send the entire ready block to the BLE layer, the underlying layer will automatically slice according to MTU) */
static size_t pp2_try_send_ble(ppbuf2_t *q)
{
    if (!q->ready[q->rd]) {
        return 0;
    }

    const uint8_t *p = q->buf[q->rd];
    int n = q->len[q->rd];

    app_bt_send_picture_data(p, n);   /* 内部已自动切片 (Slicing is done automatically inside) */

    q->ready[q->rd] = 0;
    q->len[q->rd]   = 0;
    q->rd ^= 1;

    counted_bytes_sent += n;
    return (size_t)n;
}


static inline bool pp2_all_empty(const ppbuf2_t *q) {
    return (q->ready[0] == 0 && q->len[0] == 0) &&
           (q->ready[1] == 0 && q->len[1] == 0);
}

static inline void start_new_frame_sock(void) {
    pp2_init(&s_pp_sock);
    s_img_pos_sock = 0;
    pp2_dump_state("FRAME-RESET", &s_pp_sock);
}

/* ========== 发送函数 ========= */
static inline void cam_send_picture_data_socket(const uint8_t *data, int length)
{
    /* 目前仅在 pp2_try_send_socket 内累加统计，这里保留给 BLE 共用场景 (Currently only accumulated in pp2_try_send_socket, reserved here for BLE shared scenarios) */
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

void video_preview(void)
{
    static bool inited = false;
    static bool s_sock_frame_open = false; 
    static bool s_ble_frame_open = false; /* 本帧帧头是否已发 (Whether the frame header for this frame has been sent) */

    if (!inited) {
        pp2_init(&s_pp_sock);
        pp2_init(&s_pp_ble);
        s_img_pos_sock   = 0;
        s_img_pos_ble   = 0;
        s_sock_frame_open = false;
        s_ble_frame_open = false;
        inited = true;
    }


            /* ===== Socket：是否需要开新帧 ===== */
    if (client_check_start_request(&client_state_ble)) {
        /* 准备开始一帧：先清 ping-pong & 位置，再等下面发帧头 (Prepare to start a frame: first clear ping-pong & position, then wait to send frame header below) */;
        s_ble_frame_open = false;
    }

    
    if (client_check_start_request(&client_state_socket)) {

        s_sock_frame_open = false;
    }

/* 若流处于 active 但本帧还没开，则发帧头+长度 */
if (client_state_ble.stream_active && !s_ble_frame_open) {
    pp2_init(&s_pp_ble);
    s_img_pos_ble = 0;

   app_bt_send_picture_header(FIXED_IMAGE_SIZE);
    s_ble_frame_open = true;
    // k_yield();
}

/* 若流处于 active 但本帧还没开，则发帧头+长度 */
if (client_state_socket.stream_active && !s_sock_frame_open) {
    /* <<< 新增：每次开帧都清状态，保证能从 0 开始写 >>> */
    pp2_init(&s_pp_sock);
    s_img_pos_sock = 0;

    socket_head_and_tail[2] = 0x01;
    cam_send(&socket_head_and_tail[0], 3);
    uint32_t len_le = FIXED_IMAGE_SIZE;   /* PC 若按网络序，请改 htonl (If PC uses network byte order, change to htonl) */
    cam_send((uint8_t *)&len_le, 4);
    s_sock_frame_open = true;
    // k_yield();
}


  

    /* ===== 先生产：只有“本帧已开启”时才去填数据 ===== */
    if (client_state_socket.stream_active && s_sock_frame_open &&
        (s_img_pos_sock < FIXED_IMAGE_SIZE)) {

        size_t remain = FIXED_IMAGE_SIZE - s_img_pos_sock;
        size_t wrote  = pp2_try_fill(&s_pp_sock, &fixed_image_data[s_img_pos_sock], remain);
        s_img_pos_sock += wrote;

    /* 帧末：最后一个未满块也要 flush 成 ready (At the end of the frame: the last unfilled block also needs to be flushed to ready) */
        if (s_img_pos_sock >= FIXED_IMAGE_SIZE) {
            uint8_t cur = s_pp_sock.wr;
            if (s_pp_sock.len[cur] > 0 && !s_pp_sock.ready[cur]) {
                s_pp_sock.ready[cur] = 1;
            }
        }
    /* 如果 wrote 为 0，说明两块都 ready，等待下一轮消费者清空即可 (If wrote is 0, it means both blocks are ready, just wait for the next round for the consumer to clear) */
    }


        /* ===== 先生产：只有“本帧已开启”时才去填数据 ===== */
    if (client_state_ble.stream_active && s_ble_frame_open &&
        (s_img_pos_ble < FIXED_IMAGE_SIZE)) {

        size_t remain = FIXED_IMAGE_SIZE - s_img_pos_ble;
        size_t wrote  = pp2_try_fill(&s_pp_ble, &fixed_image_data[s_img_pos_ble], remain);
        s_img_pos_ble += wrote;

    /* 帧末：最后一个未满块也要 flush 成 ready (At the end of the frame: the last unfilled block also needs to be flushed to ready) */
        if (s_img_pos_ble >= FIXED_IMAGE_SIZE) {
            uint8_t cur = s_pp_ble.wr;
            if (s_pp_ble.len[cur] > 0 && !s_pp_ble.ready[cur]) {
                s_pp_ble.ready[cur] = 1;
            }
        }
    /* 如果 wrote 为 0，说明两块都 ready，等待下一轮消费者清空即可 (If wrote is 0, it means both blocks are ready, just wait for the next round for the consumer to clear) */
    }
    /* ===== 后消费：把 ready 块全部发掉 ===== (After production: send all ready blocks) */
    if (client_state_socket.stream_active && s_sock_frame_open) {
        pp2_try_send_socket(&s_pp_sock); 
        
    }

    /* 发送 ready 块 —— BLE (Send ready blocks - BLE) */
if (client_state_ble.stream_active && s_ble_frame_open) {
    pp2_try_send_ble(&s_pp_ble);   // 不用 while 循环
}

    
    
    if (client_state_ble.stream_active &&
    s_ble_frame_open &&
    (s_img_pos_ble >= FIXED_IMAGE_SIZE) &&
    pp2_all_empty(&s_pp_ble)) {


    s_ble_frame_open = false;

    // if (client_state_ble.req_stream_stop) {
    //     client_check_stop_request(&client_state_ble);  // 单帧模式 (Single frame mode)
    // } else {
    //     pp2_init(&s_pp_ble);                           // 连续推流：复位生产侧 (Continuous streaming: reset producer side)
    //     s_img_pos_ble = 0;
    //     // 下一轮会在 "!s_ble_frame_open" 分支里重新发帧头 (Next round will resend frame header in "!s_ble_frame_open" branch)
    // }
}



    /* ===== 帧尾：当本帧数据已写完 且 两块都空，发送帧尾 ===== (Frame end: when all frame data is written and both blocks are empty, send frame tail) */
    if (client_state_socket.stream_active &&
        s_sock_frame_open &&
        (s_img_pos_sock >= FIXED_IMAGE_SIZE) &&
        pp2_all_empty(&s_pp_sock)) {

    cam_send(&socket_head_and_tail[3], 2); /* 0xFF,0xBB 帧尾 (0xFF,0xBB frame tail) */
    s_sock_frame_open = false;            /* 结束本帧 (End this frame) */

    // if (client_state_socket.req_stream_stop) {
    //     /* 单帧/STOP：真正停流 (Single frame/STOP: actually stop streaming) */
    //     client_check_stop_request(&client_state_socket);
    // } else {
    //     /* 连续推流：下一帧由上面的逻辑自动开启（下一轮会发帧头） (Continuous streaming: next frame will be automatically started by above logic, next round will send frame header) */
    //     /* 此处不立即发帧头，给 PC/网络栈一点喘息，更稳 (Do not send frame header immediately here, give PC/network stack a break, more stable) */
    // }
    }

    // /* 兜底：处理外部停流 (Fallback: handle external stream stop) */
    client_check_stop_request(&client_state_ble);
    client_check_stop_request(&client_state_socket);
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

    k_sleep(K_SECONDS(20));
    start_image_transfer();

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

        // video_preview();
        // k_sleep(K_USEC(100)); // 需要时可打开降低占用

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
