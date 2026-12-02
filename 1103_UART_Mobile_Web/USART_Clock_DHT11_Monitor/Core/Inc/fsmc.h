#ifndef __FSMC_H
#define __FSMC_H
#include "main.h"

extern SRAM_HandleTypeDef hsram3;   /* NE3: 6-digit LED display */
extern SRAM_HandleTypeDef hsram4;   /* NE4: ILI9341 LCD */

void MX_FSMC_Init(void);

#endif
