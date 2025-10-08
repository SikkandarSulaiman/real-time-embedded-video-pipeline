/*
 * ovcomwrap.h
 *
 *  Created on: Mar 19, 2025
 *      Author: Sikkandar
 */

#ifndef INC_EDV_HAL_ADAPTER_H_
#define INC_EDV_HAL_ADAPTER_H_

#include "stm32h7xx_hal.h"
#include "cmsis_os2.h"
#include "core_cm7.h"

#define SPI_SIGNAL_PIN          GPIO_PIN_5
#define SPI_SIGNAL_PORT         GPIOA
#define SPI_SIGNAL_PIN_LOW()    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_5, GPIO_PIN_RESET)
#define SPI_SIGNAL_PIN_HIGH()   HAL_GPIO_WritePin(GPIOA, GPIO_PIN_5, GPIO_PIN_SET)


#define CAM_LED_PIN		GPIO_PIN_2
#define CAM_LED_PORT		GPIOE

#define CAM_PWDN_PIN		GPIO_PIN_7
#define CAM_PWDN_PORT 		GPIOD

#define CAM_RST_PIN        GPIO_PIN_10
#define CAM_RST_PORT		GPIOA
  
#define OV5640_LED(x)		do{ !x ?                                                                                    \
                                HAL_GPIO_WritePin(CAM_LED_PORT, CAM_LED_PIN, GPIO_PIN_SET) :  \
                                HAL_GPIO_WritePin(CAM_LED_PORT, CAM_LED_PIN, GPIO_PIN_RESET); \
                            }while(0)
 
#define OV5640_PWDN(x)		do{ x ?                                                                                    \
                                HAL_GPIO_WritePin(CAM_PWDN_PORT, CAM_PWDN_PIN, GPIO_PIN_SET) :  \
                                HAL_GPIO_WritePin(CAM_PWDN_PORT, CAM_PWDN_PIN, GPIO_PIN_RESET); \
                            }while(0)
 
#define OV5640_RST(x)		do{ x ?                                                                                             \
                                HAL_GPIO_WritePin(CAM_RST_PORT, CAM_RST_PIN, GPIO_PIN_SET) :  \
                                HAL_GPIO_WritePin(CAM_RST_PORT, CAM_RST_PIN, GPIO_PIN_RESET); \
                            }while(0)
 
#define delay_ms(x)         osDelay(x)                  

void ov5640_hw_init(void);
int32_t ov5640_write_i2c(uint16_t devaddr, uint16_t regaddr, uint8_t *data, uint16_t len);
int32_t ov5640_read_i2c(uint16_t devaddr, uint16_t regaddr, uint8_t *data, uint16_t len);

void sys_cache_enable(void);

uint8_t ov5640_write_reg(uint16_t reg, uint8_t data);
uint8_t ov5640_read_reg(uint16_t reg);

#endif /* INC_EDV_HAL_ADAPTER_H_ */
 