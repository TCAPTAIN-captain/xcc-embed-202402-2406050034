/*==============================================================================
 * main.c —— PWM 调光与按键控制呼吸灯实验（STM32F407ZET6 / HAL 库）
 *
 * 功能：
 *   PA0/PE0 按键 K1 切换 LED 工作模式：常亮 -> 闪烁 -> 呼吸 -> 常亮 ...
 *   PF6 (TIM10_CH1) 输出 PWM 控制 LED 亮度。
 *
 *   TIM6  : 84 MHz / (83+1) / (999+1) = 1 kHz，作为 1 ms 软件时基。
 *   TIM10 : 168 MHz / (20+1) / (799+1) ≈ 10 kHz PWM。
 *   输出极性为 LOW（见 tim.c）：CCR 越大，低电平占空比越大，
 *   共阳极（低电平点亮）LED 越亮。
 *
 * 说明：外设初始化统一使用 CubeMX 生成的 gpio.c / tim.c，
 *       本文件只负责应用逻辑，避免重复定义 MX_xxx_Init()。
 *============================================================================*/

#include "main.h"
#include "gpio.h"
#include "tim.h"

/*---------------- 应用参数 ----------------*/
#define BREATH_CCR_MAX       800u   /* 呼吸灯最大 CCR（不超过 ARR=799 时取 800 即满占空比）*/
#define BREATH_STEP          4u     /* 每 5 ms 改变 4，约 2 s 完成一个呼吸周期 */
#define BREATH_INTERVAL_MS   5u
#define BLINK_INTERVAL_MS    500u
#define KEY_DEBOUNCE_MS      20u

typedef enum { MODE_CONST = 0, MODE_BLINK = 1, MODE_BREATH = 2 } LedMode_t;
typedef enum { KEY_IDLE = 0, KEY_PRESS_DEB, KEY_PRESSED, KEY_RELEASE_DEB } KeyState_t;

/*---------------- 中断中修改、主循环中读取的变量 ----------------*/
static volatile uint32_t s_ms_tick   = 0u;   /* TIM6 每 1 ms 加 1 */
static volatile uint8_t  s_key_event = 0u;   /* EXTI0 下降沿置位 */

/*---------------- 主循环使用的状态 ----------------*/
static uint32_t  s_last_tick   = 0u;
static uint32_t  s_effect_tick = 0u;
static LedMode_t s_mode        = MODE_CONST;
static uint16_t  s_ccr         = BREATH_CCR_MAX;
static int8_t    s_dir         = 1;
static uint8_t   s_blink_high  = 0u;
static uint8_t   s_auto_enable = 1u;
static KeyState_t s_key_state  = KEY_IDLE;
static uint16_t   s_key_cnt    = 0u;

/*==================== 内部函数 ====================*/

/* 取出并清除按键事件（关中断保护，避免丢失） */
static uint8_t Key_TakeEvent(void)
{
    uint8_t ev;
    __disable_irq();
    ev = s_key_event;
    s_key_event = 0u;
    __enable_irq();
    return ev;
}

/* 设置 PWM 占空比 */
static void WriteCCR(uint16_t ccr)
{
    s_ccr = ccr;
    __HAL_TIM_SET_COMPARE(&htim10, TIM_CHANNEL_1, s_ccr);
}

/* 切换模式后重置状态 */
static void ResetEffect(void)
{
    s_effect_tick = s_ms_tick;
    s_blink_high = 0u;
    if (s_mode == MODE_CONST)      WriteCCR(BREATH_CCR_MAX);
    else if (s_mode == MODE_BLINK) WriteCCR(0u);
    else { s_dir = 1; WriteCCR(0u); }
}

static void APP_SetMode(LedMode_t mode)
{
    s_mode = mode;
    ResetEffect();
}

