## Week 2 UART Interrupt and Ring Buffer Verification

The USART1 RX interrupt and ring buffer were implemented
using direct register-level programming on the STM32F103C8.

### Implemented Features

- USART1 configuration using memory-mapped registers.
- UART transmit and receive functions.
- printf() retargeting through _write().
- USART1 RX interrupt handler (USART1_IRQHandler).
- Ring buffer for storing received characters.
- NVIC configuration for USART1 interrupts.
- UART line-echo functionality.

### Testing and Verification

The project was tested using the Wokwi simulator
with VS Code and PlatformIO.

The following verification steps were performed:

1. Ring Buffer Testing
   - Ring buffer put/get operations were tested.
   - Buffer logic was verified independently.

2. Interrupt Testing
   - The USART1 interrupt was triggered by setting
     the NVIC pending bit through NVIC_ISPR1.
   - ISR execution was confirmed by counting
     interrupt handler invocations.

3. UART Reception Testing
   - Typed input could not be injected into the
     Wokwi simulator.
   - A PA9-to-PA10 hardware loopback was attempted.
   - The loopback did not produce the RXNE flag
     in the simulator.

### Limitations

The RXNE-to-ring-buffer data path was implemented,
including reading USART1_DR inside the ISR.

However, this path could not be verified using
live received UART bytes in the simulator.

Therefore, verification was limited to:

- Ring buffer logic testing.
- Software-triggered interrupt execution.
- Code review of the RXNE interrupt handling.

### Conclusion

The UART RX interrupt and ring buffer implementation
is complete at the code level.

Ring buffer operations and interrupt execution were
verified separately.

End-to-end UART reception and interrupt-driven
line echo remain unverified due to simulator
testing limitations.