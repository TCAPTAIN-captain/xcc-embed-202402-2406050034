/* USART Clock + DHT11 Monitor  -  STM32F407ZET6, HAL, CubeMX + Keil
 *
 * USART1 115200 8N1 PA9/PA10: receive fixed 7-byte date/time, emit text lines
 * BOOT / ENV / ERR / ACK / TIME.  ACK is text, not the old binary counter.
 * TIM6: 1 s software clock. TIM7: 2 kHz 6-digit LED scan (highest priority).
 * PE0/PE1/PE2: adjust hour / minute / second.
 * PC13: DHT11 single wire (open drain + external pull-up), DWT edge capture.
 * FSMC NE4: ILI9341 LCD 320x240; FSMC NE3: 6-digit common-anode LED display.
 *
 * Display policy: the two backgrounds and the title are drawn once. Later
 * updates touch only the changed text field, so neither the LCD nor the
 * 7-segment display flashes.
 */
#include "main.h"
#include "gpio.h"
#include "fsmc.h"
#include "usart.h"
#include "tim.h"
#include "lcd.h"
#include "seg.h"
#include "clock.h"
#include "dht11.h"
#include "uart_protocol.h"
#include <stdio.h>
#include <string.h>

static const char *WeekName[7] = {
    "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"
};
#define LCD_TITLE "USART Clock + DHT11 Monitor"

/* Last known good DHT11 reading. Failures never overwrite it. */
static uint8_t dht_humi_i, dht_humi_d, dht_temp_i, dht_temp_d;
static uint8_t dht_have_data;
static uint32_t lcd_tick;

/* Shadow copies: a field is rewritten only when its text really changes. */
static char sh_time[16], sh_date[48], sh_temp[24], sh_humi[28], sh_status[32];
static uint8_t sh_valid;

/* Last values pushed to the 7-segment display. */
static uint8_t seg_h = 0xFFu, seg_m = 0xFFu, seg_s = 0xFFu;

/* Telemetry: one ENV/ERR line per completed DHT11 conversion attempt. */
static uint32_t last_dht_attempts = 0u;
static uint16_t env_seq = 0u;

void SystemClock_Config(void);

int fputc(int ch, FILE *f)
{
    uint8_t d = (uint8_t)ch;
    HAL_UART_Transmit(&huart1, &d, 1, 0xFFFF);
    return ch;
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART1) {
        UART_Protocol_RxByte(g_rx_byte);
        HAL_UART_Receive_IT(&huart1, (uint8_t *)&g_rx_byte, 1);  /* always re-arm */
    }
}

static void Key_Process(void)
{
    static uint8_t prev[3] = {1, 1, 1};
    static uint32_t last[3] = {0, 0, 0};
    static const uint16_t pins[3] = {KEY_HOUR_Pin, KEY_MIN_Pin, KEY_SEC_Pin};
    uint32_t now = HAL_GetTick();
    uint8_t i;

    for (i = 0; i < 3u; i++) {
        uint8_t down = (HAL_GPIO_ReadPin(GPIOE, pins[i]) == GPIO_PIN_RESET) ? 1u : 0u;
        if (down && !prev[i] && (uint32_t)(now - last[i]) >= 150u) {
            __disable_irq();
            if (i == 0u) g_dt.hour = (uint8_t)((g_dt.hour + 1u) % 24u);
            else if (i == 1u) g_dt.min = (uint8_t)((g_dt.min + 1u) % 60u);
            else g_dt.sec = (uint8_t)((g_dt.sec + 1u) % 60u);
            __enable_irq();
            last[i] = now;
        }
        prev[i] = down;
    }
}

static uint16_t CenterX(const char *s, uint8_t scale)
{
    uint16_t w = LCD_TextWidth(s, scale);
    return (uint16_t)((LCD_W > w) ? ((LCD_W - w) / 2u) : 0u);
}

static uint16_t CenterXTight(const char *s, uint8_t scale)
{
    uint16_t w = LCD_TextWidthTight(s, scale);
    return (uint16_t)((LCD_W > w) ? ((LCD_W - w) / 2u) : 0u);
}

/* Draw background and title exactly once, right after LCD_Init(). */
static void LCD_DrawStatic(void)
{
    LCD_Fill(0, 0, LCD_W - 1, LCD_SPLIT - 1, LCD_WHITE);
    LCD_Fill(0, LCD_SPLIT, LCD_W - 1, LCD_H - 1, LCD_BLUE);
    /* Full title at scale 2 with normal spacing would be 322 px wide;
     * tight spacing keeps all 27 characters inside 320 px, as in the sample. */
    LCD_ShowStringTight(CenterXTight(LCD_TITLE, 2), 24,
                        LCD_TITLE, 2, LCD_NAVY, LCD_WHITE);
}

/* Rewrite one text field only if its content changed. */
static void LCD_UpdateField(char *shadow, uint16_t shadow_size,
                            uint16_t x, uint16_t y, uint8_t scale,
                            uint16_t bx0, uint16_t by0,
                            uint16_t bx1, uint16_t by1,
                            uint16_t bg, uint16_t fg, const char *text)
{
    if (sh_valid && strcmp(shadow, text) == 0) return;
    LCD_Fill(bx0, by0, bx1, by1, bg);
    LCD_ShowString(x, y, text, scale, fg, bg);
    strncpy(shadow, text, (size_t)(shadow_size - 1u));
    shadow[shadow_size - 1u] = '\0';
}

