#ifndef MESSAGE_H
#define MESSAGE_H

#include "stdint.h"
#include "stdbool.h"

#define MSG_START_BYTE 0xAA
#define MSG_END_BYTE   0x55

typedef enum MSG_PRIO {
    MSG_PRIO_LOW = 10U,
    MSG_PRIO_DEFAULT = 32U,
    MSG_PRIO_NORMAL = 64U,
    MSG_PRIO_ABOVE_NORMAL = 128U,
    MSG_PRIO_HIGH = 164U,
    MSG_PRIO_VERY_HIGH = 192U,
    MSG_PRIO_CRITICAL = 254U,
    MSG_PRIO_HIGHEST = 255U
} MSG_PRIO_T;

#define MSG_SRC_ID_NONE         0x00U
#define MSG_SRC_ID_WCEPCB       0x01U
#define MSG_SRC_ID_RADIO        0x02U
#define MSG_SRC_ID_RECVR        0x03U

#define MSG_DEST_ID_NONE        0x0U
#define MSG_DEST_ID_WCEPCB      (1 << 0)
#define MSG_DEST_ID_RADIO       (1 << 1)
#define MSG_DEST_ID_RECVR       (1 << 2)

#define MSG_ORIGIN_INTERNAL       0x0U
#define MSG_ORIGIN_EXTERNAL       0x1U

#define MSG_TYPE_FRAME_CHUNK        0x0U
#define MSG_TYPE_MEM_BLOCK          0x1U
#define MSG_TYPE_COMMAND            0x2U
#define MSG_TYPE_ERROR              0x3U

#define MSG_ACTION_CAPTURE_FRAME     0x01U
#define MSG_ACTION_COMPRESS_JPEG     0x02U
#define MSG_ACTION_TRANSMIT_FRAME    0x03U
#define MSG_ACTION_START_JPEG_RX     0x04U
#define MSG_ACTION_HANDSHAKE         0x05U

typedef enum {
    MSG_WCEPCB_DCMI_CAPTURE = (MSG_ORIGIN_INTERNAL << 7) | (MSG_TYPE_COMMAND << 5) | (MSG_ACTION_CAPTURE_FRAME), // 0x20
    MSG_WCEPCB_JPEG_COMPRESS = (MSG_ORIGIN_INTERNAL << 7) | (MSG_TYPE_COMMAND << 5) | (MSG_ACTION_COMPRESS_JPEG), // 0x22
    MSG_WCEPCB_FRAME_SPI_TX = (MSG_ORIGIN_INTERNAL << 7) | (MSG_TYPE_COMMAND << 5) | (MSG_ACTION_TRANSMIT_FRAME), // 0x23
    MSG_JPEG_FRAME_READY_1 = (MSG_SRC_ID_WCEPCB << 14) | (MSG_DEST_ID_RADIO << 10) | (MSG_ORIGIN_EXTERNAL << 7) | (MSG_TYPE_FRAME_CHUNK << 5) | (MSG_ACTION_START_JPEG_RX), // 0xC84
    MSG_JPEG_FRAME_READY_2 = (MSG_SRC_ID_RADIO << 14) | (MSG_DEST_ID_RECVR << 10) | (MSG_ORIGIN_EXTERNAL << 7) | (MSG_TYPE_FRAME_CHUNK << 5) | (MSG_ACTION_START_JPEG_RX), // 0x1284
    MSG_WCEPCB_RADIO_HANDSHAKE = (MSG_SRC_ID_WCEPCB << 14) | (MSG_DEST_ID_RADIO << 10) | (MSG_ORIGIN_EXTERNAL << 7) | (MSG_TYPE_COMMAND << 5) | (MSG_ACTION_HANDSHAKE), // 0x4105
    MSG_WCEPCB_RECVR_HANDSHAKE = (MSG_SRC_ID_WCEPCB << 14) | (MSG_DEST_ID_RECVR << 10) | (MSG_ORIGIN_EXTERNAL << 7) | (MSG_TYPE_COMMAND << 5) | (MSG_ACTION_HANDSHAKE), // 0x4305
    MSG_RADIO_RECVR_HANDSHAKE = (MSG_SRC_ID_RADIO << 14) | (MSG_DEST_ID_RECVR << 10) | (MSG_ORIGIN_EXTERNAL << 7) | (MSG_TYPE_COMMAND << 5) | (MSG_ACTION_HANDSHAKE), // 0x2205
    MSG_ID_MAX
} MSG_ID_T;


#define DEFINE_MSG_PAYLOAD_WITH_1_U32_ARG(_NAME_, _ARG0_)  \
struct  \
{   \
    uint32_t    _ARG0_;   \
}_NAME_

#define DEFINE_MSG_PAYLOAD_WITH_2_U8PTR_ARGS(_NAME_, _ARG0_, _ARG1_)  \
struct  \
{   \
    uint8_t     *_ARG0_;   \
    uint8_t     *_ARG1_;   \
}_NAME_

#define DEFINE_MSG_PAYLOAD_WITH_1_U8PTR_1_U32_ARGS(_NAME_, _ARG0_, _ARG1_)  \
struct  \
{   \
    uint8_t     *_ARG0_;   \
    uint32_t    _ARG1_;   \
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
        uint16_t msg_id;
        struct {
            uint8_t src_id : 2;
            uint8_t dest_id : 4;
            uint8_t reserved : 2;
            uint8_t origin: 1;
            uint8_t type: 2;
            uint8_t action : 5;
        };
    };
    union
    {
        /* 4-byte generic mappings for Word 1 */
        bool val1_bool;
        int8_t val1_s8;
        int16_t val1_s16;
        int32_t val1_s32;
        uint8_t val1_u8;
        uint16_t val1_u16;
        uint32_t val1_u32;
        float val1_f32;
        void* val1_ptr;
        /* 4-byte generic mappings for Word 2 */
        bool val2_bool;
        int8_t val2_s8;
        int16_t val2_s16;
        int32_t val2_s32;
        uint8_t val2_u8;
        uint16_t val2_u16;
        uint32_t val2_u32;
        float val2_f32;
        void* val2_ptr;
        /* max payload field size */
        uint8_t payload[8];
        /* custom payloads */
        DEFINE_MSG_PAYLOAD_WITH_1_U8PTR_1_U32_ARGS(buf, addr, size); /* Generic buffer address and size */
        DEFINE_MSG_PAYLOAD_WITH_2_U8PTR_ARGS(bufs, input, ouput); /* for JPEG compress */
    };
    int8_t ack;
    uint8_t ctx;
    uint8_t crc; /* reserved: for future use */
    uint8_t end_byte;
} MSG_T, *MSG_PTR;

#if defined(_MSC_VER)
#pragma pack(pop)
#endif

#undef MSG_PACKED

void msg_init(MSG_PTR msg);

#endif // MESSAGE_H
