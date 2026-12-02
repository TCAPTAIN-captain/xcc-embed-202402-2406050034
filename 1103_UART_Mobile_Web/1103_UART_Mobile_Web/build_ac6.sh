#!/usr/bin/env bash
# Direct ARM Compiler 6 build (Keil command line UV4 is not required).
set -e
ROOT="$(cd "$(dirname "$0")" && pwd)"
AC6="D:/QY/ARM/ARMCLANG/bin"
OUT="$ROOT/build"
mkdir -p "$OUT"

CFLAGS=(--target=arm-arm-none-eabi -mcpu=cortex-m4 -mfpu=fpv4-sp-d16 -mfloat-abi=hard
        -std=c11 -O2 -g -ffunction-sections -fdata-sections
        -DUSE_HAL_DRIVER -DSTM32F407xx
        -I"$ROOT/Core/Inc"
        -I"$ROOT/Drivers/STM32F4xx_HAL_Driver/Inc"
        -I"$ROOT/Drivers/STM32F4xx_HAL_Driver/Inc/Legacy"
        -I"$ROOT/Drivers/CMSIS/Device/ST/STM32F4xx/Include"
        -I"$ROOT/Drivers/CMSIS/Include")

OBJS=()
compile() {
  local src="$1"
  local base="${src##*/}"
  local obj="$OUT/${base%.c}.o"
  "$AC6/armclang.exe" "${CFLAGS[@]}" -c "$src" -o "$obj"
  OBJS+=("$obj")
}

for f in main gpio fsmc usart tim stm32f4xx_it stm32f4xx_hal_msp system_stm32f4xx \
         clock uart_protocol seg lcd dht11; do
  compile "$ROOT/Core/Src/$f.c"
done
for f in stm32f4xx_ll_fsmc stm32f4xx_hal_sram stm32f4xx_hal_rcc stm32f4xx_hal_rcc_ex \
         stm32f4xx_hal_flash stm32f4xx_hal_flash_ex stm32f4xx_hal_flash_ramfunc \
         stm32f4xx_hal_gpio stm32f4xx_hal_dma stm32f4xx_hal_dma_ex \
         stm32f4xx_hal_pwr stm32f4xx_hal_pwr_ex stm32f4xx_hal_cortex \
         stm32f4xx_hal stm32f4xx_hal_exti stm32f4xx_hal_uart \
         stm32f4xx_hal_tim stm32f4xx_hal_tim_ex; do
  compile "$ROOT/Drivers/STM32F4xx_HAL_Driver/Src/$f.c"
done

"$AC6/armasm.exe" --cpu=Cortex-M4.fp -I"$ROOT/Core/Inc" \
  "$ROOT/MDK-ARM/startup_stm32f407xx.s" -o "$OUT/startup.o"
OBJS+=("$OUT/startup.o")

"$AC6/armlink.exe" --cpu=Cortex-M4.fp --entry=Reset_Handler --remove \
  --scatter "$ROOT/MDK-ARM/USART_Clock_DHT11_Monitor/USART_Clock_DHT11_Monitor.sct" \
  --libpath "D:/QY/ARM/ARMCLANG/lib" \
  --map --list "$OUT/link.map" \
  -o "$OUT/firmware.axf" "${OBJS[@]}"

"$AC6/fromelf.exe" --i32combined --output "$OUT/firmware.hex" "$OUT/firmware.axf"
"$AC6/fromelf.exe" --bin --output "$OUT/firmware.bin" "$OUT/firmware.axf"
echo "BUILD OK: $OUT/firmware.hex"
