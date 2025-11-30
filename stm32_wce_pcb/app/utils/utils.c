#include "utils.h"
#include "stm32h7xx_hal.h"

extern TIM_HandleTypeDef htim2;

void delay_us(uint32_t us)
{
    __HAL_TIM_SET_COUNTER(&htim2, 0); // Reset the counter    
    while (__HAL_TIM_GET_COUNTER(&htim2) < us); // Wait until the counter reaches the delay
}
