/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * File Name          : jpeg_encoder.h
  * Description        : JPEG encoding functionality header
  ******************************************************************************
  */
/* USER CODE END Header */

#ifndef JPEG_ENCODER_H
#define JPEG_ENCODER_H

#include <stdint.h>
#include "stm32h7xx_hal.h"

/**
  * @brief  Encode YUV422 image to JPEG
  * @param  hjpeg: JPEG handle
  * @param  yuv422_buffer: Input YUV422 image buffer
  * @param  jpeg_buffer: Output buffer for JPEG data
  * @param  max_jpeg_buffer_size: Size of output buffer
  * @param  encoded_jpeg_size: Pointer to store the output JPEG size
  * @retval HAL status
  */
HAL_StatusTypeDef JPEG_EncodeImage(JPEG_HandleTypeDef *hjpeg,
                                    uint8_t *yuv422_buffer,
                                    uint8_t *jpeg_buffer,
                                    uint32_t max_jpeg_buffer_size,
                                    uint32_t *encoded_jpeg_size);

#endif /* JPEG_ENCODER_H */
