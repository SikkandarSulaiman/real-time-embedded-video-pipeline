#ifndef __FRAME_TX_THREAD_H__
#define __FRAME_TX_THREAD_H__

#include "main.h"
#include "message.h"

void tx_thread_entry(void* argument);
void request_frame_tx(uint8_t *addr, uint32_t size);
void wait_for_tx_complete(void);
void route_msg(MSG_PTR msg);

#endif /* __FRAME_TX_THREAD_H__ */
