/* USER CODE BEGIN Header */
/**
 * @file    main.c
 * @brief   STM32F446RE traffic controller with I2C LCD monitoring.
 *
 * Pin mapping used by the supplied MC_Project_Phase1.ioc:
 *   PB0 = Road A green LED        PB4 = Road B yellow LED
 *   PB1 = Road A yellow LED       PB5 = Road B red LED
 *   PB2 = Road A red LED          PB6 = Pedestrian walk LED
 *   PB3 = Road B green LED        PB7 = Emergency indicator LED
 *   PB8 = I2C1_SCL (LCD)          PB9 = I2C1_SDA (LCD)
 *   PA0 = ADC1_IN0 density potentiometer
 *   PA2 = USART2_TX                PA3 = USART2_RX
 *   PC13 = onboard B1 button (active high, rising edge)
 *   PB10 = external emergency button (active low, falling edge)
 *
 * TIM6 update interrupt is configured for 1 Hz in the supplied project.
 */
/* USER CODE END Header */

#include "main.h"
#include "gpio.h"
#include "adc.h"
#include "i2c.h"
#include "tim.h"
#include "usart.h"
#include "i2clcd.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define A_GREEN_PIN             GPIO_PIN_0
#define A_YELLOW_PIN            GPIO_PIN_1
#define A_RED_PIN               GPIO_PIN_2
#define B_GREEN_PIN             GPIO_PIN_3
#define B_YELLOW_PIN            GPIO_PIN_4
#define B_RED_PIN               GPIO_PIN_5
#define WALK_LED_PIN            GPIO_PIN_6
#define EMERGENCY_LED_PIN       GPIO_PIN_7

#define TRAFFIC_LED_MASK        (A_GREEN_PIN | A_YELLOW_PIN | A_RED_PIN | \
                                 B_GREEN_PIN | B_YELLOW_PIN | B_RED_PIN)
#define ALL_LED_MASK            (TRAFFIC_LED_MASK | WALK_LED_PIN | EMERGENCY_LED_PIN)

#define PEDESTRIAN_BUTTON_PIN   GPIO_PIN_13
#define EMERGENCY_BUTTON_PIN    GPIO_PIN_10

#define PEDESTRIAN_DURATION_S   6U
#define EMERGENCY_DURATION_S    10U
#define BUTTON_DEBOUNCE_MS      250U
#define LCD_REFRESH_MS          250U
#define UART_LOG_INTERVAL_MS    5000U
#define ADC_TIMEOUT_MS          10U

/* Traffic state machine. */
typedef enum
{
    STATE_A_GREEN = 0,
    STATE_A_YELLOW,
    STATE_B_GREEN,
    STATE_B_YELLOW
} TrafficState;

/* Shared variables modified by the timer or EXTI interrupt. */
static volatile TrafficState currentState = STATE_A_GREEN;
static volatile uint32_t secondsInState = 0U;
static volatile uint8_t densityFactor = 50U;
static volatile uint8_t pedestrianRequest = 0U;
static volatile uint8_t pedestrianActive = 0U;
static volatile uint8_t emergencyActive = 0U;
static volatile uint8_t pedestrianElapsedSeconds = 0U;
static volatile uint8_t emergencyElapsedSeconds = 0U;
static volatile uint8_t pedestrianLogPending = 0U;
static volatile uint8_t emergencyLogPending = 0U;
static volatile uint32_t lastPedestrianButtonTick = 0U;
static volatile uint32_t lastEmergencyButtonTick = 0U;

static uint16_t adcRaw = 0U;
static uint8_t lcdReady = 0U;

void SystemClock_Config(void);
void Error_Handler(void);

static void ConfigureButtonInterrupts(void);
static void AllTrafficRed(void);
static void ApplyTrafficState(TrafficState state);
static void EnterTrafficState(TrafficState state);
static uint8_t GetStateDuration(TrafficState state, uint8_t density);
static char GetSignalA(TrafficState state);
static char GetSignalB(TrafficState state);
static const char *GetStateName(TrafficState state);
static void LCD_PrintLine(uint8_t row, const char *text);
static void UpdateLCD(void);
static void LogWithUptime(const char *message);

/* Write exactly 16 characters to one LCD row, padding with spaces to erase
 * any characters left over from a longer previous message. */
