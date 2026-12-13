#include "uart.h"

#include "board.h"

#define RX_SIZE 2048u // 44 ms at 460800 baud: more than a flash erase stall of the main loop (40 ms)
#define TX_SIZE 512u

typedef struct {
    USART_TypeDef*       usart;
    DMA_Channel_TypeDef* rx_dma;
    DMA_Channel_TypeDef* tx_dma;
    uint8_t              rx[RX_SIZE];
    uint16_t             rx_tail;  // next byte to read
    uint8_t              tx[TX_SIZE];
    uint16_t             tx_head;  // next free byte
    uint16_t             tx_tail;  // first byte not yet sent
    uint16_t             tx_busy;  // length of the running DMA transfer
    volatile uint32_t    rx_halves;   // half-ring boundaries the RX DMA passed (interrupt)
    uint32_t             rx_consumed; // bytes read since uart_init
    uint32_t             baud;
} port_t;

static port_t   ports[2];       // in .bss; peripherals assigned in uart_init
static uint32_t rx_overflows[2]; // kept across uart_init

#define HALF (RX_SIZE / 2u)

static uint16_t brr(uint32_t baud) { return (uint16_t)((BOARD_APB1_HZ + baud / 2u) / baud); }

void uart_init(uart_port_t port, uint32_t baud)
{
    port_t* p = &ports[port];
    if (port == UART_GPS) {
        p->usart  = USART3;
        p->rx_dma = DMA1_Channel3;
        p->tx_dma = DMA1_Channel2;
    } else {
        p->usart  = USART2;
        p->rx_dma = DMA1_Channel6;
        p->tx_dma = DMA1_Channel7;
    }
    RCC->AHBENR |= RCC_AHBENR_DMA1EN;
    RCC->APB1ENR |= (port == UART_GPS) ? RCC_APB1ENR_USART3EN : RCC_APB1ENR_USART2EN;
    (void)RCC->APB1ENR;

    p->usart->CR1 = 0;
    p->usart->BRR = brr(baud);
    p->usart->CR2 = 0;
    p->usart->CR3 = USART_CR3_DMAR | USART_CR3_DMAT;

    // RX: peripheral -> memory, circular, byte-wise
    p->rx_dma->CCR   = 0;
    p->rx_dma->CPAR  = (uint32_t)&p->usart->DR;
    p->rx_dma->CMAR  = (uint32_t)p->rx;
    p->rx_dma->CNDTR = RX_SIZE;
    p->rx_tail       = 0;
    p->rx_halves     = 0;
    p->rx_consumed   = 0;
    p->baud          = baud;
    // Half-transfer and transfer-complete interrupts count the half-ring
    // boundaries passed, which tells how many bytes arrived in total
    const IRQn_Type irq = (port == UART_GPS) ? DMA1_Channel3_IRQn : DMA1_Channel6_IRQn;
    DMA1->IFCR          = (port == UART_GPS) ? DMA_IFCR_CGIF3 : DMA_IFCR_CGIF6; // no stale boundary
    NVIC_ClearPendingIRQ(irq);
    p->rx_dma->CCR = DMA_CCR_MINC | DMA_CCR_CIRC | DMA_CCR_HTIE | DMA_CCR_TCIE | DMA_CCR_EN;
    NVIC_SetPriority(irq, 3);
    NVIC_EnableIRQ(irq);

    // TX: memory -> peripheral, configured per transfer
    p->tx_dma->CCR  = 0;
    p->tx_dma->CPAR = (uint32_t)&p->usart->DR;
    p->tx_head = p->tx_tail = p->tx_busy = 0;

    p->usart->CR1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE;
}

int uart_tx_idle(uart_port_t port)
{
    const port_t* p = &ports[port];
    return p->tx_head == p->tx_tail && (p->usart->SR & USART_SR_TC);
}

