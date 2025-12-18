/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * File Name          : jpeg_encoder.c
  * Description        : JPEG encoding functionality for YUV422 image data
  ******************************************************************************
  */
/* USER CODE END Header */

#include "jpeg_encoder.h"
#include "jpeg.h"
#include "cmsis_os2.h"

/* Private definitions */
#define IMAGE_WIDTH             320U
#define IMAGE_HEIGHT            240U
#define JPEG_MCU_BYTES          256U
#define JPEG_MCU_PER_ROW        (IMAGE_WIDTH / 16U)
#define JPEG_MCU_ROWS           (IMAGE_HEIGHT / 8U)
#define JPEG_MCU_TOTAL          (JPEG_MCU_PER_ROW * JPEG_MCU_ROWS)
#define JPEG_MCU_CHUNK_COUNT    (JPEG_MCU_PER_ROW)
#define JPEG_MCU_CHUNK_SIZE     (JPEG_MCU_CHUNK_COUNT * JPEG_MCU_BYTES)
#define JPEG_QUALITY            95U
#define JPEG_ENCODE_TIMEOUT_MS  5000U
#define JPEG_ENCODE_EVENT_FLAG  0x01U  /* Event flag for encoding completion */

/* Private variables */
static uint8_t *src_in_progress = NULL;
static uint8_t g_ycbcrMcuBuffer[JPEG_MCU_CHUNK_SIZE];
static uint32_t g_nextMcuIndex = 0;
static uint32_t g_jpegEncodedSize = 0;
static osEventFlagsId_t g_jpeg_event_flags = NULL;

/**
  * @brief  Fill MCU chunk with YUV422 data
  * @param  src: Source YUV422 image buffer
  * @param  dst: Destination buffer
  * @param  maxMcu: Maximum number of MCUs to write
  * @retval Number of bytes written
  */
static uint32_t FillMcuChunk(uint8_t *src, uint8_t *dst, uint32_t maxMcu)
{
  const uint32_t stride = IMAGE_WIDTH * 2U;
  uint32_t mcusWritten = 0;

  if (!src || !dst || maxMcu == 0U)
  {
    return 0U;
  }

  while ((mcusWritten < maxMcu) && (g_nextMcuIndex < JPEG_MCU_TOTAL))
  {
    const uint32_t mcuIdx = g_nextMcuIndex++;
    const uint32_t blockY = mcuIdx / JPEG_MCU_PER_ROW;
    const uint32_t blockX = mcuIdx - (blockY * JPEG_MCU_PER_ROW);
    uint8_t *mcu = dst + (mcusWritten * JPEG_MCU_BYTES);

    for (uint32_t row = 0; row < 8U; ++row)
    {
      const uint8_t *rowPtr = src + ((blockY * 8U + row) * stride);
      const uint32_t pixelBase = blockX * 16U;

      /* Two 8x8 luma blocks */
      for (uint32_t col = 0; col < 8U; ++col)
      {
        mcu[row * 8U + col] = rowPtr[2U * (pixelBase + col)];
        mcu[64U + row * 8U + col] = rowPtr[2U * (pixelBase + 8U + col)];
      }

      /* Shared chroma samples for the 16x8 area */
      for (uint32_t col = 0; col < 8U; ++col)
      {
        const uint32_t pairIndex = blockX * 8U + col;
        mcu[128U + row * 8U + col] = rowPtr[4U * pairIndex + 1U]; /* Cb */
        mcu[192U + row * 8U + col] = rowPtr[4U * pairIndex + 3U]; /* Cr */
      }
    }

    mcusWritten++;
  }

  return mcusWritten * JPEG_MCU_BYTES;
}

/**
  * @brief  Encode YUV422 image to JPEG (waits for completion)
  * @param  hjpeg: JPEG handle
  * @param  yuv422_buffer: Input YUV422 image buffer
  * @param  jpeg_buffer: Output buffer for JPEG data
  * @param  max_jpeg_buffer_size: Size of output buffer
  * @param  encoded_jpeg_size: Pointer to store the output JPEG size
  * @retval HAL status (returns after encoding completes)
  */
