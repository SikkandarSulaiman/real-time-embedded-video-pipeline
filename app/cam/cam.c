#include "cam.h"
#include "ov5640.h"
#include "cam_hal.h"
#include "stm32h7xx_hal.h"

extern TIM_HandleTypeDef htim1;
extern I2C_HandleTypeDef hi2c1;

#define I2C_READ_TIMEOUT_MS 5
#define I2C_WRITE_TIMEOUT_MS 5

int32_t cam_hw_init(void)
{
    OV5640_LED(1);
	HAL_Delay(4000);
	OV5640_LED(0);
	HAL_Delay(1000);
	OV5640_LED(1);

	HAL_TIM_PWM_Start(&htim1, TIM_CHANNEL_1);

	OV5640_PWDN(0);
	HAL_Delay(10);
	OV5640_RST(1);
	HAL_Delay(10);

    return OV5640_OK;
}

int32_t cam_read_reg(uint16_t i2c_addr, uint16_t reg, uint8_t *data, uint16_t len)
{
    if (HAL_I2C_Mem_Read(&hi2c1, i2c_addr, reg, I2C_MEMADD_SIZE_16BIT, data, len, I2C_READ_TIMEOUT_MS) != HAL_OK) {
        return OV5640_ERROR;
    }
    return OV5640_OK;
}

int32_t cam_write_reg(uint16_t i2c_addr, uint16_t reg, uint8_t *data, uint16_t len)
{
    if (HAL_I2C_Mem_Write(&hi2c1, i2c_addr, reg, I2C_MEMADD_SIZE_16BIT, data, len, I2C_WRITE_TIMEOUT_MS) != HAL_OK) {
        return OV5640_ERROR;
    }
    return OV5640_OK;
}