static void LCD_PrintLine(uint8_t row, const char *text)
{
    char line[17];
    uint8_t i = 0U;

    if (lcdReady == 0U)
    {
        return;
    }

    if (text == NULL)
    {
        text = "";
    }

    while ((i < 16U) && (text[i] != '\0'))
    {
        line[i] = text[i];
        ++i;
    }
    while (i < 16U)
    {
        line[i] = ' ';
        ++i;
    }
    line[16] = '\0';

    if (LCD_SetCursor(row, 0U) != HAL_OK)
    {
        lcdReady = 0U;
        return;
    }
    if (LCD_Print(line) != HAL_OK)
    {
        lcdReady = 0U;
    }
}

static void AllTrafficRed(void)
{
    HAL_GPIO_WritePin(GPIOB, TRAFFIC_LED_MASK, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(GPIOB, A_RED_PIN | B_RED_PIN, GPIO_PIN_SET);
}

static void ApplyTrafficState(TrafficState state)
{
    HAL_GPIO_WritePin(GPIOB, TRAFFIC_LED_MASK, GPIO_PIN_RESET);

    switch (state)
    {
        case STATE_A_GREEN:
            HAL_GPIO_WritePin(GPIOB, A_GREEN_PIN | B_RED_PIN, GPIO_PIN_SET);
            break;
        case STATE_A_YELLOW:
            HAL_GPIO_WritePin(GPIOB, A_YELLOW_PIN | B_RED_PIN, GPIO_PIN_SET);
            break;
        case STATE_B_GREEN:
            HAL_GPIO_WritePin(GPIOB, A_RED_PIN | B_GREEN_PIN, GPIO_PIN_SET);
            break;
        case STATE_B_YELLOW:
            HAL_GPIO_WritePin(GPIOB, A_RED_PIN | B_YELLOW_PIN, GPIO_PIN_SET);
            break;
        default:
            AllTrafficRed();
            break;
    }
}

static void EnterTrafficState(TrafficState state)
{
    currentState = state;
    secondsInState = 0U;
    ApplyTrafficState(state);
}

/* Density 0..100% changes green durations from 5..15 s for Road A and
 * 3..13 s for Road B. Yellow phases remain fixed at 3 seconds. */
static uint8_t GetStateDuration(TrafficState state, uint8_t density)
{
    int adjustment;
    int duration;

    if (density > 100U)
    {
        density = 100U;
    }

    adjustment = ((int)density - 50) / 10;

    if (state == STATE_A_GREEN)
    {
        duration = 10 + adjustment;
        if (duration < 5) duration = 5;
        if (duration > 15) duration = 15;
        return (uint8_t)duration;
    }

    if (state == STATE_B_GREEN)
    {
        duration = 8 + adjustment;
        if (duration < 3) duration = 3;
        if (duration > 13) duration = 13;
        return (uint8_t)duration;
    }

    return 3U;
}

static char GetSignalA(TrafficState state)
{
    if (state == STATE_A_GREEN) return 'G';
    if (state == STATE_A_YELLOW) return 'Y';
    return 'R';
}

static char GetSignalB(TrafficState state)
{
    if (state == STATE_B_GREEN) return 'G';
    if (state == STATE_B_YELLOW) return 'Y';
    return 'R';
}

static const char *GetStateName(TrafficState state)
{
    switch (state)
    {
        case STATE_A_GREEN:  return "A_GREEN";
        case STATE_A_YELLOW: return "A_YELLOW";
        case STATE_B_GREEN:  return "B_GREEN";
        case STATE_B_YELLOW: return "B_YELLOW";
        default:             return "UNKNOWN";
    }
}

static void LogWithUptime(const char *message)
{
    char buffer[160];
    uint32_t uptimeSeconds = HAL_GetTick() / 1000U;

    if (message == NULL)
    {
        return;
    }

    (void)snprintf(buffer, sizeof(buffer), "[UP %lu s] %s\r\n",
                   (unsigned long)uptimeSeconds, message);
    (void)HAL_UART_Transmit(&huart2, (uint8_t *)buffer,
                            (uint16_t)strlen(buffer), 1000U);
}

static void UpdateLCD(void)
{
    char line[17];
    TrafficState stateSnapshot;
    uint32_t elapsed;
    uint8_t density;
    uint8_t duration;
    uint8_t remaining;

    if ((lcdReady == 0U) || (LCD_IsReady() == 0U))
    {
        return;
    }

    stateSnapshot = currentState;
    elapsed = secondsInState;
    density = densityFactor;

    if (emergencyActive != 0U)
    {
        LCD_PrintLine(0U, "EMERGENCY MODE");
        remaining = (emergencyElapsedSeconds < EMERGENCY_DURATION_S) ?
                    (uint8_t)(EMERGENCY_DURATION_S - emergencyElapsedSeconds) : 0U;
        (void)snprintf(line, sizeof(line), "ALL RED: %us", (unsigned int)remaining);
        LCD_PrintLine(1U, line);
        return;
    }

    if ((pedestrianActive != 0U) || (pedestrianRequest != 0U))
    {
        LCD_PrintLine(0U, "PEDESTRIAN WALK");
        remaining = (pedestrianElapsedSeconds < PEDESTRIAN_DURATION_S) ?
                    (uint8_t)(PEDESTRIAN_DURATION_S - pedestrianElapsedSeconds) :
                    PEDESTRIAN_DURATION_S;
        (void)snprintf(line, sizeof(line), "ALL RED: %us", (unsigned int)remaining);
        LCD_PrintLine(1U, line);
        return;
    }

    duration = GetStateDuration(stateSnapshot, density);
    remaining = (elapsed < duration) ? (uint8_t)(duration - elapsed) : 0U;

    (void)snprintf(line, sizeof(line), "A:%c  B:%c",
                   GetSignalA(stateSnapshot), GetSignalB(stateSnapshot));
    LCD_PrintLine(0U, line);

    (void)snprintf(line, sizeof(line), "LEFT:%us D:%u%%",
                   (unsigned int)remaining, (unsigned int)density);
    LCD_PrintLine(1U, line);
}

static void ConfigureButtonInterrupts(void)
{
    GPIO_InitTypeDef gpio = {0};

    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();

    /* Nucleo-F446RE B1 user button on PC13 is active-high. */
    gpio.Pin = PEDESTRIAN_BUTTON_PIN;
    gpio.Mode = GPIO_MODE_IT_RISING;
    gpio.Pull = GPIO_PULLDOWN;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOC, &gpio);

    /* External emergency button is connected between PB10 and GND. */
    gpio.Pin = EMERGENCY_BUTTON_PIN;
    gpio.Mode = GPIO_MODE_IT_FALLING;
    gpio.Pull = GPIO_PULLUP;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOB, &gpio);

    HAL_NVIC_SetPriority(EXTI15_10_IRQn, 2U, 0U);
    HAL_NVIC_EnableIRQ(EXTI15_10_IRQn);
}

