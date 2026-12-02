/* Software clock: TIM6 advances hh:mm:ss. No RTC, midnight keeps date/weekday. */
#include "clock.h"
#include "main.h"

volatile DateTime_t g_dt;

/* Default date/time restored after every reset (not retained across power-off). */
void Clock_Init(void)
{
    g_dt.year = 26;
    g_dt.mon  = 11;
    g_dt.day  = 28;
    g_dt.week = 6;
    g_dt.hour = 10;
    g_dt.min  = 10;
    g_dt.sec  = 4;
}

uint8_t Clock_DaysInMonth(uint8_t y, uint8_t m)
{
    static const uint8_t dm[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (m < 1 || m > 12) return 0;
    if (m == 2) {
        uint16_t full = (uint16_t)(2000u + y);
        if ((full % 4u == 0u) && ((full % 100u != 0u) || (full % 400u == 0u)))
            return 29;
    }
    return dm[m - 1];
}

uint8_t Clock_Validate(const uint8_t *p)
{
    if (p == 0) return 0;
    if (p[1] < 1 || p[1] > 12) return 0;                 /* month */
    if (p[2] < 1 || p[2] > Clock_DaysInMonth(p[0], p[1])) return 0;
    if (p[3] < 1 || p[3] > 7) return 0;                   /* weekday checked before array use */
    if (p[4] > 23 || p[5] > 59 || p[6] > 59) return 0;    /* hh/mm/ss */
    return 1;
}

void Clock_Apply(const uint8_t *p)
{
    DateTime_t t;
    t.year = p[0]; t.mon = p[1]; t.day = p[2]; t.week = p[3];
    t.hour = p[4]; t.min = p[5]; t.sec = p[6];

    /* Short critical section: one consistent snapshot for display and TIM6. */
    __disable_irq();
    g_dt = t;
    __enable_irq();
}

void Clock_Tick(void)
{
    DateTime_t t = g_dt;
    if (++t.sec > 59) {
        t.sec = 0;
        if (++t.min > 59) {
            t.min = 0;
            if (++t.hour > 23) {
                t.hour = 0;              /* date and weekday intentionally unchanged */
            }
        }
    }
    g_dt = t;
}
