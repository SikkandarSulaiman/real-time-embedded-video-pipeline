#ifndef MESSAGE_H
#define MESSAGE_H

#include "stdint.h"
#include "stdbool.h"
#include "../defs.h"

#define MSG_START_BYTE                  0xAA
#define MSG_END_BYTE                    0x55

typedef enum MSG_PRIO {
    PRIO_LOW =                          10U,
    PRIO_DEFAULT =                      32U,
    PRIO_NORMAL =                       64U,
    PRIO_ABOVE_NORMAL =                 128U,
    PRIO_HIGH =                         164U,
    PRIO_VERY_HIGH =                    192U,
    PRIO_CRITICAL =                     254U,
    PRIO_HIGHEST =                      255U
} MSG_PRIO_T;

#define SRC_DEV_NONE                    0x00U
#define SRC_DEV_WCEPCB                  DEVICE_WCEPCB
#define SRC_DEV_RADIO                   DEVICE_RADIO
#define SRC_DEV_RECVR                   DEVICE_RECVR

#define DEST_DEV_NONE                   0x0U
#define DEST_DEV_WCEPCB                 (1 << 0)
#define DEST_DEV_RADIO                  (1 << 1)
#define DEST_DEV_RECVR                  (1 << 2)

#define SCOPE_PRIVATE                   0x0U
#define SCOPE_SHARED                    0x1U

#define ORIGIN_INTERNAL                 0x0U
#define ORIGIN_EXTERNAL                 0x1U

/* Internal Task IDs in each devices */
#define TASK_NONE                       0x00U
#define TASK_MAIN                       0x01U
#define TASK_IMAGE_FLOW_COORD           0x02U //IFC
#define TASK_CONTROL_FLOW_COORD         0x03U //CFC
#define TASK_SPI_CHANNEL                0x04U
#define TASK_TCP_CHANNEL                0x05U
#define TASK_UDP_CHANNEL                0x06U
#define TASK_BLE_CHANNEL                0x07U
#define TASK_DCMI_CAPTURE               0x08U
#define TASK_JPEG_CONVERT               0x09U

#define CMD_NONE                        0x00U
#define CMD_INIT                        0x01U
#define CMD_START                       0x02U
#define CMD_STOP                        0x03U
#define CMD_EXEC                        0x04U
#define CMD_GETCFG                      0x05U
#define CMD_SETCFG                      0x06U
#define CMD_UNSETCFG                    0x07U

/* Generic Task actions/parameters - used for both internal and external */
#define PARAM_NONE                      0x00U
#define PARAM_CFG_RSSI                  0x01U
#define PARAM_CFG_UPTIME                0x02U
#define PARAM_EXEC_IMAGE_READY          0x03U
#define PARAM_EXEC_HANDSHAKE            0x04U
#define PARAM_EXEC_DCMI_CAPTURE         0x05U
#define PARAM_EXEC_JPEG_COMPRESS        0x06U
#define PARAM_EXEC_FRAME_PASS           0x07U
#define PARAM_EXEC_OPEN                 0x08U
#define PARAM_EXEC_CLOSE                0x09U
#define PARAM_EXEC_SEND                 0x0AU
#define PARAM_EXEC_RECV                 0x0BU
#define PARAM_EXEC_STREAM_ON            0x0CU
#define PARAM_PING                      0x0DU
#define PARAM_EXEC_SEND_QUEUE           0x0EU
#define PARAM_EXEC_RECV_QUEUE           0x0FU
#define PARAM_EXEC_SEND_BUFFER          0x10U
#define PARAM_EXEC_RECV_BUFFER          0x11U

#define TYPE_CONTROL_FLOW               0x0U
#define TYPE_CONTENT_DELIVERY           0x1U
#define TYPE_CONTENT_REQUEST            0x2U
#define TYPE_NOTIFY_MESSAGE             0x3U
#define TYPE_ERROR                      0x4U