int main(void)
{
    uint32_t lastLCDTick = 0U;
    uint32_t lastLogTick = 0U;
    uint32_t lastPedestrianBlinkTick = 0U;
    uint32_t lastEmergencyBlinkTick = 0U;
    uint8_t previousPedestrianActive = 0U;
    uint8_t previousEmergencyActive = 0U;
    char logMessage[112];

    HAL_Init();
    SystemClock_Config();

    /* Initialize only the peripherals used by this application. */
    MX_GPIO_Init();
    MX_ADC1_Init();
    MX_I2C1_Init();
    MX_TIM6_Init();
    MX_USART2_UART_Init();
    ConfigureButtonInterrupts();

    HAL_GPIO_WritePin(GPIOB, ALL_LED_MASK, GPIO_PIN_RESET);
    AllTrafficRed();

    /* LCD_Init scans for PCF8574 addresses 0x20..0x27 and 0x38..0x3F. */
    if (LCD_Init(&hi2c1) == HAL_OK)
    {
        lcdReady = 1U;
        LCD_PrintLine(0U, "TRAFFIC SYSTEM");
        LCD_PrintLine(1U, "I2C LCD READY");
        (void)snprintf(logMessage, sizeof(logMessage),
                       "I2C LCD detected at 0x%02X (7-bit)",
                       (unsigned int)LCD_GetAddress7Bit());
        LogWithUptime(logMessage);
    }
    else
    {
        lcdReady = 0U;
        LogWithUptime("LCD NOT FOUND: check PB8/PB9, power, contrast, and backpack address");
    }

    /* The supplied TIM6 values (PSC=8999, ARR=9999) produce 1 Hz at 90 MHz. */
    HAL_NVIC_SetPriority(TIM6_DAC_IRQn, 1U, 0U);
    HAL_NVIC_EnableIRQ(TIM6_DAC_IRQn);
    if (HAL_TIM_Base_Start_IT(&htim6) != HAL_OK)
    {
        Error_Handler();
    }

    EnterTrafficState(STATE_A_GREEN);
    LogWithUptime("Traffic controller started");

    while (1)
    {
        uint32_t now = HAL_GetTick();

        /* Emergency indicator flashes at 2 Hz while emergency mode is active. */
        if (emergencyActive != 0U)
        {
            if (previousEmergencyActive == 0U)
            {
                lastEmergencyBlinkTick = now;
                HAL_GPIO_WritePin(GPIOB, EMERGENCY_LED_PIN, GPIO_PIN_SET);
            }
            if ((now - lastEmergencyBlinkTick) >= 250U)
            {
                lastEmergencyBlinkTick = now;
                HAL_GPIO_TogglePin(GPIOB, EMERGENCY_LED_PIN);
            }
            HAL_GPIO_WritePin(GPIOB, WALK_LED_PIN, GPIO_PIN_RESET);
            previousEmergencyActive = 1U;
            previousPedestrianActive = 0U;
        }
        else
        {
            HAL_GPIO_WritePin(GPIOB, EMERGENCY_LED_PIN, GPIO_PIN_RESET);
            previousEmergencyActive = 0U;

            if (pedestrianActive != 0U)
            {
                if (previousPedestrianActive == 0U)
                {
                    lastPedestrianBlinkTick = now;
                    HAL_GPIO_WritePin(GPIOB, WALK_LED_PIN, GPIO_PIN_SET);
                }
                if ((now - lastPedestrianBlinkTick) >= 500U)
                {
                    lastPedestrianBlinkTick = now;
                    HAL_GPIO_TogglePin(GPIOB, WALK_LED_PIN);
                }
                previousPedestrianActive = 1U;
            }
            else
            {
                HAL_GPIO_WritePin(GPIOB, WALK_LED_PIN, GPIO_PIN_RESET);
                previousPedestrianActive = 0U;
            }
        }

        /* Read PA0/ADC1_IN0 and convert the 12-bit sample to 0..100 percent. */
        if (HAL_ADC_Start(&hadc1) == HAL_OK)
        {
            if (HAL_ADC_PollForConversion(&hadc1, ADC_TIMEOUT_MS) == HAL_OK)
            {
                adcRaw = (uint16_t)HAL_ADC_GetValue(&hadc1);
                densityFactor = (uint8_t)(((uint32_t)adcRaw * 100U) / 4095U);
            }
            (void)HAL_ADC_Stop(&hadc1);
        }

        if (pedestrianLogPending != 0U)
        {
            pedestrianLogPending = 0U;
            LogWithUptime("Pedestrian button pressed");
        }
        if (emergencyLogPending != 0U)
        {
            emergencyLogPending = 0U;
            LogWithUptime("EMERGENCY override activated");
        }

        if ((now - lastLCDTick) >= LCD_REFRESH_MS)
        {
            lastLCDTick = now;
            UpdateLCD();
        }

        if ((now - lastLogTick) >= UART_LOG_INTERVAL_MS)
        {
            lastLogTick = now;
            (void)snprintf(logMessage, sizeof(logMessage),
                           "Status=%s Density=%u%% StateTime=%lu s",
                           GetStateName(currentState),
                           (unsigned int)densityFactor,
                           (unsigned long)secondsInState);
            LogWithUptime(logMessage);
        }

        HAL_Delay(20U);
    }
}

