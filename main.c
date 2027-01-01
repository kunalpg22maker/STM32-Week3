#include <stdint.h>
#include <stdio.h>

#define REG32(addr)   (*(volatile uint32_t *)(addr))

/* ---------- RCC, GPIO ---------- */
#define RCC_CFGR      REG32(0x40021004)
#define RCC_APB2ENR   REG32(0x40021018)
#define RCC_APB1ENR   REG32(0x4002101C)
#define GPIOA_CRH     REG32(0x40010804)
#define GPIOB_CRL     REG32(0x40010C00)
#define GPIOB_IDR     REG32(0x40010C08)

/* ---------- USART1 (TX only, for logging) ---------- */
#define USART1_SR     REG32(0x40013800)
#define USART1_DR     REG32(0x40013804)
#define USART1_BRR    REG32(0x40013808)
#define USART1_CR1    REG32(0x4001380C)

/* ---------- SysTick ---------- */
#define SYST_CSR      REG32(0xE000E010)
#define SYST_RVR      REG32(0xE000E014)
#define SYST_CVR      REG32(0xE000E018)

/* ---------- I2C1 ---------- */
#define I2C1_CR1      REG32(0x40005400)
#define I2C1_CR2      REG32(0x40005404)
#define I2C1_DR       REG32(0x40005410)
#define I2C1_SR1      REG32(0x40005414)
#define I2C1_SR2      REG32(0x40005418)
#define I2C1_CCR      REG32(0x4000541C)
#define I2C1_TRISE    REG32(0x40005420)

#define CR1_PE        (1u << 0)
#define CR1_START     (1u << 8)
#define CR1_STOP      (1u << 9)
#define CR1_ACK       (1u << 10)
#define CR1_SWRST     (1u << 15)

#define SR1_SB        (1u << 0)
#define SR1_ADDR      (1u << 1)
#define SR1_BTF       (1u << 2)
#define SR1_RXNE      (1u << 6)
#define SR1_TXE       (1u << 7)
#define SR1_BERR      (1u << 8)
#define SR1_ARLO      (1u << 9)
#define SR1_AF        (1u << 10)
#define SR2_BUSY      (1u << 1)

#define I2C_TIMEOUT   100000u

/* ---------- MPU6050 ---------- */
#define MPU_ADDR          0x68      /* 7-bit address (AD0 low) */
#define REG_WHO_AM_I      0x75
#define REG_PWR_MGMT_1    0x6B
#define REG_ACCEL_XOUT_H  0x3B

typedef enum {
    I2C_OK = 0,
    I2C_ERR_TIMEOUT,
    I2C_ERR_NACK,
    I2C_ERR_BUS
} i2c_status_t;

/* Debug info saved when a wait fails */
static volatile uint32_t dbg_mask, dbg_sr1, dbg_sr2;

static const char *i2c_err_str(i2c_status_t s)
{
    switch (s) {
    case I2C_OK:          return "OK";
    case I2C_ERR_TIMEOUT: return "TIMEOUT";
    case I2C_ERR_NACK:    return "NACK (no ACK from device)";
    default:              return "BUS ERROR";
    }
}

/* ---------- UART (TX only) ---------- */
void uart_init(void)
{
    RCC_APB2ENR |= (1u << 2) | (1u << 14);              /* GPIOA + USART1 clocks */
    GPIOA_CRH &= ~(0xFu << 4);
    GPIOA_CRH |=  (0xBu << 4);                          /* PA9 AF push-pull 50 MHz */
    USART1_BRR = 625;                                   /* 72 MHz / 115200 */
    USART1_CR1 = (1u << 13) | (1u << 3);                /* UE | TE */
}

void uart_putc(char c)
{
    while (!(USART1_SR & (1u << 7))) { }                /* TXE */
    USART1_DR = (uint8_t)c;
}

int _write(int fd, char *ptr, int len)
{
    (void)fd;
    for (int i = 0; i < len; i++) {
        if (ptr[i] == '\n') uart_putc('\r');
        uart_putc(ptr[i]);
    }
    return len;
}

