#ifndef __JPEG_ENCODER_H__
#define __JPEG_ENCODER_H__

#include <stdint.h>
#include "stm32h7xx_hal.h"

/**
 * @brief Initialize JPEG encoder and color conversion tables
 * @return HAL_StatusTypeDef (HAL_OK if successful)
 */
HAL_StatusTypeDef JPEG_Encoder_Init(void);

/**
 * @brief Encode RGB565 buffer to JPEG
 * @param hjpeg: JPEG handle
 * @param rgb565_buffer: Input RGB565 buffer (320x240 = 153,600 bytes)
 * @param width: Image width in pixels
 * @param height: Image height in pixels
 * @param quality: JPEG quality (1-100, recommended 75)
 * @param jpeg_output_buffer: Output JPEG buffer
 * @param max_output_size: Maximum output buffer size
 * @return uint32_t: Encoded JPEG size in bytes (0 if failed)
 */
uint32_t JPEG_Encode_RGB565(JPEG_HandleTypeDef *hjpeg,
                            uint8_t *rgb565_buffer,
                            uint32_t width,
                            uint32_t height,
                            uint32_t quality,
                            uint8_t *jpeg_output_buffer,
                            uint32_t max_output_size);

/**
 * @brief Get the last encoded JPEG size
 * @return uint32_t: Size in bytes
 */
uint32_t JPEG_Get_Encoded_Size(void);

#endif /* __JPEG_ENCODER_H__ */
