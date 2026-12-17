/*
 * USART2 (host) and USART3 (GPS receiver) with DMA in both directions.
 *
 * RX: circular DMA into a ring; the main loop reads up to the DMA write
 * position (CNDTR), so there are no receive interrupts and no partial
 * blocks waiting for more data. At 115200 baud the 512-byte ring holds
 * 44 ms, which bounds the main loop period.
 * The RX DMA's half-transfer and transfer-complete interrupts count the
 * half-ring boundaries passed; if more bytes arrived than the ring holds
 * since the last read, the ring is dropped and counted as an overflow.
 * TX: bytes go into a ring; uart_poll() starts a DMA transfer of the
 * contiguous part whenever the previous one has finished.
 */
#ifndef UART_H
#define UART_H

#include <stddef.h>
#include <stdint.h>

typedef enum { UART_GPS = 0, UART_HOST = 1 } uart_port_t;

void uart_init(uart_port_t port, uint32_t baud);
void uart_set_baud(uart_port_t port, uint32_t baud);
size_t uart_read(uart_port_t port, uint8_t *buf, size_t max);
size_t uart_write(uart_port_t port, const uint8_t *data,
                  size_t len); // returns bytes accepted
void uart_poll(uart_port_t port);
int uart_tx_idle(uart_port_t port);
size_t uart_tx_free(uart_port_t port);
uint32_t uart_baud(uart_port_t port);
uint32_t uart_rx_overflows(uart_port_t port); // since start-up

#endif
