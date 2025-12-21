#include "ov5640_hal_adapter.h"
#include "serial_log.h"
#include "cmsis_os2.h"

extern I2C_HandleTypeDef hi2c1;
extern TIM_HandleTypeDef htim1;
extern TIM_HandleTypeDef htim2;

void ov5640_hw_init(void)
{
	OV5640_LED(1);
	delay_ms(4000);
	OV5640_LED(0);
	delay_ms(1000);
	OV5640_LED(1);

	HAL_TIM_PWM_Start(&htim1, TIM_CHANNEL_1);

	OV5640_PWDN(0);
	delay_ms(10);
	OV5640_RST(1);
	delay_ms(10);
}

int32_t ov5640_write_i2c(uint16_t devaddr, uint16_t regaddr, uint8_t *data, uint16_t len)
{
  int32_t ret = -1;

  if (HAL_OK != HAL_I2C_Mem_Write(&hi2c1, devaddr, regaddr, 2U, data, len, 5))
  {
	  uprintf("%s:%d, 0x%04X: 0x%02X - I2C write failed.\r\n", __FILE__, __LINE__, regaddr, *data);
  }
  else
  {
	  // uprintf("%s:%d, 0x%04X: 0x%02X - I2C write successful.\r\n", __FILE__, __LINE__, regaddr, *data);
	  ret = 0;
  }

  return ret;
}

int32_t ov5640_read_i2c(uint16_t devaddr, uint16_t regaddr, uint8_t *data, uint16_t len)
{
  int32_t ret = -1;

  if (HAL_OK != HAL_I2C_Mem_Read(&hi2c1, devaddr, regaddr, 2U, data, len, 5))
  {
	  uprintf("%s:%d, 0x%04X: 0x%02X - I2C read failed.\r\n", __FILE__, __LINE__, regaddr, *data);
  }
  else
  {
	  // uprintf("%s:%d, 0x%04X: 0x%02X - I2C read successful.\r\n", __FILE__, __LINE__, regaddr, *data);
	  ret = 0;
  }

  return ret;
}

void sys_cache_enable(void)
{
    SCB_EnableICache();     /* Ê¹ÄÜI-Cache,º¯ÊýÔÚcore_cm7.hÀïÃæ¶¨Òå */
    SCB_EnableDCache();     /* Ê¹ÄÜD-Cache,º¯ÊýÔÚcore_cm7.hÀïÃæ¶¨Òå */
    SCB->CACR |= 1 << 2;    /* Ç¿ÖÆD-CacheÍ¸Ð´,Èç²»¿ªÆôÍ¸Ð´,Êµ¼ÊÊ¹ÓÃÖÐ¿ÉÄÜÓöµ½¸÷ÖÖÎÊÌâ */
}

uint8_t ov5640_write_reg(uint16_t reg, uint8_t data)
{
    uint8_t ret = 0;

    ret = ov5640_write_i2c(0x78, reg, &data, 1);
    if (ret != 0)
    {
        uprintf("%s:%d, I2C write failed. %04X: 0x%02X\r\n", __FILE__, __LINE__, reg, data);
    }
    return ret;
}

uint8_t ov5640_read_reg(uint16_t reg)
{
    uint8_t data = 0;
    uint8_t ret = 0;

    ret = ov5640_read_i2c(0x78, reg, &data, 1);
    if (ret != 0)
    {
        uprintf("%s:%d, I2C read failed. %04X: 0x%02X\r\n", __FILE__, __LINE__, reg, data);
    }
    return data;
}
