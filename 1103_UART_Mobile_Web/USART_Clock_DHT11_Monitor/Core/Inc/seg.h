#ifndef __SEG_H
#define __SEG_H
#include <stdint.h>

/* 6-digit common-anode display on FSMC NE3 (Bank1/Sector3, 0x68000000).
 * D[7:0] = segment code (active low), D[13:8] = digit DS1..DS6 (active low).
 */
void SEG_Init(void);
void SEG_SetTime(uint8_t h, uint8_t m, uint8_t s);
void SEG_ScanTick(void);        /* called by TIM7 ISR */

#endif
