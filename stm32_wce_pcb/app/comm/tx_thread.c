#include "master_thread.h"
#include "serial_log.h"
#include "cam_hal.h"
#include "utils.h"
#include <stdint.h>

/* SPI_TX_MODE: 0 - Blocking Mode, 1 - DMA Mode */
#define SPI_TX_MODE 1
#define SPI_TX_COMPLETE_FLAG  0x01U

extern volatile uint8_t *current_tx_buf;
extern volatile uint32_t current_tx_size;
extern SPI_HandleTypeDef hspi2;

static osEventFlagsId_t g_spi_tx_event_flags = NULL;

static void spi_tx_dma_cache_sync(const void *addr, uint32_t size)
{
#if defined(__DCACHE_PRESENT) && (__DCACHE_PRESENT == 1U)
    if ((addr == NULL) || (size == 0U)) {
        return;
    }

    const uintptr_t cache_line = 32U;
    uintptr_t start = ((uintptr_t)addr) & ~(cache_line - 1U);
    uintptr_t end = (((uintptr_t)addr + (uintptr_t)size) + (cache_line - 1U)) & ~(cache_line - 1U);

    SCB_CleanDCache_by_Addr((uint32_t *)start, (int32_t)(end - start));
    __DSB();
    __ISB();
#else
    (void)addr;
    (void)size;
#endif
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
    uint32_t total_size = Size + FRAME_HEADER_SIZE;
    
    pData[0] = (Size >> 16) & 0xFF;
    pData[1] = (Size >> 8) & 0xFF;
    pData[2] = Size & 0xFF;

    spi_tx_dma_cache_sync(pData, total_size);
    __DSB();
    __DMB();
    
    delay_us(10);
    SPI_SIGNAL_PIN_LOW();
    ret = HAL_SPI_Transmit_Wrapper(hspi, pData, total_size, HAL_MAX_DELAY);

    /* READY is released (set HIGH) from the SPI DMA TX complete callback to
     * avoid being delayed by thread scheduling. One DMA transfer covers both
     * the 3-byte frame header and the JPEG payload.
     */
    
    return ret;
}
 

void HAL_SPI_TxCpltCallback(SPI_HandleTypeDef *hspi)
{
    if (hspi->Instance == SPI2 && g_spi_tx_event_flags != NULL) {
        /* Deassert READY immediately on payload completion (ISR context). */
        SPI_SIGNAL_PIN_HIGH();
        osEventFlagsSet(g_spi_tx_event_flags, SPI_TX_COMPLETE_FLAG);
    }
}

void HAL_SPI_ErrorCallback(SPI_HandleTypeDef *hspi)
{
    if (hspi->Instance == SPI2) {
        /* Avoid leaving READY stuck LOW on errors/aborts. */
        SPI_SIGNAL_PIN_HIGH();
        if (g_spi_tx_event_flags != NULL) {
            osEventFlagsSet(g_spi_tx_event_flags, SPI_TX_COMPLETE_FLAG);
        }
    }
}

void TxThread(void *argument)
{
    uint32_t start_time = 0;
    uprintf("%s:%d, TX Thread Started\r\n", __FILE__, __LINE__);

    g_spi_tx_event_flags = osEventFlagsNew(NULL);

    while (1) {
        osEventFlagsWait(master_event_flags, EVT_TX_START, osFlagsWaitAny, osWaitForever);
        start_time = HAL_GetTick();

        /* Snapshot volatile variables to local NON-volatile copies */
        uint8_t *tx_buf_local = (uint8_t *)current_tx_buf;
        uint32_t tx_size_local = current_tx_size;

        if (tx_buf_local != NULL && tx_size_local > 0) {
#if 1
            if (tx_spi_wrapper(&hspi2, tx_buf_local, tx_size_local) == HAL_OK) {
                // uprintf("%s:%d, TX: Success, size: %lu\r\n", __FILE__, __LINE__, tx_size_local);
            } else {
                uprintf("%s:%d, TX: Failed\r\n", __FILE__, __LINE__);
            }
#else
            osDelay(17);  // Simulate SPI transmission delay for testing
#endif
        }

        uprintf("   [TX] %lums\r\n", HAL_GetTick() - start_time);
        osEventFlagsSet(master_event_flags, EVT_TX_DONE);
    }
}