/* ---------- SysTick delay ---------- */
void systick_init(void)
{
    SYST_RVR = 71999;                                   /* 1 ms at 72 MHz */
    SYST_CVR = 0;
    SYST_CSR = (1u << 0) | (1u << 2);
}

void delay_ms(uint32_t ms)
{
    while (ms--) {
        while (!(SYST_CSR & (1u << 16))) { }
    }
}

/* ---------- I2C driver ---------- */
static void i2c_periph_setup(void)
{
    I2C1_CR1 &= ~CR1_PE;            /* CR2, CCR, TRISE must be written with PE = 0 */
    I2C1_CR2   = 36;                /* FREQ = PCLK1 in MHz */
    I2C1_CCR   = 180;               /* standard mode: 36 MHz / (2 x 100 kHz) */
    I2C1_TRISE = 37;                /* FREQ + 1 */
    I2C1_CR1  |= CR1_PE;
}

static void i2c_reset(void)
{
    I2C1_CR1 |= CR1_SWRST;
    I2C1_CR1 &= ~CR1_SWRST;
    i2c_periph_setup();
}

void i2c_init(void)
{
    RCC_APB2ENR |= (1u << 3);                           /* GPIOB clock */
    RCC_APB1ENR |= (1u << 21);                          /* I2C1 clock */

    /* PB6 = SCL, PB7 = SDA: alternate-function open-drain, 50 MHz (0xF each) */
    GPIOB_CRL &= ~(0xFFu << 24);
    GPIOB_CRL |=  (0xFFu << 24);

    /* I2C1 is on APB1 (max 36 MHz): set APB1 prescaler to /2 (PPRE1 = 100) */
    RCC_CFGR = (RCC_CFGR & ~(7u << 8)) | (4u << 8);

    i2c_periph_setup();
}

static i2c_status_t i2c_wait_sr1(uint32_t mask)
{
    uint32_t t = I2C_TIMEOUT;
    uint32_t sr1;

    while (!((sr1 = I2C1_SR1) & mask)) {
        i2c_status_t e = I2C_OK;

        if (sr1 & SR1_AF)                       e = I2C_ERR_NACK;
        else if (sr1 & (SR1_BERR | SR1_ARLO))   e = I2C_ERR_BUS;
        else if (--t == 0)                      e = I2C_ERR_TIMEOUT;

        if (e != I2C_OK) {
            dbg_mask = mask;
            dbg_sr1  = sr1;
            dbg_sr2  = I2C1_SR2;
            return e;
        }
    }
    return I2C_OK;
}

static void i2c_print_debug(void)
{
    printf("  stuck waiting for SR1 mask 0x%lx | SR1=0x%lx SR2=0x%lx | PB6(SCL)=%d PB7(SDA)=%d\n",
           (unsigned long)dbg_mask, (unsigned long)dbg_sr1, (unsigned long)dbg_sr2,
           (int)((GPIOB_IDR >> 6) & 1), (int)((GPIOB_IDR >> 7) & 1));
}

static void i2c_abort(i2c_status_t why)
{
    I2C1_CR1 |= CR1_STOP;
    I2C1_SR1 &= ~(SR1_AF | SR1_BERR | SR1_ARLO);        /* clear error flags */
    uint32_t t = I2C_TIMEOUT;
    while ((I2C1_CR1 & CR1_STOP) && --t) { }
    if (why == I2C_ERR_TIMEOUT || why == I2C_ERR_BUS || t == 0) {
        i2c_reset();                                    /* recover a stuck bus */
    }
}

static i2c_status_t i2c_start(void)
{
    I2C1_CR1 |= CR1_START;
    return i2c_wait_sr1(SR1_SB);
}

static i2c_status_t i2c_send_addr(uint8_t addr7, int read)
{
    (void)I2C1_SR1;                                     /* read SR1 ... */
    I2C1_DR = (uint8_t)((addr7 << 1) | (read ? 1u : 0u));   /* ... then write DR clears SB */
    return i2c_wait_sr1(SR1_ADDR);
}

