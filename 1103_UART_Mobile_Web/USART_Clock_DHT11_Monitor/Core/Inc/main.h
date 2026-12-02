/* USER CODE BEGIN Header */
/**
  * @file           main.h
  * @brief          Common defines - USART Clock + DHT11 Monitor (STM32F407ZET6)
  */
/* USER CODE END Header */
#ifndef __MAIN_H
#define __MAIN_H

#ifdef __cplusplus
extern "C" {
#endif

#include "stm32f4xx_hal.h"

/* Keys: PE0 = hour, PE1 = minute, PE2 = second. Active LOW (pull-up). */
#define KEY_HOUR_Pin   GPIO_PIN_0
#define KEY_HOUR_Port  GPIOE
#define KEY_MIN_Pin    GPIO_PIN_1
#define KEY_MIN_Port   GPIOE
#define KEY_SEC_Pin    GPIO_PIN_2
#define KEY_SEC_Port   GPIOE

#define USART1_TX_Pin GPIO_PIN_9
#define USART1_TX_GPIO_Port GPIOA
#define USART1_RX_Pin GPIO_PIN_10
#define USART1_RX_GPIO_Port GPIOA

void Error_Handler(void);

#ifdef __cplusplus
}
#endif
#endif /* __MAIN_H */
