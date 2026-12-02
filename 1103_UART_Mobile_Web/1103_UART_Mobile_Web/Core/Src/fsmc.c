/* FSMC Bank1/Sector3 -> 6-digit LED (NE3), Bank1/Sector4 -> ILI9341 (NE4).
 * 16-bit data bus, A6 = LCD RS, write operations enabled for both banks.
 */
#include "fsmc.h"

SRAM_HandleTypeDef hsram3;
SRAM_HandleTypeDef hsram4;

static void FSMC_GPIO_Init(void)
{
    GPIO_InitTypeDef g = {0};

    __HAL_RCC_FSMC_CLK_ENABLE();
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_GPIOE_CLK_ENABLE();
    __HAL_RCC_GPIOF_CLK_ENABLE();
    __HAL_RCC_GPIOG_CLK_ENABLE();

    g.Mode = GPIO_MODE_AF_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
    g.Alternate = GPIO_AF12_FSMC;

    /* D0..D15 */
    g.Pin = GPIO_PIN_14 | GPIO_PIN_15 | GPIO_PIN_0 | GPIO_PIN_1;
    HAL_GPIO_Init(GPIOD, &g);
    g.Pin = GPIO_PIN_8 | GPIO_PIN_9 | GPIO_PIN_10;
    HAL_GPIO_Init(GPIOD, &g);
    g.Pin = GPIO_PIN_7 | GPIO_PIN_8 | GPIO_PIN_9 | GPIO_PIN_10 |
            GPIO_PIN_11 | GPIO_PIN_12 | GPIO_PIN_13 | GPIO_PIN_14 | GPIO_PIN_15;
    HAL_GPIO_Init(GPIOE, &g);

    /* NOE / NWE */
    g.Pin = GPIO_PIN_4 | GPIO_PIN_5;
    HAL_GPIO_Init(GPIOD, &g);

    /* Only A6 (PF12) is needed: it drives the ILI9341 RS line.
     * PF0..PF5 are intentionally NOT configured as FSMC here - on this board
     * they are the L1..L8 LEDs. GPIO init drives them high (LED off). */
    g.Pin = GPIO_PIN_12 | GPIO_PIN_13 | GPIO_PIN_14 | GPIO_PIN_15;
    HAL_GPIO_Init(GPIOF, &g);

    /* A10..A15 */
    g.Pin = GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_3 |
            GPIO_PIN_4 | GPIO_PIN_5;
    HAL_GPIO_Init(GPIOG, &g);

    /* NE3 / NE4 */
    g.Pin = GPIO_PIN_10 | GPIO_PIN_12;
    HAL_GPIO_Init(GPIOG, &g);
}

void MX_FSMC_Init(void)
{
    FSMC_NORSRAM_TimingTypeDef timing = {0};
    FSMC_NORSRAM_TimingTypeDef ext = {0};

    FSMC_GPIO_Init();

    /* ---- NE3: 6-digit display, latched by 74HC573 ---- */
    hsram3.Instance = FSMC_NORSRAM_DEVICE;
    hsram3.Extended = FSMC_NORSRAM_EXTENDED_DEVICE;
    hsram3.Init.NSBank = FSMC_NORSRAM_BANK3;
    hsram3.Init.DataAddressMux = FSMC_DATA_ADDRESS_MUX_DISABLE;
    hsram3.Init.MemoryType = FSMC_MEMORY_TYPE_SRAM;
    hsram3.Init.MemoryDataWidth = FSMC_NORSRAM_MEM_BUS_WIDTH_16;
    hsram3.Init.BurstAccessMode = FSMC_BURST_ACCESS_MODE_DISABLE;
    hsram3.Init.WaitSignalPolarity = FSMC_WAIT_SIGNAL_POLARITY_LOW;
    hsram3.Init.WrapMode = FSMC_WRAP_MODE_DISABLE;
    hsram3.Init.WaitSignalActive = FSMC_WAIT_TIMING_BEFORE_WS;
    hsram3.Init.WriteOperation = FSMC_WRITE_OPERATION_ENABLE;
    hsram3.Init.WaitSignal = FSMC_WAIT_SIGNAL_DISABLE;
    hsram3.Init.ExtendedMode = FSMC_EXTENDED_MODE_ENABLE;
    hsram3.Init.AsynchronousWait = FSMC_ASYNCHRONOUS_WAIT_DISABLE;
    hsram3.Init.WriteBurst = FSMC_WRITE_BURST_DISABLE;
    hsram3.Init.PageSize = FSMC_PAGE_SIZE_NONE;

    /* NE3 write timing must keep data long enough for the inverted NE3 latch
     * strobe. The board paper specifies DATAST = 160; do not shorten it. */
    timing.AddressSetupTime = 0;
    timing.AddressHoldTime = 0;
    timing.DataSetupTime = 160;    /* read timing: arbitrary, kept same */
    timing.BusTurnAroundDuration = 0;
    timing.CLKDivision = 0;
    timing.DataLatency = 0;
    timing.AccessMode = FSMC_ACCESS_MODE_A;
    ext.AddressSetupTime = 0;
    ext.AddressHoldTime = 0;
    ext.DataSetupTime = 160;       /* write timing: latch hold, required */
    ext.BusTurnAroundDuration = 0;
    ext.CLKDivision = 0;
    ext.DataLatency = 0;
    ext.AccessMode = FSMC_ACCESS_MODE_A;
    if (HAL_SRAM_Init(&hsram3, &timing, &ext) != HAL_OK) Error_Handler();

    /* ---- NE4: ILI9341, mode A with separate read / write timings ---- */
    hsram4.Instance = FSMC_NORSRAM_DEVICE;
    hsram4.Extended = FSMC_NORSRAM_EXTENDED_DEVICE;
    hsram4.Init.NSBank = FSMC_NORSRAM_BANK4;
    hsram4.Init.DataAddressMux = FSMC_DATA_ADDRESS_MUX_DISABLE;
    hsram4.Init.MemoryType = FSMC_MEMORY_TYPE_SRAM;
    hsram4.Init.MemoryDataWidth = FSMC_NORSRAM_MEM_BUS_WIDTH_16;
    hsram4.Init.BurstAccessMode = FSMC_BURST_ACCESS_MODE_DISABLE;
    hsram4.Init.WaitSignalPolarity = FSMC_WAIT_SIGNAL_POLARITY_LOW;
    hsram4.Init.WrapMode = FSMC_WRAP_MODE_DISABLE;
    hsram4.Init.WaitSignalActive = FSMC_WAIT_TIMING_BEFORE_WS;
    hsram4.Init.WriteOperation = FSMC_WRITE_OPERATION_ENABLE;
    hsram4.Init.WaitSignal = FSMC_WAIT_SIGNAL_DISABLE;
    hsram4.Init.ExtendedMode = FSMC_EXTENDED_MODE_ENABLE;
    hsram4.Init.AsynchronousWait = FSMC_ASYNCHRONOUS_WAIT_DISABLE;
    hsram4.Init.WriteBurst = FSMC_WRITE_BURST_DISABLE;
    hsram4.Init.PageSize = FSMC_PAGE_SIZE_NONE;

    timing.AddressSetupTime = 15;  /* read */
    timing.DataSetupTime = 59;
    timing.AccessMode = FSMC_ACCESS_MODE_A;
    ext.AddressSetupTime = 9;      /* write */
    ext.AddressHoldTime = 0;
    ext.DataSetupTime = 8;
    ext.AccessMode = FSMC_ACCESS_MODE_A;
    if (HAL_SRAM_Init(&hsram4, &timing, &ext) != HAL_OK) Error_Handler();
}