static void i2c_clear_addr(void)
{
    (void)I2C1_SR1;                                     /* read SR1 then SR2 clears ADDR */
    (void)I2C1_SR2;
}

static i2c_status_t i2c_stop_wait(void)
{
    I2C1_CR1 |= CR1_STOP;
    uint32_t t = I2C_TIMEOUT;
    while ((I2C1_CR1 & CR1_STOP) && --t) { }
    return t ? I2C_OK : I2C_ERR_TIMEOUT;
}

static i2c_status_t i2c_bus_free(void)
{
    uint32_t t = I2C_TIMEOUT;
    while (I2C1_SR2 & SR2_BUSY) {
        if (--t == 0) {
            dbg_mask = 0;                               /* 0 = stuck waiting for BUSY to clear */
            dbg_sr1  = I2C1_SR1;
            dbg_sr2  = I2C1_SR2;
            i2c_reset();
            return I2C_ERR_BUS;
        }
    }
    return I2C_OK;
}

/* Write one byte to a device register */
i2c_status_t i2c_write_reg(uint8_t dev, uint8_t reg, uint8_t val)
{
    i2c_status_t s;

    if ((s = i2c_bus_free()) != I2C_OK) return s;
    if ((s = i2c_start()) != I2C_OK)              goto fail;
    if ((s = i2c_send_addr(dev, 0)) != I2C_OK)    goto fail;
    i2c_clear_addr();
    if ((s = i2c_wait_sr1(SR1_TXE)) != I2C_OK)    goto fail;
    I2C1_DR = reg;
    if ((s = i2c_wait_sr1(SR1_TXE)) != I2C_OK)    goto fail;
    I2C1_DR = val;
    if ((s = i2c_wait_sr1(SR1_BTF)) != I2C_OK)    goto fail;
    return i2c_stop_wait();

fail:
    i2c_abort(s);
    return s;
}

/* Read len bytes starting at a device register.
   A repeated START did not set SB in the Wokwi simulation, so this uses
   write register -> STOP -> new START -> read. The MPU6050 keeps its
   register pointer across the STOP. */
i2c_status_t i2c_read_regs(uint8_t dev, uint8_t reg, uint8_t *buf, uint16_t len)
{
    i2c_status_t s;
    uint16_t i;

    if (len == 0) return I2C_OK;
    if ((s = i2c_bus_free()) != I2C_OK) return s;

    /* phase 1: tell the device which register we want */
    if ((s = i2c_start()) != I2C_OK)              goto fail;
    if ((s = i2c_send_addr(dev, 0)) != I2C_OK)    goto fail;
    i2c_clear_addr();
    if ((s = i2c_wait_sr1(SR1_TXE)) != I2C_OK)    goto fail;
    I2C1_DR = reg;
    if ((s = i2c_wait_sr1(SR1_BTF)) != I2C_OK)    goto fail;
    if ((s = i2c_stop_wait()) != I2C_OK)          goto fail;   /* STOP */
    if ((s = i2c_bus_free()) != I2C_OK)           return s;

    /* phase 2: new START, then read */
    if ((s = i2c_start()) != I2C_OK)              goto fail;
    if ((s = i2c_send_addr(dev, 1)) != I2C_OK)    goto fail;

    if (len == 1) {
        I2C1_CR1 &= ~CR1_ACK;            /* NACK the only byte (ACK must be cleared before ADDR) */
        i2c_clear_addr();
        I2C1_CR1 |= CR1_STOP;
    } else {
        I2C1_CR1 |= CR1_ACK;
        i2c_clear_addr();
    }

    for (i = 0; i < len; i++) {
        if (len > 1 && i == len - 1) {   /* before the last byte: NACK it and stop */
            I2C1_CR1 &= ~CR1_ACK;
            I2C1_CR1 |= CR1_STOP;
        }
        if ((s = i2c_wait_sr1(SR1_RXNE)) != I2C_OK) goto fail;
        buf[i] = (uint8_t)I2C1_DR;
    }

    {
        uint32_t t = I2C_TIMEOUT;        /* wait until STOP is finished */
        while ((I2C1_CR1 & CR1_STOP) && --t) { }
    }
    I2C1_CR1 |= CR1_ACK;                 /* restore ACK for the next transfer */
    return I2C_OK;

fail:
    i2c_abort(s);
    I2C1_CR1 |= CR1_ACK;
    return s;
}

