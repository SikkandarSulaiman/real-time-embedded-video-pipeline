#ifndef SPI_CHANNEL_H
#define SPI_CHANNEL_H

#include "main.h"
#include "message.h"

void SpiChannelThread(void *argument);
void tx_thread_entry(void* argument);
void request_frame_tx(uint8_t *addr, uint32_t size);
void wait_for_tx_complete(void);
void route_msg(MSG_PTR msg);

#endif /* SPI_CHANNEL_H */
