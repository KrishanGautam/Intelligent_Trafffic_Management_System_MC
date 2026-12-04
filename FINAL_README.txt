STM32F446RE TRAFFIC CONTROLLER — FINAL PROJECT NOTES

Project: MC_Project_Phase1
Target: NUCLEO-F446RE / STM32F446RETx

1) SOURCE INTEGRATION
   Core/Src/main.c contains the application logic (traffic sequence, ADC density
   input, I2C LCD, USART2 logs, pedestrian and emergency EXTI handling).
   Core/Src/adc.c and MC_Project_Phase1.ioc have the ADC sample time set to
   84 cycles for the potentiometer input.

2) PIN MAP EXPECTED BY THE APPLICATION
   PB0 = Road A green LED
   PB1 = Road A yellow LED
   PB2 = Road A red LED
   PB3 = Road B green LED
   PB4 = Road B yellow LED
   PB5 = Road B red LED
   PB6 = pedestrian walk LED
   PB7 = emergency indicator LED
   PB8 = I2C1 SCL (LCD)
   PB9 = I2C1 SDA (LCD)
   PA0 = ADC1_IN0 (density potentiometer)
   PA2 = USART2 TX
   PA3 = USART2 RX
   PC13 = onboard USER button, rising edge/pull-down
   PB10 = external emergency button wired to GND, falling edge/pull-up

3) TIMER
   TIM6 is configured for a nominal 1-second interrupt with PSC=8999 and ARR=9999
   when TIM6 clock = 90 MHz (SYSCLK 180 MHz, APB1 divider /4, APB timer clock doubled).

4) LCD
   The application uses a local, non-blocking-on-failure PCF8574 16x2 LCD driver
   in main.c. It assumes I2C address 0x27 and backpack bit mapping RS=P0, EN=P2,
   backlight=P3, data=D4..D7 on P4..P7. If your backpack differs, change the
   constants near the top of main.c. If LCD detection fails, traffic control and
   UART logging continue.

5) RTC
   This traffic application logs uptime through HAL_GetTick(); it intentionally
   does not call MX_RTC_Init(). The currently generated rtc.c enables alarms and
   a zero-count wake-up timer that this application does not need.

6) BUILD
   Open/import the MC_Project_Phase1 folder in STM32CubeIDE. Run Project > Clean,
   then Build Project. The Debug directory was removed from this archive to avoid
   carrying stale object files and an old ELF from before this main.c was integrated.

The source was syntax-checked against the project's STM32 HAL/CMSIS headers with
host GCC. The ARM cross-compiler was not available in this environment, so a full
STM32 link/flash test and physical-board test have not been performed here.