/* ---------- Main ---------- */
int main(void)
{
    i2c_status_t s;
    uint8_t d[14];
    uint8_t who = 0, dummy = 0;

    uart_init();
    setvbuf(stdout, NULL, _IONBF, 0);
    systick_init();
    i2c_init();

    printf("\n--- MPU6050 over I2C1 (register level) ---\n");
    printf("Idle levels: PB6(SCL)=%d PB7(SDA)=%d  SR2=0x%lx\n",
           (int)((GPIOB_IDR >> 6) & 1), (int)((GPIOB_IDR >> 7) & 1),
           (unsigned long)I2C1_SR2);

    /* 1. WHO_AM_I */
    s = i2c_read_regs(MPU_ADDR, REG_WHO_AM_I, &who, 1);
    if (s != I2C_OK) {
        printf("WHO_AM_I read failed: %s\n", i2c_err_str(s));
        i2c_print_debug();
        while (1) { }
    }
    printf("WHO_AM_I = 0x%02X (expected 0x68) -> %s\n",
           (unsigned)who, who == 0x68 ? "OK" : "MISMATCH");

    /* 2. Wake the sensor (it starts in sleep mode) */
    s = i2c_write_reg(MPU_ADDR, REG_PWR_MGMT_1, 0x00);
    printf("Wake-up write: %s\n", i2c_err_str(s));
    if (s != I2C_OK) i2c_print_debug();

    /* 3. Error handling demo: talk to an address nobody uses */
    s = i2c_read_regs(0x50, 0x00, &dummy, 1);
    printf("Probe of absent device 0x50: %s\n", i2c_err_str(s));

    delay_ms(100);

    /* 4. Read and convert real measurements */
    while (1) {
        s = i2c_read_regs(MPU_ADDR, REG_ACCEL_XOUT_H, d, 14);
        if (s != I2C_OK) {
            printf("Read error: %s\n", i2c_err_str(s));
        } else {
            int16_t ax = (int16_t)((d[0]  << 8) | d[1]);
            int16_t ay = (int16_t)((d[2]  << 8) | d[3]);
            int16_t az = (int16_t)((d[4]  << 8) | d[5]);
            int16_t tr = (int16_t)((d[6]  << 8) | d[7]);
            int16_t gx = (int16_t)((d[8]  << 8) | d[9]);
            int16_t gy = (int16_t)((d[10] << 8) | d[11]);
            int16_t gz = (int16_t)((d[12] << 8) | d[13]);

            /* default ranges: accel +-2 g (16384 LSB/g), gyro +-250 dps (131 LSB/dps) */
            long ax_mg = (long)ax * 1000 / 16384;
            long ay_mg = (long)ay * 1000 / 16384;
            long az_mg = (long)az * 1000 / 16384;
            long gx_d  = (long)gx * 10 / 131;          /* 0.1 dps units */
            long gy_d  = (long)gy * 10 / 131;
            long gz_d  = (long)gz * 10 / 131;
            long t100  = (long)tr * 100 / 340 + 3653;  /* T = raw/340 + 36.53 C, in 0.01 C */

            printf("ACC mg: X=%ld Y=%ld Z=%ld | GYRO 0.1dps: X=%ld Y=%ld Z=%ld | T=%ld.%02ld C\n",
                   ax_mg, ay_mg, az_mg, gx_d, gy_d, gz_d,
                   t100 / 100, (t100 < 0 ? -t100 : t100) % 100);
        }
        delay_ms(500);
    }
}