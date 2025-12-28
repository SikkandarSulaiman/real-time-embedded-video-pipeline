#ifndef __CAM_HAL_H__
#define __CAM_HAL_H__

#include "main.h"

#define SPI_SIGNAL_PIN          GPIO_PIN_5
#define SPI_SIGNAL_PORT         GPIOA
#define SPI_SIGNAL_PIN_LOW()    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_5, GPIO_PIN_RESET)
#define SPI_SIGNAL_PIN_HIGH()   HAL_GPIO_WritePin(GPIOA, GPIO_PIN_5, GPIO_PIN_SET)
#define SPI_SIGNAL_PIN_TOGGLE() HAL_GPIO_TogglePin(GPIOA, GPIO_PIN_5) 

#define CAM_LED_PIN         GPIO_PIN_2
#define CAM_LED_PORT		GPIOE

#define CAM_PWDN_PIN        GPIO_PIN_7
#define CAM_PWDN_PORT 		GPIOD

#define CAM_RST_PIN         GPIO_PIN_10
#define CAM_RST_PORT		GPIOA

#define OV5640_LED(x)		do{ !x ?                                                          \
                                HAL_GPIO_WritePin(CAM_LED_PORT, CAM_LED_PIN, GPIO_PIN_SET) :  \
                                HAL_GPIO_WritePin(CAM_LED_PORT, CAM_LED_PIN, GPIO_PIN_RESET); \
                            }while(0)
 
#define OV5640_PWDN(x)		do{ x ?                                                             \
                                HAL_GPIO_WritePin(CAM_PWDN_PORT, CAM_PWDN_PIN, GPIO_PIN_SET) :  \
                                HAL_GPIO_WritePin(CAM_PWDN_PORT, CAM_PWDN_PIN, GPIO_PIN_RESET); \
                            }while(0)
 
#define OV5640_RST(x)		do{ x ?                                                           \
                                HAL_GPIO_WritePin(CAM_RST_PORT, CAM_RST_PIN, GPIO_PIN_SET) :  \
                                HAL_GPIO_WritePin(CAM_RST_PORT, CAM_RST_PIN, GPIO_PIN_RESET); \
                            }while(0)

void dcmi_init(void);
void dcmi_stop(void);
void dcmi_start(void);
void dcmi_dma_init(uint32_t mem0addr, uint32_t mem1addr, uint32_t memsize, uint32_t memblen, uint32_t meminc);
HAL_StatusTypeDef cam_capture_init(uint8_t *buf, uint32_t size);
HAL_StatusTypeDef cam_capture_yuv422_blocking(uint8_t *buf);

#endif // __CAM_HAL_H__
