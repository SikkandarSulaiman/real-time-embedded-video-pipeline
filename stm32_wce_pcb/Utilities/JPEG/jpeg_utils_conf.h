/**
  ******************************************************************************
  * @file    jpeg_utils_conf.h
  * @brief   JPEG utilities configuration for STM32H743
  ******************************************************************************
  */

#ifndef __JPEG_UTILS_CONF_H__
#define __JPEG_UTILS_CONF_H__

/* Includes */
#include "stm32h7xx_hal.h"
#include "stm32h7xx_hal_jpeg.h"

/* RGB Color format definitions */
#define JPEG_ARGB8888            0  /* ARGB8888 Color Format */
#define JPEG_RGB888              1  /* RGB888 Color Format   */
#define JPEG_RGB565              2  /* RGB565 Color Format   */

/* Configuration for RGB565 encoding */
#define USE_JPEG_DECODER     0  /* Disable JPEG decoder (encoding only) */
#define USE_JPEG_ENCODER     1  /* Enable JPEG encoder pre-processing */

#define JPEG_RGB_FORMAT      JPEG_RGB565  /* Input format: RGB565 */
#define JPEG_SWAP_RB         0  /* Don't swap Red/Blue channels */

#endif /* __JPEG_UTILS_CONF_H__ */
