/* Interrupt service routines.
 * USART1: byte receive / ACK transmit
 * TIM6  : 1 s software clock
 * TIM7  : 1 ms digit scan
 * EXTI15_10: PC13 DHT11 edge timestamps
 */
#include "main.h"
#include "stm32f4xx_it.h"
#include "tim.h"
#include "clock.h"
#include "seg.h"
#include "dht11.h"
#include "uart_protocol.h"

extern UART_HandleTypeDef huart1;

void NMI_Handler(void) { while (1) {} }
void HardFault_Handler(void) { while (1) {} }
void MemManage_Handler(void) { while (1) {} }
void BusFault_Handler(void) { while (1) {} }
void UsageFault_Handler(void) { while (1) {} }
void SVC_Handler(void) {}
void DebugMon_Handler(void) {}
void PendSV_Handler(void) {}

void SysTick_Handler(void)
{
    HAL_IncTick();
}

void USART1_IRQHandler(void)
{
    HAL_UART_IRQHandler(&huart1);
}

void TIM6_DAC_IRQHandler(void)
{
    if (__HAL_TIM_GET_FLAG(&htim6, TIM_FLAG_UPDATE) != RESET) {
        __HAL_TIM_CLEAR_IT(&htim6, TIM_IT_UPDATE);
        Clock_Tick();
    }
}

void TIM7_IRQHandler(void)
{
    if (__HAL_TIM_GET_FLAG(&htim7, TIM_FLAG_UPDATE) != RESET) {
        __HAL_TIM_CLEAR_IT(&htim7, TIM_IT_UPDATE);
        SEG_ScanTick();
    }
}

void EXTI15_10_IRQHandler(void)
{
    if (__HAL_GPIO_EXTI_GET_IT(GPIO_PIN_13) != RESET) {
        __HAL_GPIO_EXTI_CLEAR_IT(GPIO_PIN_13);
        DHT11_EdgeIRQ();
    }
}