static void LCD_Refresh(void)
{
    char buf[80];
    uint8_t wi = (g_dt.week >= 1u && g_dt.week <= 7u) ? (uint8_t)(g_dt.week - 1u) : 0u;

    (void)snprintf(buf, sizeof(buf), "%02u:%02u:%02u",
                   (unsigned)g_dt.hour, (unsigned)g_dt.min, (unsigned)g_dt.sec);
    /* Fixed green plate: no size change, no clearing of the whole screen. */
    LCD_UpdateField(sh_time, sizeof(sh_time),
                    82, 64, 4, 78, 62, 270, 95, LCD_GREEN, LCD_NAVY, buf);

    (void)snprintf(buf, sizeof(buf), "%04u-%02u-%02u  %s",
                   (unsigned)(2000u + g_dt.year), (unsigned)g_dt.mon,
                   (unsigned)g_dt.day, WeekName[wi]);
    LCD_UpdateField(sh_date, sizeof(sh_date),
                    24, 100, 2, 22, 98, 296, 116, LCD_WHITE, LCD_NAVY, buf);

    if (dht_have_data)
        (void)snprintf(buf, sizeof(buf), "Temp: %u.%u C",
                       (unsigned)dht_temp_i, (unsigned)dht_temp_d);
    else
        (void)strcpy(buf, "Temp: --.- C");
    LCD_UpdateField(sh_temp, sizeof(sh_temp),
                    24, 120, 3, 22, 118, 288, 144, LCD_BLUE, LCD_WHITE, buf);

    if (dht_have_data)
        (void)snprintf(buf, sizeof(buf), "Humi: %u.%u %%RH",
                       (unsigned)dht_humi_i, (unsigned)dht_humi_d);
    else
        (void)strcpy(buf, "Humi: --.- %RH");
    LCD_UpdateField(sh_humi, sizeof(sh_humi),
                    24, 144, 3, 22, 142, 296, 168, LCD_BLUE, LCD_WHITE, buf);

    /* The sample shows only OK / ERROR. Failures are still counted internally
     * in dht11.failures, but not printed on the LCD. */
    if (dht11.status == 0u && dht11.valid)
        (void)strcpy(buf, "DHT11: OK");
    else
        (void)strcpy(buf, "DHT11: ERROR");
    LCD_UpdateField(sh_status, sizeof(sh_status),
                    24, 208, 2, 22, 206, 296, 225, LCD_BLUE, LCD_WHITE, buf);
}

int main(void)
{
    HAL_Init();
    SystemClock_Config();

    MX_GPIO_Init();
    MX_FSMC_Init();
    MX_USART1_UART_Init();
    MX_TIM6_Init();
    MX_TIM7_Init();

    Clock_Init();
    SEG_Init();
    LCD_Init();
    LCD_DrawStatic();          /* background + title: once only */
    DHT11_Init();
    UART_Protocol_Init();

    HAL_TIM_Base_Start_IT(&htim6);
    HAL_TIM_Base_Start_IT(&htim7);

    lcd_tick = HAL_GetTick();
    LCD_Refresh();             /* force all fields on first pass */
    sh_valid = 1u;

    while (1) {
        UART_Protocol_Process();   /* queue -> 7-byte packet -> validated commit */
        UART_Protocol_FlushTx();   /* ACK bytes, non-blocking */
        Key_Process();
        DHT11_Task();              /* non-blocking; >=2 s between conversions */

        /* Report once per conversion, not once per main-loop pass. */
        if (dht11.attempts != last_dht_attempts) {
            last_dht_attempts = dht11.attempts;
            if (dht11.status == 0u && dht11.valid) {
                dht_humi_i = dht11.raw[0];
                dht_humi_d = dht11.raw[1];
                dht_temp_i = dht11.raw[2];
                dht_temp_d = (uint8_t)(dht11.raw[3] & 0x0Fu);
                dht_have_data = 1u;
                if (env_seq != 0xFFFFu) env_seq++;
                UART_Protocol_SendEnv(env_seq, dht_temp_i, dht_temp_d,
                                      dht_humi_i, dht_humi_d);
            } else {
                UART_Protocol_SendErr(dht11.status == 0u ? 1u : dht11.status);
            }
        }

        /* Push to the display only when the time actually changed, and keep
         * the six bytes consistent from the scan ISR's point of view. */
        if (g_dt.hour != seg_h || g_dt.min != seg_m || g_dt.sec != seg_s) {
            __disable_irq();
            SEG_SetTime(g_dt.hour, g_dt.min, g_dt.sec);
            __enable_irq();
            seg_h = g_dt.hour;
            seg_m = g_dt.min;
            seg_s = g_dt.sec;
        }

        /* 10 Hz check, but each field is written only on change. */
        if ((uint32_t)(HAL_GetTick() - lcd_tick) >= 100u) {
            lcd_tick = HAL_GetTick();
            LCD_Refresh();
        }
    }
}

void SystemClock_Config(void)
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
    RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;
    RCC_OscInitStruct.PLL.PLLQ = 4;
    if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK) Error_Handler();

    RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
                                  RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
    RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV4;
    RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV2;
    if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_5) != HAL_OK) Error_Handler();
}

void Error_Handler(void)
{
    __disable_irq();
    while (1) {}
}