HAL_StatusTypeDef JPEG_EncodeImage(JPEG_HandleTypeDef *hjpeg,
                                    uint8_t *yuv422_buffer,
                                    uint8_t *jpeg_buffer,
                                    uint32_t max_jpeg_buffer_size,
                                    uint32_t *encoded_jpeg_size)
{
  HAL_StatusTypeDef status = HAL_OK;

  JPEG_ConfTypeDef jpegConf = {
    .ColorSpace = JPEG_YCBCR_COLORSPACE,
    .ChromaSubsampling = JPEG_422_SUBSAMPLING,
    .ImageHeight = IMAGE_HEIGHT,
    .ImageWidth = IMAGE_WIDTH,
    .ImageQuality = JPEG_QUALITY,
  };

  if (!hjpeg || !yuv422_buffer || !jpeg_buffer || src_in_progress)
  {
    return HAL_ERROR;
  }

  /* Create event flags if not already created */
  if (g_jpeg_event_flags == NULL)
  {
    g_jpeg_event_flags = osEventFlagsNew(NULL);
    if (g_jpeg_event_flags == NULL)
    {
      return HAL_ERROR;
    }
  }

  src_in_progress = yuv422_buffer;

  /* Reset MCU index and encoded size counter */
  g_nextMcuIndex = 0;
  g_jpegEncodedSize = 0;
  osEventFlagsClear(g_jpeg_event_flags, JPEG_ENCODE_EVENT_FLAG);

  /* Prepare first MCU chunk */
  uint32_t initialBytes = FillMcuChunk(src_in_progress, g_ycbcrMcuBuffer, JPEG_MCU_CHUNK_COUNT);
  if (initialBytes == 0U)
  {
    return HAL_ERROR;
  }

  /* Configure JPEG encoding */
  status = HAL_JPEG_ConfigEncoding(hjpeg, &jpegConf);
  if (status != HAL_OK)
  {
    return status;
  }

  /* Start DMA-based encoding (returns immediately) */
  status = HAL_JPEG_Encode(hjpeg,
                           g_ycbcrMcuBuffer,
                           initialBytes,
                           jpeg_buffer,
                           max_jpeg_buffer_size,
                           HAL_MAX_DELAY);

  if (status != HAL_OK)
  {
    return status;
  }

  /* Wait for encoding complete event (no polling, purely event-driven) */
  uint32_t flags = osEventFlagsWait(g_jpeg_event_flags, JPEG_ENCODE_EVENT_FLAG,
                                     osFlagsWaitAny, JPEG_ENCODE_TIMEOUT_MS);

  if ((flags & osFlagsError) || !(flags & JPEG_ENCODE_EVENT_FLAG))
  {
    /* Timeout or error occurred */
    src_in_progress = NULL;
    return HAL_TIMEOUT;
  }

  /* Encoding completed successfully */
  if (encoded_jpeg_size != NULL)
  {
    *encoded_jpeg_size = g_jpegEncodedSize;
  }

  src_in_progress = NULL;
  return HAL_OK;
}

/**
  * @brief  JPEG encoding complete callback
  * @param  hjpeg: JPEG handle
  * @retval None
  */
void HAL_JPEG_EncodeCpltCallback(JPEG_HandleTypeDef *hjpeg)
{
  (void)hjpeg;
  
  /* Signal encoding complete via event flag (wakes waiting thread immediately) */
  if (g_jpeg_event_flags != NULL)
  {
    osEventFlagsSet(g_jpeg_event_flags, JPEG_ENCODE_EVENT_FLAG);
  }
}

/**
  * @brief  JPEG data callback for continuous encoding
  * @param  hjpeg: JPEG handle
  * @param  NbDecodedData: Number of decoded data bytes
  * @retval None
  */
void HAL_JPEG_GetDataCallback(JPEG_HandleTypeDef *hjpeg, uint32_t NbDecodedData)
{
  (void)NbDecodedData;

  uint32_t nextBytes = FillMcuChunk(src_in_progress, g_ycbcrMcuBuffer, JPEG_MCU_CHUNK_COUNT);
  HAL_JPEG_ConfigInputBuffer(hjpeg, g_ycbcrMcuBuffer, nextBytes);
}

/**
  * @brief  JPEG data ready callback
  * @param  hjpeg: JPEG handle
  * @param  pDataOut: Output data pointer
  * @param  OutDataLength: Output data length
  * @retval None
  */
void HAL_JPEG_DataReadyCallback(JPEG_HandleTypeDef *hjpeg, uint8_t *pDataOut, uint32_t OutDataLength)
{
  (void)hjpeg;
  (void)pDataOut;
  
  /* Accumulate the total encoded JPEG size */
  g_jpegEncodedSize += OutDataLength;
}
