#ifndef __UART_PROTOCOL_H
#define __UART_PROTOCOL_H

#include <stdint.h>

/* USART1 text telemetry protocol (115200/8N1, PA9/PA10):
 *   BOOT,name,V2\n          emitted once at start-up
 *   ENV,seq,temp,humi,OK\n  one line per valid DHT11 sample
 *   ERR,DHT11,code\n        one line per failed conversion
 *   ACK,n\n                 one line per received byte (n = accumulated counter)
 *   TIME,OK\n / TIME,INVALID\n  result of every completed 7-byte date packet
 *
 * The 7-byte downlink is unchanged:
 *   [year-2000, month, day, weekday(1..7), hour, min, sec]
 * No header, no length, no checksum, no CRLF.  Grouping uses a separate
 * position counter; ACK counter is never used to decide field placement.
 */
void UART_Protocol_Init(void);
void UART_Protocol_RxByte(uint8_t b);   /* called from HAL_UART_RxCpltCallback */
void UART_Protocol_Process(void);       /* group bytes -> validate -> commit -> TIME line */
void UART_Protocol_FlushTx(void);       /* non-blocking line transmission */
void UART_Protocol_SendEnv(uint16_t seq, uint8_t temp_i, uint8_t temp_d,
                           uint8_t humi_i, uint8_t humi_d);
void UART_Protocol_SendErr(uint8_t code);

extern volatile uint8_t  g_rx_byte;
extern volatile uint16_t g_ack;          /* accumulated byte counter */
extern volatile uint8_t  g_last_packet_ok;
extern volatile uint8_t  g_packets_ok;
extern volatile uint8_t  g_packets_rejected;

#endif
