#include "master_thread.h"
#include "serial_log.h"
#include "cam_hal.h"
#include "utils.h"
#include "message.h"

/* SPI_TX_MODE: 0 - Blocking Mode, 1 - DMA Mode */
#define SPI_TX_MODE 1
#define SPI_TX_COMPLETE_FLAG  0x01U

extern SPI_HandleTypeDef hspi2;

static osEventFlagsId_t g_spi_tx_event_flags = NULL;
static inline void dcache_clean_range(const void *addr, uint32_t size)
{
    const uint32_t cache_line = 32U;
    uint32_t start = ((uint32_t)addr) & ~(cache_line - 1U);
    uint32_t end = ((uint32_t)addr + size + cache_line - 1U) & ~(cache_line - 1U);

    if (size > 0U) {
        SCB_CleanDCache_by_Addr((uint32_t *)start, end - start);
    }
}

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
    
    frame_size[0] = (Size >> 16) & 0xFF;
    frame_size[1] = (Size >> 8) & 0xFF;
    frame_size[2] = Size & 0xFF;
    
    delay_us(10);
    SPI_SIGNAL_PIN_LOW();
    ret = HAL_SPI_Transmit(hspi, frame_size, 3, HAL_MAX_DELAY);
    SPI_SIGNAL_PIN_HIGH();
    
    while (offset < Size)
    {
        if ((Size - offset) < chunk_size)
        {
            chunk_size = Size - offset;
        }
        delay_us(100);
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
    uprintf("%s:%d, TX Thread Started\r\n", __FILE__, __LINE__);

    g_spi_tx_event_flags = osEventFlagsNew(NULL);

    while (1) {
        MSG_T msg;
        if (osMessageQueueGet(tx_msg_queue, &msg, NULL, osWaitForever) != osOK) {
            continue;
        }
        start_time = HAL_GetTick();

        if (msg.val_u32 != 0 && msg.aux_payload > 0 && msg.aux_payload <= JPEG_BUFFER_SIZE) {
            /* Ensure DMA sees the latest JPEG payload (MDMA output lives in cacheable SRAM) */
            dcache_clean_range((uint8_t *)msg.val_u32, msg.aux_payload);
            /* Memory barriers keep ordering predictable when multiple DMA engines are active */
            __DSB();  // Ensure all previous memory writes complete
            __DMB();  // Ensure memory access ordering
            
#if 1
            if (tx_spi_wrapper(&hspi2, (uint8_t *)msg.val_u32, msg.aux_payload) == HAL_OK) {
                // uprintf("%s:%d, TX: Success, size: %lu\r\n", __FILE__, __LINE__, msg.aux_payload);
            } else {
                uprintf("%s:%d, TX: Failed\r\n", __FILE__, __LINE__);
            }
#else
            osDelay(11);  // Simulate SPI transmission delay for testing
#endif
        } else if (msg.aux_payload > JPEG_BUFFER_SIZE) {
            uprintf("%s:%d, TX: size too large (%lu), skipping\r\n", __FILE__, __LINE__, msg.aux_payload);
        }

        uprintf("   [TX] %lums\r\n", HAL_GetTick() - start_time);
        osMessageQueuePut(master_msg_queue, &msg, 0, osWaitForever);
    }
}
