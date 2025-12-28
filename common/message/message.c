#include "message.h"
#include "stddef.h"

void msg_init(MSG_PTR msg)
{
    if (msg == NULL) {
        return;
    }

    msg->start_byte = MSG_START_BYTE;
    msg->end_byte = MSG_END_BYTE;
    msg->crc = 0;
    msg->priority = MSG_PRIO_DEFAULT;
    msg->msg_id = MSG_ID_MAX;
    msg->val1_u32 = 0;
    msg->val2_u32 = 0;
    msg->ack = 0; /* Neutral ACK by default */
    msg->ctx = 0xFF;
}
