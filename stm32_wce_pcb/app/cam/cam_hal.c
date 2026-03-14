#include "main.h"
#include "cam_hal.h"
#include "cmsis_os2.h"

#define SNAPSHOT_MODE

extern DCMI_HandleTypeDef hdcmi;
extern DMA_HandleTypeDef hdma_dcmi;
extern SPI_HandleTypeDef hspi2;

static uint8_t *last_captured_buffer = NULL;
static uint32_t capturing_size = 0U;
static osEventFlagsId_t dcmi_event_flags = NULL;
#define DCMI_FRAME_COMPLETE_FLAG 0x01

uint8_t g_frame_captured = 0;
volatile uint32_t dma_requested_words = 0U;
volatile uint32_t dma_bytes_copied = 0U;

void dcmi_init(void)
{
    if (dcmi_event_flags == NULL) {
        dcmi_event_flags = osEventFlagsNew(NULL);
    }
    
    hdcmi.Instance = DCMI;
    hdcmi.Init.SynchroMode = DCMI_SYNCHRO_HARDWARE;
    hdcmi.Init.PCKPolarity = DCMI_PCKPOLARITY_RISING;
    hdcmi.Init.VSPolarity = DCMI_VSPOLARITY_LOW;
    hdcmi.Init.HSPolarity = DCMI_HSPOLARITY_LOW;
    hdcmi.Init.CaptureRate = DCMI_CR_ALL_FRAME;
    hdcmi.Init.ExtendedDataMode = DCMI_EXTEND_DATA_8B;
    hdcmi.Init.JPEGMode = DCMI_JPEG_DISABLE;
    HAL_DCMI_DeInit(&hdcmi);
    HAL_DCMI_Init(&hdcmi);
    
    __HAL_DCMI_ENABLE_IT(&hdcmi, DCMI_IT_VSYNC | DCMI_IT_FRAME);
    __HAL_DCMI_ENABLE(&hdcmi);
    
    __HAL_DCMI_DISABLE_IT(&hdcmi, DCMI_IT_LINE | DCMI_IT_ERR | DCMI_IT_OVR);
    HAL_NVIC_SetPriority(DCMI_IRQn, 5, 0);  /* Priority 5 or higher to allow FreeRTOS API calls */
    HAL_NVIC_EnableIRQ(DCMI_IRQn);
}

void dcmi_dma_init(uint32_t mem0addr, uint32_t mem1addr, uint32_t memsize, uint32_t memblen, uint32_t meminc)
{
    __HAL_RCC_DMA1_CLK_ENABLE();
    __HAL_LINKDMA(&hdcmi, DMA_Handle, hdma_dcmi);
    __HAL_DMA_DISABLE_IT(&hdma_dcmi, DMA_IT_TC);

    hdma_dcmi.Instance = DMA1_Stream1;
    hdma_dcmi.Init.Request = DMA_REQUEST_DCMI;
    hdma_dcmi.Init.Direction = DMA_PERIPH_TO_MEMORY;
    hdma_dcmi.Init.PeriphInc = DMA_PINC_DISABLE;
    hdma_dcmi.Init.MemInc = meminc;
    hdma_dcmi.Init.PeriphDataAlignment = DMA_PDATAALIGN_WORD;
    hdma_dcmi.Init.MemDataAlignment = memblen;
    hdma_dcmi.Init.Mode = DMA_CIRCULAR;
    hdma_dcmi.Init.Priority = DMA_PRIORITY_HIGH;
    hdma_dcmi.Init.FIFOMode = DMA_FIFOMODE_ENABLE;
    hdma_dcmi.Init.FIFOThreshold = DMA_FIFO_THRESHOLD_HALFFULL;
    hdma_dcmi.Init.MemBurst = DMA_MBURST_SINGLE;
    hdma_dcmi.Init.PeriphBurst = DMA_PBURST_SINGLE;
    HAL_DMA_DeInit(&hdma_dcmi);
    HAL_DMA_Init(&hdma_dcmi);
    __HAL_UNLOCK(&hdma_dcmi);
    
    if (mem1addr == 0)
    {
        HAL_DMA_Start(&hdma_dcmi, (uint32_t)&DCMI->DR, mem0addr, memsize);
    }
    else
    {
        HAL_DMAEx_MultiBufferStart(&hdma_dcmi, (uint32_t)&DCMI->DR, mem0addr, mem1addr, memsize);
    }
    __HAL_DMA_ENABLE_IT(&hdma_dcmi, DMA_IT_TC);
    __HAL_DMA_ENABLE_IT(&hdma_dcmi, DMA_IT_HT);
    HAL_NVIC_SetPriority(DMA1_Stream1_IRQn, 2, 3);
    HAL_NVIC_EnableIRQ(DMA1_Stream1_IRQn);
}

