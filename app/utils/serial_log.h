#ifndef INC_SERIAL_LOG_H_
#define INC_SERIAL_LOG_H_

#include "stdint.h"

#define CDC_ENABLED
// #define SERIAL_ENABLED

#if defined(CDC_ENABLED) || defined(SERIAL_ENABLED)
#define UPRINT_ENABLED
#endif

#ifdef UPRINT_ENABLED
extern uint16_t fill_out_buffer_newline(char *out_str, ...);
extern uint16_t fill_out_buffer(char *out_str, ...);
#define uprintf					fill_out_buffer
#define uprintfln 				fill_out_buffer_newline
#else
#define uprintf 				(void)
#define uprintfln				(void)
#endif

#endif /* INC_SERIAL_LOG_H_ */