void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    uint8_t aGreenTime;
    uint8_t bGreenTime;

    if ((htim == NULL) || (htim->Instance != TIM6))
    {
        return;
    }

    if (emergencyActive != 0U)
    {
        pedestrianRequest = 0U;
        pedestrianActive = 0U;
        pedestrianElapsedSeconds = 0U;
        AllTrafficRed();
        emergencyElapsedSeconds++;

        if (emergencyElapsedSeconds >= EMERGENCY_DURATION_S)
        {
            emergencyActive = 0U;
            emergencyElapsedSeconds = 0U;
            HAL_GPIO_WritePin(GPIOB, EMERGENCY_LED_PIN, GPIO_PIN_RESET);
            EnterTrafficState(STATE_A_GREEN);
        }
        return;
    }

    if ((pedestrianRequest != 0U) && (pedestrianActive == 0U))
    {
        pedestrianRequest = 0U;
        pedestrianActive = 1U;
        pedestrianElapsedSeconds = 0U;
        AllTrafficRed();
        return;
    }

    if (pedestrianActive != 0U)
    {
        pedestrianElapsedSeconds++;
        AllTrafficRed();
        if (pedestrianElapsedSeconds >= PEDESTRIAN_DURATION_S)
        {
            pedestrianActive = 0U;
            pedestrianElapsedSeconds = 0U;
            HAL_GPIO_WritePin(GPIOB, WALK_LED_PIN, GPIO_PIN_RESET);
            EnterTrafficState(STATE_A_GREEN);
        }
        return;
    }

    secondsInState++;
    aGreenTime = GetStateDuration(STATE_A_GREEN, densityFactor);
    bGreenTime = GetStateDuration(STATE_B_GREEN, densityFactor);

    switch (currentState)
    {
        case STATE_A_GREEN:
            if (secondsInState >= aGreenTime)
            {
                EnterTrafficState(STATE_A_YELLOW);
            }
            break;
        case STATE_A_YELLOW:
            if (secondsInState >= 3U)
            {
                EnterTrafficState(STATE_B_GREEN);
            }
            break;
        case STATE_B_GREEN:
            if (secondsInState >= bGreenTime)
            {
                EnterTrafficState(STATE_B_YELLOW);
            }
            break;
        case STATE_B_YELLOW:
            if (secondsInState >= 3U)
            {
                EnterTrafficState(STATE_A_GREEN);
            }
            break;
        default:
            EnterTrafficState(STATE_A_GREEN);
            break;
    }
}

