#include "i2clcd.h"

/* Standard PCF8574 backpack wiring used by most 16x2 I2C LCD modules:
 * P0=RS, P1=RW (held low), P2=EN, P3=backlight, P4..P7=D4..D7.
 * If your backpack uses a different pin map, this mapping must be changed.
 */
#define LCD_PCF_RS          0x01U
#define LCD_PCF_EN          0x04U
#define LCD_PCF_BACKLIGHT   0x08U
#define LCD_I2C_TIMEOUT_MS  100U

static I2C_HandleTypeDef *s_lcd_i2c = NULL;
static uint8_t s_lcd_address_7bit = 0U;
static uint8_t s_lcd_ready = 0U;

static HAL_StatusTypeDef LCD_WriteExpander(uint8_t value)
{
    uint8_t data = value;

    if ((s_lcd_i2c == NULL) || (s_lcd_address_7bit == 0U))
    {
        return HAL_ERROR;
    }

    return HAL_I2C_Master_Transmit(s_lcd_i2c,
                                   (uint16_t)(s_lcd_address_7bit << 1U),
                                   &data, 1U, LCD_I2C_TIMEOUT_MS);
}

static HAL_StatusTypeDef LCD_PulseEnable(uint8_t value)
{
    uint8_t data[2];
    HAL_StatusTypeDef status;

    data[0] = (uint8_t)(value | LCD_PCF_EN);
    data[1] = (uint8_t)(value & (uint8_t)(~LCD_PCF_EN));

    status = HAL_I2C_Master_Transmit(s_lcd_i2c,
                                     (uint16_t)(s_lcd_address_7bit << 1U),
                                     data, 2U, LCD_I2C_TIMEOUT_MS);
    return status;
}

static HAL_StatusTypeDef LCD_WriteNibble(uint8_t nibble, uint8_t is_data)
{
    uint8_t value = (uint8_t)((nibble & 0xF0U) | LCD_PCF_BACKLIGHT);

    if (is_data != 0U)
    {
        value |= LCD_PCF_RS;
    }

    return LCD_PulseEnable(value);
}

static HAL_StatusTypeDef LCD_WriteByte(uint8_t value, uint8_t is_data)
{
    HAL_StatusTypeDef status;

    status = LCD_WriteNibble((uint8_t)(value & 0xF0U), is_data);
    if (status != HAL_OK)
    {
        s_lcd_ready = 0U;
        return status;
    }

    status = LCD_WriteNibble((uint8_t)((value << 4U) & 0xF0U), is_data);
    if (status != HAL_OK)
    {
        s_lcd_ready = 0U;
    }

    return status;
}

static HAL_StatusTypeDef LCD_FindBackpack(void)
{
    uint8_t address;

    /* PCF8574: 0x20..0x27. PCF8574A: 0x38..0x3F. */
    for (address = 0x20U; address <= 0x27U; ++address)
    {
        if (HAL_I2C_IsDeviceReady(s_lcd_i2c,
                                  (uint16_t)(address << 1U),
                                  2U, 50U) == HAL_OK)
        {
            s_lcd_address_7bit = address;
            return HAL_OK;
        }
    }

    for (address = 0x38U; address <= 0x3FU; ++address)
    {
        if (HAL_I2C_IsDeviceReady(s_lcd_i2c,
                                  (uint16_t)(address << 1U),
                                  2U, 50U) == HAL_OK)
        {
            s_lcd_address_7bit = address;
            return HAL_OK;
        }
    }

    s_lcd_address_7bit = 0U;
    return HAL_ERROR;
}

HAL_StatusTypeDef LCD_Init(I2C_HandleTypeDef *hi2c)
{
    HAL_StatusTypeDef status;

    if (hi2c == NULL)
    {
        return HAL_ERROR;
    }

    s_lcd_i2c = hi2c;
    s_lcd_ready = 0U;
    s_lcd_address_7bit = 0U;

    status = LCD_FindBackpack();
    if (status != HAL_OK)
    {
        return HAL_ERROR;
    }

    /* Turn on the backpack backlight and allow the LCD supply to settle. */
    status = LCD_WriteExpander(LCD_PCF_BACKLIGHT);
    if (status != HAL_OK)
    {
        s_lcd_ready = 0U;
        return status;
    }

    HAL_Delay(50U);

    /* HD44780 reset sequence: send single 4-bit nibbles before 4-bit mode. */
    status = LCD_WriteNibble(0x30U, 0U);
    if (status != HAL_OK) goto lcd_init_error;
    HAL_Delay(5U);

    status = LCD_WriteNibble(0x30U, 0U);
    if (status != HAL_OK) goto lcd_init_error;
    HAL_Delay(2U);

    status = LCD_WriteNibble(0x30U, 0U);
    if (status != HAL_OK) goto lcd_init_error;
    HAL_Delay(2U);

    status = LCD_WriteNibble(0x20U, 0U); /* enter 4-bit interface mode */
    if (status != HAL_OK) goto lcd_init_error;
    HAL_Delay(2U);

    s_lcd_ready = 1U;

    status = LCD_SendCommand(0x28U); /* 4-bit, 2 lines, 5x8 font */
    if (status != HAL_OK) goto lcd_init_error;
    status = LCD_SendCommand(0x08U); /* display off during setup */
    if (status != HAL_OK) goto lcd_init_error;
    status = LCD_SendCommand(0x01U); /* clear display */
    if (status != HAL_OK) goto lcd_init_error;
    status = LCD_SendCommand(0x06U); /* entry mode: increment */
    if (status != HAL_OK) goto lcd_init_error;
    status = LCD_SendCommand(0x0CU); /* display on, cursor off, blink off */
    if (status != HAL_OK) goto lcd_init_error;

    return HAL_OK;

lcd_init_error:
    s_lcd_ready = 0U;
    return status;
}

HAL_StatusTypeDef LCD_SendCommand(uint8_t command)
{
    HAL_StatusTypeDef status;

    if (s_lcd_ready == 0U)
    {
        return HAL_ERROR;
    }

    status = LCD_WriteByte(command, 0U);
    if ((status == HAL_OK) && ((command == 0x01U) || (command == 0x02U)))
    {
        HAL_Delay(2U);
    }
    return status;
}

HAL_StatusTypeDef LCD_SendData(uint8_t data)
{
    if (s_lcd_ready == 0U)
    {
        return HAL_ERROR;
    }

    return LCD_WriteByte(data, 1U);
}

HAL_StatusTypeDef LCD_Clear(void)
{
    return LCD_SendCommand(0x01U);
}

HAL_StatusTypeDef LCD_SetCursor(uint8_t row, uint8_t column)
{
    static const uint8_t row_offset[2] = {0x00U, 0x40U};

    if ((row > 1U) || (column > 15U))
    {
        return HAL_ERROR;
    }

    return LCD_SendCommand((uint8_t)(0x80U | (row_offset[row] + column)));
}

HAL_StatusTypeDef LCD_SendString(const char *str)
{
    HAL_StatusTypeDef status;

    if (str == NULL)
    {
        return HAL_ERROR;
    }

    while (*str != '\0')
    {
        status = LCD_SendData((uint8_t)*str++);
        if (status != HAL_OK)
        {
            return status;
        }
    }

    return HAL_OK;
}

HAL_StatusTypeDef LCD_Print(const char *str)
{
    return LCD_SendString(str);
}

uint8_t LCD_IsReady(void)
{
    return s_lcd_ready;
}

uint8_t LCD_GetAddress7Bit(void)
{
    return s_lcd_address_7bit;
}