#define MAKE_E_MSG_ID(src_dev, dest_dev, cmd_val, param_val) \
    ( ((uint32_t)(src_dev) & 0x3U)        | \
      (((uint32_t)(dest_dev) & 0xFU)   << 2)  | \
      (((uint32_t)(SCOPE_SHARED))     << 6)  | \
      (((uint32_t)(ORIGIN_EXTERNAL))    << 7)  | \
      (((uint32_t)(0) & 0xFU)  << 8)  | \
      (((uint32_t)(0) & 0xFU) << 12) | \
      (((uint32_t)(cmd_val) & 0xFFU)  << 16) | \
      (((uint32_t)(param_val) & 0xFFU) << 24))

#define MAKE_I_MSG_ID(device, src_task, dest_task, cmd_val, param_val) \
    ( ((uint32_t)(device) & 0x3U)        | \
      (((uint32_t)(device) & 0xFU)   << 2)  | \
      (((uint32_t)(SCOPE_PRIVATE))     << 6)  | \
      (((uint32_t)(ORIGIN_INTERNAL))    << 7)  | \
      (((uint32_t)(src_task) & 0xFU)  << 8)  | \
      (((uint32_t)(dest_task) & 0xFU) << 12) | \
      (((uint32_t)(cmd_val) & 0xFFU)  << 16) | \
      (((uint32_t)(param_val) & 0xFFU) << 24))

/* External message IDs (cross-device protocol messages) */
typedef enum {
    MSG_RECVR_RADIO_GET_RSSI = MAKE_E_MSG_ID(SRC_DEV_RECVR, DEST_DEV_RADIO, CMD_GETCFG, PARAM_CFG_RSSI),
    MSG_RECVR_RADIO_SET_RSSI = MAKE_E_MSG_ID(SRC_DEV_RECVR, DEST_DEV_RADIO, CMD_SETCFG, PARAM_CFG_RSSI),
    MSG_RECVR_RADIO_UNSET_RSSI = MAKE_E_MSG_ID(SRC_DEV_RECVR, DEST_DEV_RADIO, CMD_UNSETCFG, PARAM_CFG_RSSI),
    MSG_RADIO_WCEPCB_GET_UPTIME = MAKE_E_MSG_ID(SRC_DEV_RADIO, DEST_DEV_WCEPCB, CMD_GETCFG, PARAM_CFG_UPTIME),
    MSG_RADIO_WCEPCB_SET_UPTIME = MAKE_E_MSG_ID(SRC_DEV_RADIO, DEST_DEV_WCEPCB, CMD_SETCFG, PARAM_CFG_UPTIME),
    MSG_RADIO_WCEPCB_UNSET_UPTIME = MAKE_E_MSG_ID(SRC_DEV_RADIO, DEST_DEV_WCEPCB, CMD_UNSETCFG, PARAM_CFG_UPTIME),
    MSG_WCEPCB_RADIO_GET_UPTIME = MAKE_E_MSG_ID(SRC_DEV_WCEPCB, DEST_DEV_RADIO, CMD_GETCFG, PARAM_CFG_UPTIME),
    MSG_WCEPCB_RADIO_SET_UPTIME = MAKE_E_MSG_ID(SRC_DEV_WCEPCB, DEST_DEV_RADIO, CMD_SETCFG, PARAM_CFG_UPTIME),
    MSG_WCEPCB_RADIO_UNSET_UPTIME = MAKE_E_MSG_ID(SRC_DEV_WCEPCB, DEST_DEV_RADIO, CMD_UNSETCFG, PARAM_CFG_UPTIME),
    MSG_WCEPCB_RADIO_EXEC_IMAGE_READY = MAKE_E_MSG_ID(SRC_DEV_WCEPCB, DEST_DEV_RADIO, CMD_EXEC, PARAM_EXEC_IMAGE_READY),
    MSG_RADIO_RECVR_EXEC_IMAGE_READY = MAKE_E_MSG_ID(SRC_DEV_RADIO, DEST_DEV_RECVR, CMD_EXEC, PARAM_EXEC_IMAGE_READY),
    MSG_RADIO_WCEPCB_EXEC_STREAM_ON = MAKE_E_MSG_ID(SRC_DEV_RADIO, DEST_DEV_WCEPCB, CMD_EXEC, PARAM_EXEC_STREAM_ON),
    MSG_RADIO_WCEPCB_PING = MAKE_E_MSG_ID(SRC_DEV_RADIO, DEST_DEV_WCEPCB, CMD_NONE, PARAM_PING),
    MSG_WCEPCB_RADIO_PING = MAKE_E_MSG_ID(SRC_DEV_WCEPCB, DEST_DEV_RADIO, CMD_NONE, PARAM_PING),
} MSG_ID_T;

