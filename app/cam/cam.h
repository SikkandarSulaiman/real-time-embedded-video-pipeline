#ifndef __CAM_H__
#define __CAM_H__

#include "stdint.h"

int32_t cam_hw_init(void);
int32_t cam_read_reg(uint16_t i2c_addr, uint16_t reg, uint8_t *data, uint16_t len);
int32_t cam_write_reg(uint16_t i2c_addr, uint16_t reg, uint8_t *data, uint16_t len);

#endif // __CAM_H__
