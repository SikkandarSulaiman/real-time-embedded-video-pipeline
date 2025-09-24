#include "stdio.h"
#include "stdarg.h"
#include "string.h"

#include "serial_log.h"

#if defined(CDC_ENABLED)
#include "usbd_cdc_if.h"
static uint8_t USB_TX(uint8_t* Buf, uint16_t Len);
#endif

#if defined(SERIAL_ENABLED)
#include "usart.h"
#endif

#ifdef UPRINT_ENABLED
static uint8_t out_buf[64] = {0};

uint16_t fill_out_buffer_newline(char *out_str, ...)
{
	int len;
	va_list args;
	
	va_start(args, out_str);
	len = vsnprintf((char *)out_buf, sizeof(out_buf), out_str, args);
	va_end(args);
	
	out_buf[len] = '\r';
	out_buf[len + 1] = '\n';
	out_buf[len + 2] = '\0';
	
	#if defined(CDC_ENABLED)
	return USB_TX(out_buf, (uint16_t)(len+2));
	#endif
	
	#if defined(SERIAL_ENABLED)
	HAL_UART_Transmit(&huart1, (uint8_t *)out_buf, len+2, 10);
	return len+2;
	#endif
}

uint16_t fill_out_buffer(char *out_str, ...)
{
	int len;
	va_list args;
	
	va_start(args, out_str);
	len = vsnprintf((char *)out_buf, sizeof(out_buf), out_str, args);
	va_end(args);
	
	#if defined(CDC_ENABLED)
	return USB_TX(out_buf, (uint16_t)len);
	#endif
	
	#if defined(SERIAL_ENABLED)
	HAL_UART_Transmit(&huart1, (uint8_t *)out_buf, len, 10);
	return len;
	#endif
}

#if defined(CDC_ENABLED)
uint8_t USB_TX(uint8_t* Buf, uint16_t Len)
{
	uint8_t ret = 0;
	
	ret = CDC_Transmit_FS(Buf, Len);
	
	return ret;
}
#endif

#endif

