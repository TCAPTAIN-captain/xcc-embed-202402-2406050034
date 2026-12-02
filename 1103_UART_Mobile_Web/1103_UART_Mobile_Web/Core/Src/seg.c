/* 6-digit common-anode LED display, latched by two 74HC573 on FSMC NE3.
 * Layout: HH.MM.SS - a decimal point is lit after the hour and after the minute.
 */
#include "seg.h"

#define SEG_ADDR  (*(volatile uint16_t *)0x68000000UL)

/* dp g f e d c b a : common-anode, 0 = segment ON */
static const uint8_t seg_font[10] = {
    0xC0, 0xF9, 0xA4, 0xB0, 0x99, 0x92, 0x82, 0xF8, 0x80, 0x90
};
#define SEG_BLANK 0xFFu
#define SEG_DP    0x7Fu   /* clear dp bit -> decimal point ON */

static uint8_t digit[6];      /* index 0 = DS1 (leftmost) */
static uint8_t dot_mask;      /* bit n -> decimal point on digit n */
static volatile uint8_t scan_pos;

void SEG_Init(void)
{
    uint8_t i;
    for (i = 0; i < 6u; i++) digit[i] = SEG_BLANK;
    dot_mask = 0;
    scan_pos = 0;
    SEG_ADDR = 0xFFFFu;       /* all digits off, all segments off */
}

void SEG_SetTime(uint8_t h, uint8_t m, uint8_t s)
{
    digit[0] = (uint8_t)(h / 10u);
    digit[1] = (uint8_t)(h % 10u);
    digit[2] = (uint8_t)(m / 10u);
    digit[3] = (uint8_t)(m % 10u);
    digit[4] = (uint8_t)(s / 10u);
    digit[5] = (uint8_t)(s % 10u);
    dot_mask = (1u << 1) | (1u << 3);
}

void SEG_ScanTick(void)
{
    uint8_t code;
    uint16_t word;

    if (scan_pos >= 6u) scan_pos = 0;
    code = (digit[scan_pos] <= 9u) ? seg_font[digit[scan_pos]] : SEG_BLANK;
    if (dot_mask & (1u << scan_pos)) code &= SEG_DP;

    /* Bits 15:14 unused (kept high, as in the board reference design).
     * D[13:8] digit latch; selected digit bit = 0 (active low). */
    word = (uint16_t)(0xFF00u & (uint16_t)~(1u << (8u + scan_pos)));
    word = (uint16_t)(word | code);
    SEG_ADDR = word;

    scan_pos++;
}
