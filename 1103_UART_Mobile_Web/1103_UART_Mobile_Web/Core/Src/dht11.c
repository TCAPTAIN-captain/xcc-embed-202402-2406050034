/* Chapter 17 single-wire protocol, asynchronous adaptation for Chapter 11.
 * PC13 open drain, external R25 pull-up. No interrupt masking or busy waits.
 * DWT timestamps edges; first high pulse is sensor response, next 40 are data.
 */
#include "dht11.h"

volatile DHT11_State dht11;
static volatile uint32_t pulses[41], rise;
static volatile uint8_t count, armed, saw_rise, saw_low;
static uint8_t phase;
static uint32_t stamp;

#define DQ_OUT (*(volatile uint32_t *)(0x42000000UL + ((GPIOC_BASE + 0x14UL - 0x40000000UL) * 32UL) + 13UL * 4UL))

void DHT11_Init(void)
{
    GPIO_InitTypeDef g = {0};

    dht11.attempts = 0;
    dht11.successes = 0;
    dht11.failures = 0;
    dht11.valid = 0;
    dht11.status = 1;                 /* unknown / error until first good packet */
    for (uint8_t i = 0; i < 5u; i++) dht11.raw[i] = 0;

    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_SYSCFG_CLK_ENABLE();
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    DQ_OUT = 1;
    g.Pin = GPIO_PIN_13;
    g.Mode = GPIO_MODE_OUTPUT_OD;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOC, &g);

    HAL_NVIC_SetPriority(EXTI15_10_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(EXTI15_10_IRQn);

    stamp = HAL_GetTick();            /* power-on wait >= 2 s starts here */
}

void DHT11_EdgeIRQ(void)
{
    uint32_t now = DWT->CYCCNT;
    if (!armed) return;
    if (GPIOC->IDR & GPIO_PIN_13) {
        if (saw_low) { rise = now; saw_rise = 1; }
    } else {
        saw_low = 1;
        if (saw_rise && count < 41u) { pulses[count++] = now - rise; saw_rise = 0; }
    }
}

void DHT11_Task(void)
{
    uint32_t now = HAL_GetTick();

    if (phase == 0u) {
        if ((uint32_t)(now - stamp) < 2100u) return;     /* >= 2 s between reads */
        GPIO_InitTypeDef g = {0};
        EXTI->IMR &= ~GPIO_PIN_13;
        armed = 0;
        DQ_OUT = 0;                                       /* start pulse (low) */
        g.Pin = GPIO_PIN_13;
        g.Mode = GPIO_MODE_OUTPUT_OD;
        g.Speed = GPIO_SPEED_FREQ_LOW;
        HAL_GPIO_Init(GPIOC, &g);
        stamp = now;
        phase = 1;
        dht11.attempts++;
        return;
    }

    if (phase == 1u) {
        if ((uint32_t)(now - stamp) < 20u) return;        /* keep low >= 18 ms */
        GPIO_InitTypeDef g = {0};
        count = 0;
        saw_low = 0;
        saw_rise = 0;
        armed = 1;
        g.Pin = GPIO_PIN_13;
        g.Mode = GPIO_MODE_IT_RISING_FALLING;
        g.Pull = GPIO_NOPULL;
        __HAL_GPIO_EXTI_CLEAR_IT(GPIO_PIN_13);
        HAL_GPIO_Init(GPIOC, &g);                         /* input releases the line */
        DQ_OUT = 1;
        stamp = now;
        phase = 2;
        return;
    }

    /* phase 2: wait for 41 pulses with a 10 ms guard time */
    if (count < 41u && (uint32_t)(now - stamp) < 10u) return;
    armed = 0;
    EXTI->IMR &= ~GPIO_PIN_13;

    uint8_t raw[5] = {0, 0, 0, 0, 0};
    uint8_t status = 1;
    if (count == 41u) {
        status = 0;
        for (uint8_t i = 0; i < 40u; i++) {
            uint32_t us = pulses[i + 1] / (SystemCoreClock / 1000000UL);
            if (us < 15u || us > 100u) status = 2;
            raw[i / 8u] = (uint8_t)((raw[i / 8u] << 1) | (us > 48u ? 1u : 0u));
        }
        if ((uint8_t)(raw[0] + raw[1] + raw[2] + raw[3]) != raw[4]) status = 3;
    }

    if (status == 0u) {
        for (uint8_t i = 0; i < 5u; i++) dht11.raw[i] = raw[i];
        dht11.valid = 1;
        dht11.successes++;
    } else {
        dht11.failures++;               /* keep the last valid reading */
    }
    dht11.status = status;
    stamp = HAL_GetTick();
    phase = 0;
}
