#ifndef __CAM_CAPTURE_THREAD_H__
#define __CAM_CAPTURE_THREAD_H__

#include "stdint.h"

void capture_thread_entry(void* argument);
void notify_frame_rx(uint32_t frame_size);

#endif /* __CAM_CAPTURE_THREAD_H__ */
