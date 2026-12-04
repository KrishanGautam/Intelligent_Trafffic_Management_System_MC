#ifndef INC_I2CLCD_H_
#define INC_I2CLCD_H_

#include "main.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * HD44780 16x2 LCD with a PCF8574/PCF8574A I2C backpack.
 * LCD_Init scans the usual PCF8574 address ranges (0x20-0x27 and 0x38-0x3F).
 */
HAL_StatusTypeDef LCD_Init(I2C_HandleTypeDef *hi2c);
HAL_StatusTypeDef LCD_Clear(void);
HAL_StatusTypeDef LCD_SetCursor(uint8_t row, uint8_t column);
HAL_StatusTypeDef LCD_SendCommand(uint8_t command);
HAL_StatusTypeDef LCD_SendData(uint8_t data);
HAL_StatusTypeDef LCD_SendString(const char *str);
HAL_StatusTypeDef LCD_Print(const char *str);
uint8_t LCD_IsReady(void);
uint8_t LCD_GetAddress7Bit(void);

#ifdef __cplusplus
}
#endif

#endif /* INC_I2CLCD_H_ */
