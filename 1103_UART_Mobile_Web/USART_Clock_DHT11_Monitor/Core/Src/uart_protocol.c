/* Text telemetry over USART1 + legacy 7-byte downlink.
 *
 * Downlink: fixed 7 bytes [year-2000, month, day, weekday, hour, min, sec].
 *           No header/length/sequence/checksum/CRLF.
 * Uplink:   BOOT / ENV / ERR / ACK / TIME lines terminated by LF.
 *           Every received byte gets one text ACK line; every completed
 *           7-byte group gets exactly one TIME line, legal or illegal.
 * pos and ack are independent: ack is never used for field placement.
 */
#include "uart_protocol.h"
#include "clock.h"
#include "usart.h"
#include "main.h"
#include <stdio.h>
#include <string.h>

#define RX_QUEUE_SIZE 256u
#define TX_QUEUE_SIZE 512u
#define TX_CHUNK      64u

static uint8_t  rx_q[RX_QUEUE_SIZE];
static volatile uint16_t rx_head, rx_tail;
static uint8_t  tx_q[TX_QUEUE_SIZE];
static volatile uint16_t tx_head, tx_tail;
/* HAL_UART_Transmit_IT keeps the pointer until the transfer completes, so the
 * staging buffer must have static lifetime, not automatic (stack) lifetime. */
static uint8_t tx_stage[TX_CHUNK];

static uint8_t  packet[7];
static volatile uint8_t pos;

volatile uint8_t  g_rx_byte;
volatile uint16_t g_ack;
volatile uint8_t  g_last_packet_ok;
volatile uint8_t  g_packets_ok;
volatile uint8_t  g_packets_rejected;

static inline uint16_t dist(uint16_t head, uint16_t tail, uint16_t size)
{
    return (head >= tail) ? (uint16_t)(head - tail)
                          : (uint16_t)(size - tail + head);
}

/* Queue a whole line atomically; drop the line if there is not enough room. */
static void TX_Line(const char *s, uint16_t len)
{
    uint16_t i;

    if (len == 0u || len >= TX_QUEUE_SIZE) return;
    __disable_irq();
    if ((uint16_t)(dist(tx_head, tx_tail, TX_QUEUE_SIZE) + len) >= TX_QUEUE_SIZE) {
        __enable_irq();
        return;
    }
    for (i = 0u; i < len; i++) {
        tx_q[tx_head] = (uint8_t)s[i];
        tx_head = (uint16_t)((tx_head + 1u) % TX_QUEUE_SIZE);
    }
    __enable_irq();
}

static void TX_Str(const char *s)
{
    TX_Line(s, (uint16_t)strlen(s));
}

static void TX_Ack(uint16_t n)
{
    char buf[16];
    char rev[8];
    uint16_t len = 0u;
    uint8_t rlen = 0u;

    buf[len++] = 'A';
    buf[len++] = 'C';
    buf[len++] = 'K';
    buf[len++] = ',';
    do {
        rev[rlen++] = (char)('0' + (n % 10u));
        n = (uint16_t)(n / 10u);
    } while (n != 0u && rlen < sizeof(rev));
    while (rlen > 0u) buf[len++] = rev[--rlen];
    buf[len++] = '\n';
    TX_Line(buf, len);
}

void UART_Protocol_Init(void)
{
    rx_head = rx_tail = 0u;
    tx_head = tx_tail = 0u;
    pos = 0u;
    g_ack = 0u;
    g_last_packet_ok = 0u;
    g_packets_ok = 0u;
    g_packets_rejected = 0u;

    TX_Str("BOOT,USART_Clock_DHT11_Monitor,V2\n");
    HAL_UART_Receive_IT(&huart1, (uint8_t *)&g_rx_byte, 1);
}

void UART_Protocol_RxByte(uint8_t b)
{
    uint16_t next = (uint16_t)((rx_head + 1u) % RX_QUEUE_SIZE);

    if (next != rx_tail) {
        rx_q[rx_head] = b;
        __DMB();
        rx_head = next;
    }

    /* Count every received byte, even if the RX queue overflowed. */
    g_ack = (uint16_t)(g_ack + 1u);
    TX_Ack(g_ack);
}

void UART_Protocol_Process(void)
{
    while (dist(rx_head, rx_tail, RX_QUEUE_SIZE) != 0u) {
        uint8_t b = rx_q[rx_tail];
        rx_tail = (uint16_t)((rx_tail + 1u) % RX_QUEUE_SIZE);

        packet[pos++] = b;
        if (pos >= 7u) {
            pos = 0u;                 /* group boundary is always 7 bytes */
            if (Clock_Validate(packet)) {
                Clock_Apply(packet);  /* atomic commit only for a legal packet */
                g_last_packet_ok = 1u;
                if (g_packets_ok != 0xFFu) g_packets_ok++;
                TX_Str("TIME,OK\n");
            } else {
                g_last_packet_ok = 0u;
                if (g_packets_rejected != 0xFFu) g_packets_rejected++;
                TX_Str("TIME,INVALID\n");
            }
            /* Illegal complete packet is rejected; no byte resync is attempted. */
        }
    }
}

void UART_Protocol_FlushTx(void)
{
    uint8_t n = 0u;

    if (huart1.gState != HAL_UART_STATE_READY) return;
    if (dist(tx_head, tx_tail, TX_QUEUE_SIZE) == 0u) return;

    __disable_irq();
    while (dist(tx_head, tx_tail, TX_QUEUE_SIZE) != 0u && n < TX_CHUNK) {
        tx_stage[n++] = tx_q[tx_tail];
        tx_tail = (uint16_t)((tx_tail + 1u) % TX_QUEUE_SIZE);
    }
    __enable_irq();

    if (n != 0u) (void)HAL_UART_Transmit_IT(&huart1, tx_stage, n);
}

void UART_Protocol_SendEnv(uint16_t seq, uint8_t temp_i, uint8_t temp_d,
                           uint8_t humi_i, uint8_t humi_d)
{
    char buf[48];
    int n = snprintf(buf, sizeof(buf), "ENV,%u,%u.%u,%u.%u,OK\n",
                     (unsigned)seq, (unsigned)temp_i, (unsigned)temp_d,
                     (unsigned)humi_i, (unsigned)humi_d);
    if (n > 0) TX_Line(buf, (uint16_t)n);
}

void UART_Protocol_SendErr(uint8_t code)
{
    char buf[24];
    int n = snprintf(buf, sizeof(buf), "ERR,DHT11,%u\n", (unsigned)code);
    if (n > 0) TX_Line(buf, (uint16_t)n);
}
