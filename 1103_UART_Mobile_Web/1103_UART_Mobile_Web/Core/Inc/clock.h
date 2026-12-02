#ifndef __CLOCK_H
#define __CLOCK_H
#include <stdint.h>

typedef struct {
    uint8_t year;   /* 0..99 -> 2000..2099 */
    uint8_t mon;    /* 1..12 */
    uint8_t day;    /* 1..31 */
    uint8_t week;   /* 1=Monday .. 7=Sunday */
    uint8_t hour;   /* 0..23 */
    uint8_t min;    /* 0..59 */
    uint8_t sec;    /* 0..59 */
} DateTime_t;

extern volatile DateTime_t g_dt;

void Clock_Init(void);
void Clock_Tick(void);                       /* called by TIM6 ISR, once per second */
uint8_t Clock_Validate(const uint8_t *p);    /* 1 = legal 7-byte packet */
void Clock_Apply(const uint8_t *p);          /* atomic commit of a legal packet */
uint8_t Clock_DaysInMonth(uint8_t y, uint8_t m);

#endif