void dcmi_start(void)
{
    __HAL_DMA_ENABLE(&hdma_dcmi);
    dma_requested_words = __HAL_DMA_GET_COUNTER(&hdma_dcmi);
#ifdef SNAPSHOT_MODE
    DCMI->CR |= DCMI_CR_CM; /* Comment for CONTINUOUS capture mode */
#endif
    DCMI->CR |= DCMI_CR_CAPTURE;
    g_frame_captured = 0;
    dma_bytes_copied = 0;
}

void dcmi_stop(void)
{ 
    DCMI->CR &= ~(DCMI_CR_CAPTURE);
    while (DCMI->CR & 0X01);
    __HAL_DMA_DISABLE(&hdma_dcmi);
}

void HAL_DCMI_VsyncEventCallback(DCMI_HandleTypeDef *hdcmi)
{
    __HAL_DCMI_CLEAR_FLAG(hdcmi, DCMI_FLAG_VSYNCRI);
    __HAL_DCMI_ENABLE_IT(hdcmi, DCMI_IT_VSYNC);
}

void HAL_DCMI_FrameEventCallback(DCMI_HandleTypeDef *hdcmi)
{
    __HAL_DCMI_CLEAR_FLAG(hdcmi, DCMI_FLAG_FRAMERI);
    dma_bytes_copied = (dma_requested_words - __HAL_DMA_GET_COUNTER(&hdma_dcmi)) * 4U;
    __HAL_DCMI_ENABLE_IT(hdcmi, DCMI_IT_FRAME);

    g_frame_captured = 1;
    if (dcmi_event_flags != NULL) {
        osEventFlagsSet(dcmi_event_flags, DCMI_FRAME_COMPLETE_FLAG);
    }
}

HAL_StatusTypeDef cam_capture_init(uint8_t *buf, uint32_t size)
{
    dcmi_dma_init((uint32_t)buf, 0, size / 4, DMA_MDATAALIGN_WORD, DMA_MINC_ENABLE);
    last_captured_buffer = buf;
    capturing_size = size;
    return HAL_OK;
}

HAL_StatusTypeDef cam_capture_yuv422_blocking(uint8_t *buf)
{
    HAL_StatusTypeDef status = HAL_OK;
    const int MAX_RETRIES = 5;
    const int RETRY_TIMEOUT_MS = 1000;

    if (buf != last_captured_buffer) {
        *((uint32_t *)0x40020034) = (uint32_t)buf;  /* Update DCMI DMA address register directly */
        last_captured_buffer = buf;
    }
    
    for (int i = 0; i < MAX_RETRIES; i++) {
        /* Clear flag */
        osEventFlagsClear(dcmi_event_flags, DCMI_FRAME_COMPLETE_FLAG);
        
        /* Start capture */
        dcmi_start();
        
        /* Wait for frame complete */
        uint32_t flags = osEventFlagsWait(dcmi_event_flags, DCMI_FRAME_COMPLETE_FLAG, osFlagsWaitAny, RETRY_TIMEOUT_MS);
        
        if (flags & DCMI_FRAME_COMPLETE_FLAG) {
            /* Success */
            status = HAL_OK;
            dcmi_stop();
            return status;
        }
        
        /* Timeout occurred, disarm and re-arm for next retry */
        dcmi_stop();
    }
    
    /* All retries failed */
    status = HAL_TIMEOUT;
    return status;
}
