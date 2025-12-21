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
static uint8_t out_buf[256] = {0};

uint16_t fill_out_buffer_newline(char *out_str, ...)
{
	int len;
	va_list args;
	
    /* Simple thread safety: use a local buffer instead of static out_buf */
    uint8_t local_buf[256];

	va_start(args, out_str);
	len = vsnprintf((char *)local_buf, sizeof(local_buf) - 3, out_str, args);
	va_end(args);
	
    if (len < 0) return 0;
    if (len > sizeof(local_buf) - 3) len = sizeof(local_buf) - 3;

	local_buf[len] = '\r';
	local_buf[len + 1] = '\n';
	local_buf[len + 2] = '\0';
	
	#if defined(CDC_ENABLED)
	return USB_TX(local_buf, (uint16_t)(len+2));
	#endif
	
	#if defined(SERIAL_ENABLED)
	HAL_UART_Transmit(&huart1, (uint8_t *)local_buf, len+2, 10);
	return len+2;
	#endif
}

uint16_t fill_out_buffer(char *out_str, ...)
{
	int len;
	va_list args;
    uint8_t local_buf[256];
	
	va_start(args, out_str);
	len = vsnprintf((char *)local_buf, sizeof(local_buf), out_str, args);
	va_end(args);
	
    if (len < 0) return 0;
    if (len > sizeof(local_buf)) len = sizeof(local_buf);

	#if defined(CDC_ENABLED)
	return USB_TX(local_buf, (uint16_t)len);
	#endif
	
	#if defined(SERIAL_ENABLED)
	HAL_UART_Transmit(&huart1, (uint8_t *)local_buf, len, 10);
	return len;
	#endif
}

#if defined(CDC_ENABLED)
uint8_t USB_TX(uint8_t* Buf, uint16_t Len)
{
	uint8_t ret = 0;
    uint32_t timeout = 1000; // Simple timeout
	
    /* Wait if USB is busy, but don't hang forever */
	while (CDC_Transmit_FS(Buf, Len) == USBD_BUSY && timeout > 0) {
        timeout--;
    }
	
	return ret;
}
#endif

#endif

