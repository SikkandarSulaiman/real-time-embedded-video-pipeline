#include "message.h"
#include "stddef.h"
#include "stdio.h"
#include "string.h"
#include "inttypes.h"

#ifdef STM32H743xx
#include "serial_log.h"
#define printf uprintf
#endif

void msg_init(MSG_PTR msg)
{
    if (msg == NULL) {
        return;
    }

    msg->start_byte = MSG_START_BYTE;
    msg->end_byte = MSG_END_BYTE;
    msg->crc = 0;
    msg->priority = PRIO_DEFAULT;
    msg->msg_id = 0;
    msg->val1_u32 = 0;
    msg->p2 = 0;
    msg->ack = 0; /* Neutral ACK by default */
    msg->type = 0;
}

void print_msg(MSG_PTR msg)
{
    if (msg == NULL) {
        return;
    }

    const uint8_t *raw = (const uint8_t *)msg;
    printf("MSG_T bytes:");
    for (size_t i = 0; i < sizeof(MSG_T); i++) {
        printf(" %02X", raw[i]);
    }
    printf("\n");
}

static const char* msg_dev_name(uint8_t dev) {
    switch (dev) {
        case SRC_DEV_WCEPCB:
            return "WCEPCB";
        case SRC_DEV_RADIO:
            return "RADIO";
        case SRC_DEV_RECVR:
            return "RECVR";
        default:
            return "UNKNOWN";
    }
}

static void msg_dest_mask_to_str(uint8_t mask, char *buf, size_t len) {
    buf[0] = '\0';
    if (mask & DEST_DEV_WCEPCB) {
        strncat(buf, "WCEPCB", len - strlen(buf) - 1);
    }
    if (mask & DEST_DEV_RADIO) {
        if (buf[0] != '\0') strncat(buf, "|", len - strlen(buf) - 1);
        strncat(buf, "RADIO", len - strlen(buf) - 1);
    }
    if (mask & DEST_DEV_RECVR) {
        if (buf[0] != '\0') strncat(buf, "|", len - strlen(buf) - 1);
        strncat(buf, "RECVR", len - strlen(buf) - 1);
    }
    if (buf[0] == '\0') {
        snprintf(buf, len, "NONE");
    }
}

static const char* msg_task_name(uint8_t task) {
    switch (task) {
        case TASK_NONE:
            return "NONE";
        case TASK_MAIN:
            return "MAIN";
        case TASK_IMAGE_FLOW_COORD:
            return "IFC";
        case TASK_CONTROL_FLOW_COORD:
            return "CFC";
        case TASK_SPI_CHANNEL:
            return "SPI_CH";
        case TASK_TCP_CHANNEL:
            return "TCP_CH";
        case TASK_UDP_CHANNEL:
            return "UDP_CH";
        case TASK_BLE_CHANNEL:
            return "BLE_CH";
        case TASK_DCMI_CAPTURE:
            return "DCMI";
        case TASK_JPEG_CONVERT:
            return "JPEG";
        default:
            return "UNKNOWN";
    }
}

static const char* msg_cmd_name(uint8_t cmd) {
    switch (cmd) {
        case CMD_INIT:
            return "INIT";
        case CMD_START:
            return "START";
        case CMD_STOP:
            return "STOP";
        case CMD_GETCFG:
            return "GETCFG";
        case CMD_SETCFG:
            return "SETCFG";
        case CMD_UNSETCFG:
            return "UNSETCFG";
        case CMD_EXEC:
            return "EXEC";
        default:
            return "UNKNOWN";
    }
}

