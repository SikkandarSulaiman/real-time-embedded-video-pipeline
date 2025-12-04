#include "jpeg_encoder.h"
#include "jpeg_utils.h"
#include "serial_log.h"
#include <string.h>

/* Static variables */
static uint32_t g_mcu_buffer_size = 0;
static uint32_t g_encoded_jpeg_size = 0;
static uint8_t g_mcu_buffer[65536];  /* MCU buffer for YCbCr data (~64KB) */

/* JPEG encoding callback - called when encoding completes */
static void JPEG_Encode_Complete_Callback(JPEG_HandleTypeDef *hjpeg)
{
    /* Get the size of encoded data */
    g_encoded_jpeg_size = hjpeg->JpegOutCount;
}

/* JPEG error callback */
static void JPEG_Error_Callback(JPEG_HandleTypeDef *hjpeg)
{
    uprintf("JPEG encoding error occurred\r\n");
    g_encoded_jpeg_size = 0;
}

HAL_StatusTypeDef JPEG_Encoder_Init(void)
{
    /* Initialize JPEG color conversion tables */
    JPEG_InitColorTables();
    
    uprintf("JPEG Encoder initialized\r\n");
    return HAL_OK;
}

uint32_t JPEG_Encode_RGB565(JPEG_HandleTypeDef *hjpeg,
                            uint8_t *rgb565_buffer,
                            uint32_t width,
                            uint32_t height,
                            uint32_t quality,
                            uint8_t *jpeg_output_buffer,
                            uint32_t max_output_size)
{
    HAL_StatusTypeDef status;
    JPEG_ConfTypeDef jpeg_conf;
    JPEG_RGBToYCbCr_Convert_Function convert_func;
    uint32_t mcu_count = 0;
    uint32_t converted_data_count = 0;
    uint32_t rgb_data_count = width * height * 2;  /* RGB565: 2 bytes per pixel */

    if (!hjpeg || !rgb565_buffer || !jpeg_output_buffer) {
        uprintf("JPEG_Encode_RGB565: Invalid input parameters\r\n");
        return 0;
    }

    /* Configure JPEG encoder for YCbCr 4:2:0 */
    memset(&jpeg_conf, 0, sizeof(JPEG_ConfTypeDef));
    jpeg_conf.ImageWidth = width;
    jpeg_conf.ImageHeight = height;
    jpeg_conf.ImageFormat = JPEG_YCBCR_COLORSPACE;
    jpeg_conf.ChromaSubsampling = JPEG_420_SUBSAMPLING;  /* 4:2:0 subsampling */
    jpeg_conf.ColorComponents = 3;  /* Y, Cb, Cr */
    jpeg_conf.Buffers.pInBuffer = g_mcu_buffer;
    jpeg_conf.Buffers.InBufferSize = sizeof(g_mcu_buffer);
    jpeg_conf.Buffers.pOutBuffer = jpeg_output_buffer;
    jpeg_conf.Buffers.OutBufferSize = max_output_size;
    jpeg_conf.DctMethod = JPEG_DCT_ISLOW;
    jpeg_conf.ImageQuality = quality;

    /* Get the color conversion function and MCU count */
    status = JPEG_GetEncodeColorConvertFunc(&jpeg_conf, &convert_func, &mcu_count);
    if (status != HAL_OK) {
        uprintf("JPEG_Encode_RGB565: Failed to get conversion function (status=%d)\r\n", status);
        return 0;
    }

    uprintf("MCU count: %lu, RGB data size: %lu bytes\r\n", mcu_count, rgb_data_count);

    /* Convert RGB565 to MCU (YCbCr blocks) */
    if (convert_func == NULL) {
        uprintf("JPEG_Encode_RGB565: Conversion function is NULL\r\n");
        return 0;
    }

    status = convert_func(rgb565_buffer, g_mcu_buffer, 0, rgb_data_count, &converted_data_count);
    if (status != HAL_OK) {
        uprintf("JPEG_Encode_RGB565: Color conversion failed (status=%d)\r\n", status);
        return 0;
    }

    g_mcu_buffer_size = converted_data_count;
    uprintf("Converted to MCU format: %lu bytes\r\n", g_mcu_buffer_size);

    /* Register callbacks */
    HAL_JPEG_RegisterCallback(hjpeg, HAL_JPEG_ENCODE_CPLT_CB_ID, JPEG_Encode_Complete_Callback);
    HAL_JPEG_RegisterCallback(hjpeg, HAL_JPEG_ERROR_CB_ID, JPEG_Error_Callback);

    /* Start JPEG encoding with DMA */
    g_encoded_jpeg_size = 0;
    status = HAL_JPEG_Encode_DMA(hjpeg, g_mcu_buffer, g_mcu_buffer_size, 
                                  jpeg_output_buffer, max_output_size);
    if (status != HAL_OK) {
        uprintf("JPEG_Encode_RGB565: HAL_JPEG_Encode_DMA failed (status=%d)\r\n", status);
        return 0;
    }

    /* Wait for encoding to complete */
    uint32_t timeout = HAL_GetTick() + 5000;  /* 5 second timeout */
    while (HAL_JPEG_GetState(hjpeg) == HAL_JPEG_STATE_BUSY_ENCODING) {
        if (HAL_GetTick() > timeout) {
            uprintf("JPEG_Encode_RGB565: Encoding timeout\r\n");
            HAL_JPEG_Abort(hjpeg);
            return 0;
        }
        osDelay(1);
    }

    if (HAL_JPEG_GetState(hjpeg) != HAL_JPEG_STATE_READY) {
        uprintf("JPEG_Encode_RGB565: Invalid JPEG state after encoding (state=%d)\r\n", 
                HAL_JPEG_GetState(hjpeg));
        return 0;
    }

    uprintf("JPEG encoding completed successfully: %lu bytes\r\n", g_encoded_jpeg_size);
    return g_encoded_jpeg_size;
}

uint32_t JPEG_Get_Encoded_Size(void)
{
    return g_encoded_jpeg_size;
}