void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
    uint32_t now = HAL_GetTick();

    if (GPIO_Pin == PEDESTRIAN_BUTTON_PIN)
    {
        if ((emergencyActive == 0U) && (pedestrianActive == 0U) &&
            (pedestrianRequest == 0U) &&
            ((lastPedestrianButtonTick == 0U) ||
             ((now - lastPedestrianButtonTick) >= BUTTON_DEBOUNCE_MS)))
        {
            lastPedestrianButtonTick = now;
            pedestrianRequest = 1U;
            pedestrianLogPending = 1U;
            AllTrafficRed();
        }
    }
    else if (GPIO_Pin == EMERGENCY_BUTTON_PIN)
    {
        if ((lastEmergencyButtonTick == 0U) ||
            ((now - lastEmergencyButtonTick) >= BUTTON_DEBOUNCE_MS))
        {
            lastEmergencyButtonTick = now;
            emergencyActive = 1U;
            emergencyElapsedSeconds = 0U;
            pedestrianRequest = 0U;
            pedestrianActive = 0U;
            pedestrianElapsedSeconds = 0U;
            emergencyLogPending = 1U;
            HAL_GPIO_WritePin(GPIOB, WALK_LED_PIN, GPIO_PIN_RESET);
            AllTrafficRed();
        }
    }
}

/* Clock configuration copied from the supplied CubeMX-generated project. */
void SystemClock_Config(void)
{
    RCC_OscInitTypeDef RCC_OscInitStruct = {0};
    RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI | RCC_OSCILLATORTYPE_LSI;
    RCC_OscInitStruct.LSEState = RCC_LSE_OFF;
    RCC_OscInitStruct.HSIState = RCC_HSI_ON;
    RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    RCC_OscInitStruct.LSIState = RCC_LSI_ON;
    RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
    RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSI;
    RCC_OscInitStruct.PLL.PLLM = 8U;
    RCC_OscInitStruct.PLL.PLLN = 180U;
    RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;
    RCC_OscInitStruct.PLL.PLLQ = 2U;
    RCC_OscInitStruct.PLL.PLLR = 2U;

    if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
    {
        Error_Handler();
    }

    if (HAL_PWREx_EnableOverDrive() != HAL_OK)
    {
        Error_Handler();
    }

    RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
                                  RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
    RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV4;
    RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV2;

    if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_5) != HAL_OK)
    {
        Error_Handler();
    }
}

void Error_Handler(void)
{
    __disable_irq();
    while (1)
    {
        /* Stop here on a fatal HAL initialization error. */
    }
}

#ifdef USE_FULL_ASSERT
void assert_failed(uint8_t *file, uint32_t line)
{
    (void)file;
    (void)line;
}
#endif