static const char* msg_param_name(uint8_t param) {
    switch (param) {
        case PARAM_NONE:
            return "NONE";
        case PARAM_CFG_RSSI:
            return "CFG_RSSI";
        case PARAM_CFG_UPTIME:
            return "CFG_UPTIME";
        case PARAM_EXEC_IMAGE_READY:
            return "IMAGE_READY";
        case PARAM_EXEC_HANDSHAKE:
            return "HANDSHAKE";
        case PARAM_EXEC_DCMI_CAPTURE:
            return "DCMI_CAPTURE";
        case PARAM_EXEC_JPEG_COMPRESS:
            return "JPEG_COMPRESS";
        case PARAM_EXEC_FRAME_PASS:
            return "FRAME_PASS";
        case PARAM_EXEC_OPEN:
            return "OPEN";
        case PARAM_EXEC_CLOSE:
            return "CLOSE";
        case PARAM_EXEC_SEND:
            return "SEND";
        case PARAM_EXEC_RECV:
            return "RECV";
        default:
            return "UNKNOWN";
    }
}

static const char* msg_scope_name(uint8_t scope) {
    switch (scope) {
        case SCOPE_PRIVATE:
            return "PRIVATE";
        case SCOPE_SHARED:
            return "SHARED";
        default:
            return "UNKNOWN";
    }
}

static const char* msg_origin_name(uint8_t origin) {
    return (origin == ORIGIN_EXTERNAL) ? "EXTERNAL" : "INTERNAL";
}

static const char* msg_type_name(uint8_t type) {
    switch (type) {
        case TYPE_CONTROL_FLOW:
            return "CONTROL_FLOW";
        case TYPE_CONTENT_DELIVERY:
            return "CONTENT_DELIVERY";
        case TYPE_CONTENT_REQUEST:
            return "CONTENT_REQUEST";
        case TYPE_ERROR:
            return "ERROR";
        default:
            return "UNKNOWN";
    }
}

void print_msg_decoded(MSG_PTR msg)
{
    if (msg == NULL) {
        return;
    }

    char dest_buf[32];
    msg_dest_mask_to_str(msg->dest_dev, dest_buf, sizeof(dest_buf));

    printf("MSG_T { id=0x%08"PRIX32" src_dev=%s(%u) dest_dev=%s(0x%X) scope=%s origin=%s "
           "src_task=%s(%u) dest_task=%s(%u) cmd=%s(0x%02X) param=%s(0x%02X) "
           "type=%s(%u) prio=%u ack=%d val1=0x%08"PRIX32" p2=%u start=0x%02X end=0x%02X }\n",
           msg->msg_id,
           msg_dev_name(msg->src_dev), msg->src_dev,
           dest_buf, msg->dest_dev,
           msg_scope_name(msg->scope),
           msg_origin_name(msg->origin),
           msg_task_name(msg->src_task), msg->src_task,
           msg_task_name(msg->dest_task), msg->dest_task,
           msg_cmd_name(msg->cmd), msg->cmd,
           msg_param_name(msg->param), msg->param,
           msg_type_name(msg->type), msg->type,
           msg->priority,
           msg->ack,
           msg->val1_u32,
           msg->p2,
           msg->start_byte,
           msg->end_byte);
}

MSG_T msg_create_internal(uint8_t src_task, uint8_t dest_task, uint8_t cmd, uint8_t param) {
    return msg_create_internal_ex(src_task, dest_task, cmd, param, PRIO_NORMAL, TYPE_CONTROL_FLOW);
}

MSG_T msg_create_internal_ex(uint8_t src_task, uint8_t dest_task, 
                              uint8_t cmd, uint8_t param,
                              uint8_t priority, uint8_t type) {
    MSG_T msg = {0};
    msg.start_byte = MSG_START_BYTE;
    msg.priority = priority;
    msg.msg_id = MAKE_I_MSG_ID(SRC_DEV_RADIO, src_task, dest_task, cmd, param);
    msg.scope = SCOPE_PRIVATE;
    msg.ack = 0;
    msg.type = type;
    msg.end_byte = MSG_END_BYTE;
    return msg;
}

uint8_t is_valid_msg(MSG_PTR msg) {
    if (msg == NULL) {
        return 0;
    }
    return (msg->start_byte == MSG_START_BYTE) && (msg->end_byte == MSG_END_BYTE);
}
