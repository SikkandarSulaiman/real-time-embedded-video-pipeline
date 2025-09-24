#include "stdio.h"
#include "string.h"

#include "capture_thread.h"
#include "serial_log.h"
#include "cam_hal.h"
#include "utils.h"
#include "cam.h"

#include "ov5640.h"

#include "stm32h7xx_hal.h"

extern uint8_t g_frame_captured;
extern volatile uint32_t dma_bytes_copied;
extern SPI_HandleTypeDef hspi2;
extern I2C_HandleTypeDef hi2c1;

#define FPS_MEASUREMENT 0
#define FRAME_BUFFER_SIZE  (64*1024)

__attribute__((section(".framebuffer"))) static uint32_t framebuffer[2][FRAME_BUFFER_SIZE];
static OV5640_Object_t ov5640_obj;
static OV5640_IO_t ov5640_io;

HAL_StatusTypeDef tx_spi_wrapper(SPI_HandleTypeDef *hspi, uint8_t *pData, uint32_t Size)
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
        delay_us(10);
        SPI_SIGNAL_PIN_LOW();
        ret = HAL_SPI_Transmit(hspi, pData + offset, chunk_size, HAL_MAX_DELAY);
        SPI_SIGNAL_PIN_HIGH();
        offset += chunk_size;
    }
    
    return ret;
}

#if 0
static uint32_t find_jpeg_end(uint8_t *buffer, uint32_t buffer_size)
{
    uint32_t jpeg_size = buffer_size;
    for (uint32_t i = 16*1024; i < buffer_size-1; i++) {
        if ((buffer[i] == 0xFF) && (buffer[i+1] == 0xD9)) {
            jpeg_size = i+2+1; // Include the EOI marker and +1 to for 0-based index
            break;
        }
    }
    return jpeg_size;
}
#endif

void capture_thread_entry(void* argument)
{
    uint32_t frame_size = 0;
    uint32_t frame_count = 0;

    ov5640_io.Init = cam_hw_init;
    ov5640_io.DeInit = NULL;
    ov5640_io.Address = 0x78;
    ov5640_io.WriteReg = cam_write_reg;
    ov5640_io.ReadReg = cam_read_reg;
    ov5640_io.GetTick = HAL_GetTick;
    if (OV5640_ERROR == OV5640_RegisterBusIO(&ov5640_obj, &ov5640_io)) {
        uprintf("%s:%d, OV5640 RegisterBusIO failed.", __func__, __LINE__);
        while (1) {
            delay_ms(1000);
        }
    }
    OV5640_Init(&ov5640_obj, OV5640_R640x480, OV5640_JPEG);
    OV5640_Start(&ov5640_obj);
    
    dcmi_init();
    uprintf("%s:%d, OV5640 and DCMI driver init successful.\r\n", __func__, __LINE__);
    dcmi_dma_init((uint32_t)framebuffer[0], 0, 32*1024, DMA_MDATAALIGN_WORD, DMA_MINC_ENABLE);

    delay_ms(10);

    uint8_t reg_val = 0;
    if (HAL_I2C_Mem_Read(&hi2c1, ov5640_io.Address, 0x3017, I2C_MEMADD_SIZE_8BIT, &reg_val, 1, 5) == HAL_OK) {
        uprintf("OV5640 0x3017 register value: 0x%02X\r\n", reg_val);
    } else {
        uprintf("Failed to read OV5640 0x3017 register\r\n");
    }
    // reg_val = 0xFF;
    // if (HAL_I2C_Mem_Write(&hi2c1, ov5640_io.Address, 0x3017, I2C_MEMADD_SIZE_8BIT, &reg_val, 1, HAL_MAX_DELAY) == HAL_OK) {
    //     uprintf("Wrote 0xFF to OV5640 0x3017 register\r\n");
    // } else {
    //     uprintf("Failed to write OV5640 0x3017 register\r\n");
    // }

    OV5640_LED(0);
    dcmi_start();

    uint8_t pivot = 0;
    #if FPS_MEASUREMENT == 1
    uint32_t frame_count = 0;
    uint32_t last_tick = HAL_GetTick();
    #endif

    // loop time: found to be 3 to 5 ms
    // Loop inteval: 103ms approx
    while (1) {
        
        if (g_frame_captured) {
            frame_size = dma_bytes_copied;
            dcmi_stop();
            *((uint32_t *)0x40020034) = (uint32_t)(framebuffer[pivot&1]);
            uprintf("Captured frame %d size: %lu bytes\r\n", ++frame_count, frame_size);
            dcmi_start();
            tx_spi_wrapper(&hspi2, (uint8_t *)framebuffer[!(pivot&1)], frame_size);
            pivot++;
            
#if FPS_MEASUREMENT == 1
            /* FPS measurement */
            frame_count++;
            uint32_t now = HAL_GetTick();
            if (now - last_tick >= 1000) {
                uprintf("FPS: %lu, last captured image size %lu\r\n", frame_count, frame_size);
                frame_count = 0;
                last_tick = now;
            }
#endif
        }
        delay_ms(1);
    }
}