void uart_set_baud(uart_port_t port, uint32_t baud)
{
    port_t* p = &ports[port];
    while (!uart_tx_idle(port)) {
        uart_poll(port);
    }
    p->usart->CR1 &= ~USART_CR1_UE;
    p->usart->BRR = brr(baud);
    p->usart->CR1 |= USART_CR1_UE;
    p->baud = baud;
}

uint32_t uart_baud(uart_port_t port) { return ports[port].baud; }

uint32_t uart_rx_overflows(uart_port_t port) { return rx_overflows[port]; }

void DMA1_Channel3_IRQHandler(void)
{
    DMA1->IFCR = DMA_IFCR_CGIF3;
    ports[UART_GPS].rx_halves++;
}

void DMA1_Channel6_IRQHandler(void)
{
    DMA1->IFCR = DMA_IFCR_CGIF6;
    ports[UART_HOST].rx_halves++;
}

size_t uart_read(uart_port_t port, uint8_t* buf, size_t max)
{
    port_t*  p = &ports[port];
    uint32_t halves;
    uint16_t head;
    do { // consistent pair: no boundary interrupt between the two reads
        halves = p->rx_halves;
        head   = (uint16_t)((RX_SIZE - p->rx_dma->CNDTR) % RX_SIZE); // CNDTR counts down, reloads at 0
    } while (halves != p->rx_halves);
    // Bytes received in total. Just after a boundary, before its interrupt
    // has run, this is HALF too low: the difference below is then negative
    // and nothing is concluded from it.
    const uint32_t written = halves * HALF + head % HALF;
    const int32_t  unread  = (int32_t)(written - p->rx_consumed);
    if (unread >= (int32_t)RX_SIZE) { // a full ring looks empty: count it as lost too
        // The DMA overtook the reader: the ring holds a mix of old and new
        // bytes. Drop it and continue with what arrives from here on.
        rx_overflows[port]++;
        p->rx_tail     = head;
        p->rx_consumed = written;
    }
    size_t n = 0;
    while (p->rx_tail != head && n < max) {
        buf[n++]   = p->rx[p->rx_tail];
        p->rx_tail = (uint16_t)((p->rx_tail + 1u) % RX_SIZE);
    }
    p->rx_consumed += (uint32_t)n;
    // Overrun/framing/noise flags are cleared by reading SR then DR; with
    // DMA reading DR, reading SR alone keeps them from accumulating
    (void)p->usart->SR;
    return n;
}

size_t uart_write(uart_port_t port, const uint8_t* data, size_t len)
{
    port_t* p = &ports[port];
    size_t  n = 0;
    while (n < len) {
        const uint16_t next = (uint16_t)((p->tx_head + 1u) % TX_SIZE);
        if (next == p->tx_tail) {
            break; // full
        }
        p->tx[p->tx_head] = data[n++];
        p->tx_head        = next;
    }
    uart_poll(port);
    return n;
}

void uart_poll(uart_port_t port)
{
    port_t* p = &ports[port];
    if (p->tx_busy) {
        if (p->tx_dma->CNDTR != 0) {
            return; // still running
        }
        p->tx_dma->CCR = 0;
        p->tx_tail     = (uint16_t)((p->tx_tail + p->tx_busy) % TX_SIZE);
        p->tx_busy     = 0;
    }
    if (p->tx_head == p->tx_tail) {
        return;
    }
    // Contiguous part up to the end of the buffer
    const uint16_t len = (p->tx_head > p->tx_tail) ? (uint16_t)(p->tx_head - p->tx_tail) : (uint16_t)(TX_SIZE - p->tx_tail);
    p->tx_dma->CMAR    = (uint32_t)&p->tx[p->tx_tail];
    p->tx_dma->CNDTR   = len;
    p->tx_busy         = len;
    p->tx_dma->CCR     = DMA_CCR_MINC | DMA_CCR_DIR | DMA_CCR_EN;
}

size_t uart_tx_free(uart_port_t port)
{
    const port_t* p = &ports[port];
    return (size_t)((p->tx_tail + TX_SIZE - p->tx_head - 1u) % TX_SIZE);
}
