#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define REG32(addr)  (*(volatile uint32_t *)(addr))

/* RCC / GPIOA */
#define RCC_APB2ENR  REG32(0x40021018)
#define GPIOA_CRH    REG32(0x40010804)

/* USART1 */
#define USART1_SR    REG32(0x40013800)
#define USART1_DR    REG32(0x40013804)
#define USART1_BRR   REG32(0x40013808)
#define USART1_CR1   REG32(0x4001380C)

/* NVIC: USART1 is IRQ 37 -> register 1 (IRQ 32..63), bit 37-32 = 5 */
#define NVIC_ISER1   REG32(0xE000E104)   /* interrupt set-enable  */
#define NVIC_ISPR1   REG32(0xE000E204)   /* interrupt set-pending */

#define IOPAEN       (1u << 2)
#define USART1EN     (1u << 14)

#define SR_ORE       (1u << 3)
#define SR_RXNE      (1u << 5)
#define SR_TXE       (1u << 7)

#define CR1_RE       (1u << 2)
#define CR1_TE       (1u << 3)
#define CR1_RXNEIE   (1u << 5)
#define CR1_UE       (1u << 13)

#define RB_SIZE      64

/* ---------- Ring buffer ---------- */
typedef struct {
    volatile uint8_t  data[RB_SIZE];
    volatile uint16_t head;      /* written by ISR  */
    volatile uint16_t tail;      /* written by main */
} ring_t;

static ring_t rx_rb;
static volatile uint32_t isr_count;

static int rb_put(ring_t *rb, uint8_t b)
{
    uint16_t next = (uint16_t)((rb->head + 1) % RB_SIZE);
    if (next == rb->tail) return 0;          /* full: drop byte */
    rb->data[rb->head] = b;
    rb->head = next;
    return 1;
}

static int rb_get(ring_t *rb, uint8_t *b)
{
    if (rb->head == rb->tail) return 0;      /* empty */
    *b = rb->data[rb->tail];
    rb->tail = (uint16_t)((rb->tail + 1) % RB_SIZE);
    return 1;
}

/* ---------- UART driver ---------- */
void uart_init(void)
{
    RCC_APB2ENR |= IOPAEN | USART1EN;                 /* clocks: GPIOA + USART1 */

    GPIOA_CRH &= ~((0xFu << 4) | (0xFu << 8));        /* clear PA9, PA10 fields */
    GPIOA_CRH |=  (0xBu << 4) | (0x4u << 8);          /* PA9 AF push-pull 50 MHz, PA10 input floating */

    USART1_BRR = 625;                                 /* 72 MHz / 115200 */
    USART1_CR1 = CR1_UE | CR1_TE | CR1_RE | CR1_RXNEIE;

    NVIC_ISER1 = (1u << (37 - 32));                   /* enable USART1 interrupt */
}

void uart_putc(char c)
{
    while (!(USART1_SR & SR_TXE)) { }                 /* wait for TXE */
    USART1_DR = (uint8_t)c;
}

/* Blocking receive. Not used together with the RX interrupt (the ISR reads DR). */
char uart_getc(void)
{
    while (!(USART1_SR & SR_RXNE)) { }
    return (char)USART1_DR;
}

void uart_puts(const char *s)
{
    while (*s) {
        uart_putc(*s++);
    }
}

/* printf retarget (newlib) */
int _write(int fd, char *ptr, int len)
{
    (void)fd;
    for (int i = 0; i < len; i++) {
        if (ptr[i] == '\n') uart_putc('\r');
        uart_putc(ptr[i]);
    }
    return len;
}

/* ---------- Interrupt handler ---------- */
void USART1_IRQHandler(void)
{
    isr_count++;                                      /* proof that the ISR ran */

    uint32_t sr = USART1_SR;
    if (sr & (SR_RXNE | SR_ORE)) {
        uint8_t b = (uint8_t)USART1_DR;               /* reading DR clears RXNE (and ORE after SR read) */
        if (sr & SR_RXNE) {
            rb_put(&rx_rb, b);
        }
    }
}

/* ---------- Main ---------- */
int main(void)
{
    uart_init();
    setvbuf(stdout, NULL, _IONBF, 0);

    printf("\n--- UART driver self-test ---\n");

    /* Test 1: ring buffer keeps order */
    const char *msg = "HELLO";
    for (const char *p = msg; *p; p++) rb_put(&rx_rb, (uint8_t)*p);

    char out[RB_SIZE + 1];
    int n = 0;
    uint8_t b;
    while (n < RB_SIZE && rb_get(&rx_rb, &b)) out[n++] = (char)b;
    out[n] = '\0';

    printf("Ring buffer: put \"%s\", got \"%s\" -> %s\n",
           msg, out, strcmp(msg, out) == 0 ? "PASS" : "FAIL");

    /* Test 2: empty buffer returns 0 */
    printf("Ring buffer empty check -> %s\n",
           rb_get(&rx_rb, &b) == 0 ? "PASS" : "FAIL");

    /* Test 3: ISR is hooked up (pend the interrupt in software) */
    isr_count = 0;
    NVIC_ISPR1 = (1u << (37 - 32));
    for (volatile uint32_t i = 0; i < 10000; i++) { }
    printf("USART1 ISR ran %lu time(s) -> %s\n",
           (unsigned long)isr_count, isr_count >= 1 ? "PASS" : "FAIL");

    printf("Echo ready, type something:\n");

    /* Echo loop: bytes received by the ISR are read from the ring buffer */
    while (1) {
        if (rb_get(&rx_rb, &b)) {
            if (b == '\r' || b == '\n') {
                uart_puts("\r\n");
            } else {
                uart_putc((char)b);
            }
        }
    }
}