/* Internal messages are created dynamically using msg_create_internal() */


#define DEFINE_MSG_PAYLOAD_WITH_1_U32_ARG(_NAME_, _ARG0_)  \
struct  \
{   \
    uint32_t    _ARG0_;   \
}_NAME_

#define DEFINE_MSG_PAYLOAD_WITH_1_U8_1_U24_ARGS(_NAME_, _ARG0_, _ARG1_)  \
struct  \
{   \
    uint32_t    _ARG0_ : 8;   \
    uint32_t    _ARG1_ : 24;   \
}_NAME_

#define DEFINE_MSG_PAYLOAD_WITH_2_U8_1_U16_ARGS(_NAME_, _ARG0_, _ARG1_, _ARG2_)  \
struct  \
{   \
    uint8_t    _ARG0_;   \
    uint8_t    _ARG1_;   \
    uint16_t   _ARG2_;   \
}_NAME_

#define DEFINE_MSG_PAYLOAD_WITH_4_U8_ARGS(_NAME_, _ARG0_, _ARG1_, _ARG2_, _ARG3_)  \
struct  \
{   \
    uint8_t    _ARG0_;   \
    uint8_t    _ARG1_;   \
    uint8_t    _ARG2_;   \
    uint8_t    _ARG3_;   \
}_NAME_

#if defined(_MSC_VER)
#pragma pack(push, 1)
#define MSG_PACKED
#elif defined(__GNUC__)
#define MSG_PACKED __attribute__((packed))
#else
#define MSG_PACKED
#endif

#define DECLARE_ALL_STANDARD_WORD_SIZE_PAYLOADS(prefix) \
    bool prefix##_bool;         \
    int8_t prefix##_s8;         \
    int16_t prefix##_s16;       \
    int32_t prefix##_s32;       \
    uint8_t prefix##_u8;        \
    uint16_t prefix##_u16;      \
    uint32_t prefix##_u32;      \
    float prefix##_f32;         \
    void* prefix##_ptr;

typedef struct MSG_PACKED {
    uint8_t start_byte;
    uint8_t priority;
    union
    {
        uint32_t msg_id;
        struct {
            uint8_t src_dev : 2;
            uint8_t dest_dev : 4;
            uint8_t scope : 1;
            uint8_t origin: 1;
            uint8_t src_task : 4;
            uint8_t dest_task : 4;
            uint8_t cmd : 8;
            uint8_t param : 8;
        };
    };
    union
    {
        /* 4-byte generic mappings for 4-byte payload */
        bool val1_bool;
        int8_t val1_s8;
        int16_t val1_s16;
        int32_t val1_s32;
        uint8_t val1_u8;
        uint16_t val1_u16;
        uint32_t val1_u32;
        float val1_f32;
        /* max payload field size */
        uint8_t payload[4];
        /* custom payload fields */
        DEFINE_MSG_PAYLOAD_WITH_1_U8_1_U24_ARGS(shared_buf, index, size);
        DEFINE_MSG_PAYLOAD_WITH_2_U8_1_U16_ARGS(shared_bufs, in, out, _reserved1_);
    };
    uint16_t p2; /* additional limited payload field */
    int8_t ack;
    uint8_t type;
    uint8_t crc; /* reserved: for future use */
    uint8_t end_byte;
} MSG_T, *MSG_PTR;

#if defined(_MSC_VER)
#pragma pack(pop)
#endif

#undef MSG_PACKED

void msg_init(MSG_PTR msg);
void print_msg(MSG_PTR msg);
void print_msg_decoded(MSG_PTR msg);
uint8_t is_valid_msg(MSG_PTR msg);

/* Helper functions for dynamic internal message creation */
MSG_T msg_create_internal(uint8_t src_task, uint8_t dest_task, uint8_t cmd, uint8_t param);
MSG_T msg_create_internal_ex(uint8_t src_task, uint8_t dest_task, 
                              uint8_t cmd, uint8_t param,
                              uint8_t priority, uint8_t type);

#endif // MESSAGE_H
