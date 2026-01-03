#include "master_thread.h"
#include "serial_log.h"
#include "cam_hal.h"
#include "utils.h"
#include "message.h"
#include "cache_utils.h"

/* SPI_TX_MODE: 0 - Blocking Mode, 1 - DMA Mode */
#define SPI_TX_MODE             1
#define SPI_TX_COMPLETE_FLAG    0x01U
#define SPI_CHUNK_WAIT_TIME_US  20U

#define USE_CONTROL_FRAME_TX

extern SPI_HandleTypeDef hspi2;

static osEventFlagsId_t g_spi_tx_event_flags = NULL;

static HAL_StatusTypeDef HAL_SPI_Transmit_Wrapper(SPI_HandleTypeDef *hspi, const uint8_t *pData, uint16_t Size, uint32_t Timeout)
{
#if SPI_TX_MODE == 1
    HAL_StatusTypeDef ret;
    uint32_t flags;
    
    osEventFlagsClear(g_spi_tx_event_flags, SPI_TX_COMPLETE_FLAG);
    
    ret = HAL_SPI_Transmit_DMA(hspi, (uint8_t *)pData, Size);
    if (ret != HAL_OK)
    {
        uprintf("%s:%d, SPI DMA start failed: %d\r\n", __FILE__, __LINE__, ret);
        return ret;
    }
    
    flags = osEventFlagsWait(g_spi_tx_event_flags, SPI_TX_COMPLETE_FLAG, osFlagsWaitAny, Timeout);
    
    if ((flags & osFlagsError) || !(flags & SPI_TX_COMPLETE_FLAG))
    {
        uprintf("%s:%d, SPI TX timeout\r\n", __FILE__, __LINE__);
        HAL_SPI_DMAStop(hspi);
        return HAL_TIMEOUT;
    }
    
    return HAL_OK;
#else
    return HAL_SPI_Transmit(hspi, (uint8_t *)pData, Size, Timeout);
#endif
}

static HAL_StatusTypeDef tx_spi_wrapper(SPI_HandleTypeDef *hspi, uint8_t *pData, uint32_t Size)
{
    HAL_StatusTypeDef ret = HAL_OK;
    uint8_t frame_size[3] = {0};
    uint32_t offset = 0U, chunk_size = (4*1024U);
    uint8_t msg[16] = {0xAA, 0x40, 0x09, 0x00, 0x04, 0x02, 0x00, 0x4C, 0x00, 0x00, 0x00, 0x10, 0x00, 0x01, 0x00, 0x55};

#ifndef USE_CONTROL_FRAME_TX
    frame_size[0] = (Size >> 16) & 0xFF;
    frame_size[1] = (Size >> 8) & 0xFF;
    frame_size[2] = Size & 0xFF;
#else
    msg[8] = (Size >> 16) & 0xFF;
    msg[7] = (Size >> 8) & 0xFF;
    msg[6] = Size & 0xFF;
#endif

    delay_us(SPI_CHUNK_WAIT_TIME_US);
    SPI_SIGNAL_PIN_LOW();
#ifndef USE_CONTROL_FRAME_TX
    ret = HAL_SPI_Transmit(hspi, frame_size, 3, HAL_MAX_DELAY);
#else
    ret = HAL_SPI_Transmit(hspi, msg, 16, HAL_MAX_DELAY);
#endif
    SPI_SIGNAL_PIN_HIGH();

#ifdef USE_CONTROL_FRAME_TX
    uprintf("%s:%d, TX Message: ", __FILE__, __LINE__);
    for (uint8_t i = 0; i < 16; i++) {
        uprintf("%02X ", msg[i]);
    }
    uprintf("\r\n");
#endif

    while (offset < Size)
    {
        if ((Size - offset) < chunk_size)
        {
            chunk_size = Size - offset;
        }
        delay_us(SPI_CHUNK_WAIT_TIME_US);
        SPI_SIGNAL_PIN_LOW();
        ret = HAL_SPI_Transmit_Wrapper(hspi, pData + offset, chunk_size, HAL_MAX_DELAY);
        SPI_SIGNAL_PIN_HIGH();
        offset += chunk_size;
    } 
    
    return ret;
}

void HAL_SPI_TxCpltCallback(SPI_HandleTypeDef *hspi)
{
    if (hspi->Instance == SPI2 && g_spi_tx_event_flags != NULL) {
        osEventFlagsSet(g_spi_tx_event_flags, SPI_TX_COMPLETE_FLAG);
    }
}

void TxThread(void *argument)
{
    uint32_t start_time = 0;
    uint32_t tx_size = 0;
    uint8_t *tx_buffer = NULL;
    uprintf("%s:%d, TX Thread Started\r\n", __FILE__, __LINE__);

    g_spi_tx_event_flags = osEventFlagsNew(NULL);

    while (1) {
        MSG_T msg;
        if (osMessageQueueGet(tx_msg_queue, &msg, NULL, osWaitForever) != osOK) {
            continue;
        }
        start_time = HAL_GetTick();

        tx_buffer = msg.buf.addr;
        tx_size = msg.buf.size;

        if (tx_buffer == NULL) {
            uprintf("%s:%d, TX: Invalid buffer address\r\n", __FILE__, __LINE__);
            msg.ack = -1; /* indicate failure */
            osMessageQueuePut(master_msg_queue, &msg, 0, osWaitForever);
            continue;
        }
        
        if (tx_size == 0 || tx_size > JPEG_BUFFER_SIZE) {
            uprintf("%s:%d, TX: Invalid buffer size %d skipping\r\n", __FILE__, __LINE__, tx_size);
            msg.ack = -1; /* indicate failure */
            osMessageQueuePut(master_msg_queue, &msg, 0, osWaitForever);
            continue;
        }

        /* Ensure DMA sees the latest JPEG payload (MDMA output lives in cacheable SRAM) */
        cache_dcache_clean_range(tx_buffer, tx_size);
        /* Memory barriers keep ordering predictable when multiple DMA engines are active */
        __DSB();  // Ensure all previous memory writes complete
        __DMB();  // Ensure memory access ordering
        
#if 1
        if (HAL_OK != tx_spi_wrapper(&hspi2, tx_buffer, tx_size)) {
            uprintf("%s:%d, TX: Failed\r\n", __FILE__, __LINE__);
            msg.ack = -1; /* indicate failure */
            osMessageQueuePut(master_msg_queue, &msg, 0, osWaitForever);
            continue;
        }
#else
        osDelay(11);  // Simulate SPI transmission delay for testing
#endif

        uprintf("   [TX] %lums\r\n", HAL_GetTick() - start_time);
        osMessageQueuePut(master_msg_queue, &msg, 0, osWaitForever);
    }
}
