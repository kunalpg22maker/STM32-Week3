# Week 2: UART Driver with RX Interrupt and Ring Buffer (STM32F103C8 Blue Pill)

Bare-metal C, no HAL or vendor driver library. USART1 is configured by writing
registers directly. Simulated in Wokwi (VS Code + PlatformIO; CMSIS used only for
startup code and linker script).

## Features

- USART1 at 115200 baud, 8N1, on PA9 (TX) and PA10 (RX)
- Blocking `uart_putc`, `uart_puts`, `uart_getc`
- `printf` retargeted to USART1 through `_write`
- RX interrupt (`RXNEIE` + NVIC) feeding a 64-byte ring buffer
- Echo loop that reads received bytes from the ring buffer

## Pins

| Signal | Pin | Configuration | GPIOA_CRH field |
|---|---|---|---|
| TX | PA9 | Alternate-function push-pull, 50 MHz (CNF=10, MODE=11) | bits 7:4 = 0xB |
| RX | PA10 | Input floating (CNF=01, MODE=00) | bits 11:8 = 0x4 |

Pins 8-15 are configured in `CRH` (pins 0-7 are in `CRL`).

## Baud rate calculation

USART1 is clocked from APB2 (PCLK2). With the 72 MHz system clock and no APB2 prescaler,
PCLK2 = 72 MHz.

```
BRR = PCLK2 / baud = 72,000,000 / 115,200 = 625   (exact, 0% error)
```

Clock assumption: the blink timing in Week 1 matched a 72 MHz clock. I did not
read `RCC_CFGR` to confirm the clock source in code.

## Register table

| # | Register | Address | Bit(s) | Value | Why |
|---|---|---|---|---|---|
| 1 | RCC_APB2ENR | 0x40021018 | 2 (IOPAEN) | 1 | Clock for GPIOA |
| 2 | RCC_APB2ENR | 0x40021018 | 14 (USART1EN) | 1 | Clock for USART1 |
| 3 | GPIOA_CRH | 0x40010804 | 7:4 (PA9) | 0xB | AF push-pull, 50 MHz (TX) |
| 4 | GPIOA_CRH | 0x40010804 | 11:8 (PA10) | 0x4 | Input floating (RX) |
| 5 | USART1_BRR | 0x40013808 | 15:0 | 625 | 115200 baud at 72 MHz |
| 6 | USART1_CR1 | 0x4001380C | 13 (UE) | 1 | USART enable |
| 7 | USART1_CR1 | 0x4001380C | 3 (TE) | 1 | Transmitter enable |
| 8 | USART1_CR1 | 0x4001380C | 2 (RE) | 1 | Receiver enable |
| 9 | USART1_CR1 | 0x4001380C | 5 (RXNEIE) | 1 | RX-not-empty interrupt enable |
| 10 | USART1_SR | 0x40013800 | 7 (TXE) | read | Wait before writing next byte |
| 11 | USART1_SR | 0x40013800 | 5 (RXNE) | read | Received data ready |
| 12 | USART1_SR | 0x40013800 | 3 (ORE) | read | Overrun check in the ISR |
| 13 | USART1_DR | 0x40013804 | 7:0 | read/write | Data byte (reading clears RXNE) |
| 14 | NVIC_ISER1 | 0xE000E104 | 5 | 1 | Enable USART1 interrupt (IRQ 37 = 32 + 5) |
| 15 | NVIC_ISPR1 | 0xE000E204 | 5 | 1 | Set USART1 interrupt pending (used by the self-test only) |

## Design

**Blocking driver**
- `uart_putc`: waits for `TXE`, then writes `DR`.
- `uart_getc`: waits for `RXNE`, then reads `DR`. It is not used together with the
  RX interrupt, because the ISR already reads `DR`.
- `_write`: sends each byte with `uart_putc` and converts `\n` to `\r\n`, so `printf` works.

**RX interrupt**
- `RXNEIE` in `USART1_CR1` raises an interrupt when a byte arrives.
- The interrupt is enabled in the NVIC (`ISER1`, bit 5, because USART1 is IRQ 37).
- `USART1_IRQHandler` reads `DR`, which clears `RXNE`, and stores the byte in the
  ring buffer. If `ORE` is set, reading `SR` then `DR` clears it.

**Ring buffer (64 bytes)**
- `head` is written only by the ISR, `tail` only by `main`, so they do not race.
- Empty: `head == tail`.
- Full: `(head + 1) % 64 == tail`. A byte arriving when full is dropped.
- The fields are `volatile` because the ISR and `main` both use them.

## Testing

[PASTE the real terminal output here]

```
--- UART driver self-test ---
Ring buffer: put "HELLO", got "HELLO" -> [PASS/FAIL]
Ring buffer empty check -> [PASS/FAIL]
USART1 ISR ran [ ] time(s) -> [PASS/FAIL]
Echo ready, type something:
```

What each test shows:
1. **Ring buffer put/get**: bytes come out in the same order they went in.
2. **Empty check**: reading an empty buffer returns 0.
3. **ISR hookup**: the USART1 interrupt is pended in software through `NVIC_ISPR1`.
   If the NVIC enable and the handler name are correct, `USART1_IRQHandler` runs
   and increments a counter.

## Limitations (honest notes)

- Typed input could not be sent into the Wokwi simulator. The Wokwi Terminal only
  shows output, and a wire from PA9 to PA10 did not set `RXNE` in the simulator
  (`USART1_SR` stayed 0xC0).
- Because of this, the data path "byte arrives on PA10 -> `RXNE` -> ISR reads `DR`
  -> ring buffer" is implemented but was **not** verified with live received bytes.
  It was verified in parts (ring buffer logic and ISR hookup).
- Not tested on physical hardware.

## Proof

- Screenshot of the Wokwi terminal self-test output: `[file name]`

## Files

- `main.c`: UART driver, ring buffer, ISR, self-tests, echo loop
- `diagram.json`, `wokwi.toml`, `platformio.ini`: simulator and build setup

## What I learned

- USART1 sits on APB2, so `BRR` uses the APB2 clock, not APB1.
- Reading `DR` clears `RXNE`, so the ISR must read it or the interrupt keeps firing.
- Interrupts above number 31 use the second NVIC register (`ISER1`).
- Sharing data between an ISR and `main` needs `volatile` and a single-writer rule.