/**
 ****************************************************************************************************
 * @file        ov5640.h
 * @author      ����ԭ���Ŷ�(ALIENTEK)
 * @version     V1.0
 * @date        2022-09-06
 * @brief       OV5640 ��������
 * @license     Copyright (c) 2020-2032, �������������ӿƼ����޹�˾
 ****************************************************************************************************
 * @attention
 *
 * ʵ��ƽ̨:����ԭ�� ������ H743������
 * ������Ƶ:www.yuanzige.com
 * ������̳:www.openedv.com
 * ��˾��ַ:www.alientek.com
 * �����ַ:openedv.taobao.com
 *
 * �޸�˵��
 * V1.0 20220906
 * ��һ�η���
 *
 ****************************************************************************************************
 */
#ifndef _OV5640_H
#define _OV5640_H

/******************************************************************************************/

#define OV5640_ID               0X5640      /* OV5640��оƬID */
#define OV5640_ADDR             0X78        /* OV5640��IIC��ַ */
 
/* OV5640��ؼĴ������� */
#define OV5640_CHIPIDH          0X300A      /* OV5640оƬID���ֽ� */
#define OV5640_CHIPIDL          0X300B      /* OV5640оƬID���ֽ� */

/******************************************************************************************/

uint8_t ov5640_init(void);  
void ov5640_jpeg_mode(void);
void ov5640_rgb565_mode(void);
void ov5640_yuv422_mode(void);
void ov5640_exposure(uint8_t exposure);
void ov5640_light_mode(uint8_t mode);
void ov5640_color_saturation(uint8_t sat);
void ov5640_brightness(uint8_t bright);
void ov5640_contrast(uint8_t contrast);
void ov5640_sharpness(uint8_t sharp);
void ov5640_special_effects(uint8_t eft);
void ov5640_test_pattern(uint8_t mode);
uint8_t ov5640_outsize_set(uint16_t offx, uint16_t offy, uint16_t width, uint16_t height);
uint8_t ov5640_image_window_set(uint16_t offx, uint16_t offy, uint16_t width, uint16_t height); 
uint8_t ov5640_focus_init(void);
uint8_t ov5640_focus_single(void);
uint8_t ov5640_focus_constant(void);

#endif


