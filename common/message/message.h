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

typedef enum {
    MSG_STM32_DCMI_CAPTURE,
    MSG_STM32_JPEG_COMPRESS,
    MSG_STM32_FRAME_SPI_TX,
    MSG_ID_MAX
} MSG_ID_T;

#define DEFINE_MSG_PAYLOAD_WITH_1_U32_ARG(_NAME_, _ARG0_)  \
struct  \
{   \
    uint32_t    _ARG0_;   \
}_NAME_

#define DEFINE_MSG_PAYLOAD_WITH_2_U16_ARGS(_NAME_, _ARG0_, _ARG1_)  \
struct  \
{   \
    uint16_t     _ARG0_;   \
    uint16_t     _ARG1_;   \
}_NAME_

#define DEFINE_MSG_PAYLOAD_WITH_4_U8_ARGS(_NAME_, _ARG0_, _ARG1_, _ARG2_, _ARG3_)  \
struct  \
{   \
    uint8_t     _ARG0_;   \
    uint8_t     _ARG1_;   \
    uint8_t     _ARG2_;   \
    uint8_t     _ARG3_;   \
}_NAME_

#define DEFINE_MSG_PAYLOAD_WITH_1_U8_1_U16_1_U8_ARG(_NAME_, _ARG0_, _ARG1_, _ARG2_)  \
struct  \
{   \
    uint8_t     _ARG0_;   \
    uint16_t    _ARG1_;   \
    uint8_t    _ARG2_;   \
}_NAME_

#define DEFINE_MSG_PAYLOAD_WITH_2_U8_1_U16_ARG(_NAME_, _ARG0_, _ARG1_,_ARG2_)  \
struct  \
{   \
    uint8_t     _ARG0_;   \
    uint8_t     _ARG1_;   \
    uint16_t    _ARG2_;   \
}_NAME_

#define DEFINE_MSG_PAYLOAD_WITH_1_U16_2_U8_ARGS(_NAME_, _ARG0_, _ARG1_,_ARG2_)  \
struct  \
{   \
    uint16_t     _ARG0_;   \
    uint8_t      _ARG1_;   \
    uint8_t      _ARG2_;   \
}_NAME_

#if defined(_MSC_VER)
#pragma pack(push, 1)
#define MSG_PACKED
#elif defined(__GNUC__)
#define MSG_PACKED __attribute__((packed))
#else
#define MSG_PACKED
#endif

typedef struct MSG_PACKED {
    uint8_t start_byte;
    uint8_t priority;
    union
    {
        uint16_t msg_id;
        struct {
            uint8_t src_id : 3;
            uint8_t dest_id : 3;
            uint8_t reserved : 2;
            uint8_t type: 4;
            uint8_t action : 4;
        };
    };
    union
    {
        bool val_bool;
        int8_t val_s8;
        int16_t val_s16;
        int32_t val_s32;
        uint8_t val_u8;
        uint16_t val_u16;
        uint32_t val_u32;
        float val_f32;
        uint8_t payload[4];
        void* val_ptr;
        DEFINE_MSG_PAYLOAD_WITH_4_U8_ARGS(buf_index, _unused0_, _unused1_, available, val);
    };
    uint32_t aux_payload;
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