/* 按键消抖处理：每 1 ms 调用一次，20 ms 确认一次有效按下 */
static void Key_Process(void)
{
    uint8_t pin_low = (HAL_GPIO_ReadPin(K1_GPIO_Port, K1_Pin) == GPIO_PIN_RESET);

    switch (s_key_state)
    {
    case KEY_IDLE:
        if (Key_TakeEvent()) { s_key_cnt = 0u; s_key_state = KEY_PRESS_DEB; }
        break;
    case KEY_PRESS_DEB:
        if (pin_low) {
            if (++s_key_cnt >= KEY_DEBOUNCE_MS) {
                APP_SetMode((LedMode_t)((s_mode + 1u) % 3u));
                s_key_cnt = 0u;
                s_key_state = KEY_PRESSED;
            }
        } else { s_key_cnt = 0u; s_key_state = KEY_IDLE; }
        break;
    case KEY_PRESSED:
        if (!pin_low) { s_key_cnt = 0u; s_key_state = KEY_RELEASE_DEB; }
        break;
    case KEY_RELEASE_DEB:
        if (!pin_low) {
            if (++s_key_cnt >= KEY_DEBOUNCE_MS) { s_key_cnt = 0u; s_key_state = KEY_IDLE; }
        } else { s_key_cnt = 0u; s_key_state = KEY_PRESSED; }
        break;
    default:
        s_key_state = KEY_IDLE;
        break;
    }
}

/* LED 效果处理：常亮 / 闪烁 / 呼吸，均为非阻塞方式 */
static void LedEffect_Process(void)
{
    if (!s_auto_enable) return;

    switch (s_mode)
    {
    case MODE_CONST:
        break;
    case MODE_BLINK:
        if ((s_ms_tick - s_effect_tick) >= BLINK_INTERVAL_MS) {
            s_effect_tick = s_ms_tick;
            s_blink_high = !s_blink_high;
            WriteCCR(s_blink_high ? BREATH_CCR_MAX : 0u);
        }
        break;
    case MODE_BREATH:
        if ((s_ms_tick - s_effect_tick) >= BREATH_INTERVAL_MS) {
            s_effect_tick = s_ms_tick;
            if (s_dir > 0) {
                if (s_ccr + BREATH_STEP >= BREATH_CCR_MAX) { WriteCCR(BREATH_CCR_MAX); s_dir = -1; }
                else WriteCCR((uint16_t)(s_ccr + BREATH_STEP));
            } else {
                if (s_ccr <= BREATH_STEP) { WriteCCR(0u); s_dir = 1; }
                else WriteCCR((uint16_t)(s_ccr - BREATH_STEP));
            }
        }
        break;
    default:
        break;
    }
}

/*==================== 系统时钟配置 ====================*/
static void SystemClock_Config(void)
{
    RCC_OscInitTypeDef RCC_OscInitStruct = {0};
    RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    RCC_OscInitStruct.HSEState = RCC_HSE_ON;
    RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
    RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    RCC_OscInitStruct.PLL.PLLM = 8;
    RCC_OscInitStruct.PLL.PLLN = 336;
    RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;   /* SYSCLK = 168 MHz */
    RCC_OscInitStruct.PLL.PLLQ = 7;               /* USB 48 MHz */
    if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK) Error_Handler();

    RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK
                                | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;     /* HCLK  168 MHz */
    RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV4;      /* PCLK1  42 MHz -> TIM6  84 MHz */
    RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV2;      /* PCLK2  84 MHz -> TIM10 168 MHz */
    if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_5) != HAL_OK) Error_Handler();
}

/*==================== 主函数 ====================*/
int main(void)
{
    HAL_Init();
    SystemClock_Config();

    MX_GPIO_Init();    /* gpio.c：PE0 配置为下降沿 EXTI，内部上拉 */
    MX_TIM6_Init();    /* tim.c ：1 ms 时基定时器 */
    MX_TIM10_Init();   /* tim.c ：PF6/TIM10_CH1 PWM 输出 */

    s_auto_enable = 1u;
    s_last_tick = s_ms_tick;
    APP_SetMode(MODE_CONST);

    HAL_TIM_Base_Start_IT(&htim6);
    HAL_TIM_PWM_Start(&htim10, TIM_CHANNEL_1);

    while (1)
    {
        /* 每 1 ms 处理一次按键与灯光效果，不使用 HAL_Delay 阻塞 */
        if (s_ms_tick == s_last_tick) continue;
        s_last_tick = s_ms_tick;
        Key_Process();
        LedEffect_Process();
    }
}

/*==================== 中断回调 ====================*/
void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
    if (GPIO_Pin == K1_Pin) s_key_event = 1u;   /* 只记录事件，消抖在主循环完成 */
}

void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == TIM6) s_ms_tick++;     /* 1 ms 时基 */
}

/*==================== 错误处理 ====================*/
void Error_Handler(void)
{
    __disable_irq();
    while (1) { }
}

#ifdef USE_FULL_ASSERT
void assert_failed(uint8_t *file, uint32_t line)
{
    (void)file; (void)line;
}
#endif
