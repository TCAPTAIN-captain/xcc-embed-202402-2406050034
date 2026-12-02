#ifndef __TIM_H
#define __TIM_H
#include "main.h"

extern TIM_HandleTypeDef htim6;
extern TIM_HandleTypeDef htim7;

void MX_TIM6_Init(void);   /* 1 Hz software clock */
void MX_TIM7_Init(void);   /* 1 kHz digit scan */

#endif
