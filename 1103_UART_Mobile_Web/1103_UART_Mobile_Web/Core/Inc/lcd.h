#ifndef __LCD_H
#define __LCD_H
#include <stdint.h>

#define LCD_W 320u
#define LCD_H 240u
#define LCD_SPLIT 118u

#define LCD_WHITE 0xFFFFu
#define LCD_BLUE  0x001Fu
#define LCD_GREEN 0x07E0u
#define LCD_NAVY  0x0010u
#define LCD_BLACK 0x0000u

void LCD_Init(void);
void LCD_Fill(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t color);
void LCD_ShowString(uint16_t x, uint16_t y, const char *s, uint8_t scale,
                    uint16_t fg, uint16_t bg);
/* Same font, no gap between characters (used for the long title). */
void LCD_ShowStringTight(uint16_t x, uint16_t y, const char *s, uint8_t scale,
                         uint16_t fg, uint16_t bg);
uint16_t LCD_TextWidth(const char *s, uint8_t scale);
uint16_t LCD_TextWidthTight(const char *s, uint8_t scale);

#endif
