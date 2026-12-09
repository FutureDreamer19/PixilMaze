// uart_io.c
// Bare metal USART2 driver for the STM32F401RE Nucleo board
// Uses the 16 MHz HSI clock to run at 115200 baud (8N1) over the STLINK USB port

#include "../inc/uart_io.h"

#if USE_BARE_METAL_UART

// Base addresses for the STM32F401RE peripherals we need
#define RCC_BASE        0x40023800UL    /* Reset and Clock Control base */
#define GPIOA_BASE      0x40020000UL    /* Port A GPIO base for PA2 and PA3 */
#define USART2_BASE     0x40004400UL    /* USART2 serial peripheral base */

// Clock control registers
#define RCC_CR          (*(volatile uint32_t *)(RCC_BASE + 0x00UL))    /* clock control */
#define RCC_CFGR        (*(volatile uint32_t *)(RCC_BASE + 0x08UL))    /* clock switch config */
#define RCC_AHB1ENR     (*(volatile uint32_t *)(RCC_BASE + 0x30UL))    /* GPIOA clock enable */
#define RCC_APB1ENR     (*(volatile uint32_t *)(RCC_BASE + 0x40UL))    /* USART2 clock enable */

// GPIOA registers for the TX and RX pins
#define GPIOA_MODER     (*(volatile uint32_t *)(GPIOA_BASE + 0x00UL))  /* pin mode register */
#define GPIOA_AFRL      (*(volatile uint32_t *)(GPIOA_BASE + 0x20UL))  /* alternate function low */

// USART2 registers for status flags, data, baud rate, and control
#define USART2_SR       (*(volatile uint32_t *)(USART2_BASE + 0x00UL)) /* status flags register */
#define USART2_DR       (*(volatile uint32_t *)(USART2_BASE + 0x04UL)) /* transmit and receive data */
#define USART2_BRR      (*(volatile uint32_t *)(USART2_BASE + 0x08UL)) /* baud rate divider */
#define USART2_CR1      (*(volatile uint32_t *)(USART2_BASE + 0x0CUL)) /* main USART2 control */

// Sets up the 16 MHz HSI clock, GPIOA pins PA2 and PA3, and USART2 at 115200 baud
void io_init(void) {
    // Make sure the 16 MHz internal HSI clock is enabled and ready
    RCC_CR |= (1UL << 0);                  /* turn on HSI */
    while ((RCC_CR & (1UL << 1)) == 0);    /* wait for HSI ready flag */

    // Select HSI as the system clock so baud math is exact
    RCC_CFGR &= ~0x3UL;
    while (((RCC_CFGR >> 2) & 0x3UL) != 0x0UL); /* wait until HSI is active */

    // Turn on peripheral clocks for Port A and USART2
    RCC_AHB1ENR |= (1UL << 0);             /* enable GPIOA clock */
    RCC_APB1ENR |= (1UL << 17);            /* enable USART2 clock */

    // Put PA2 (TX) and PA3 (RX) into alternate function mode (binary 10)
    GPIOA_MODER &= ~((3UL << 4) | (3UL << 6));
    GPIOA_MODER |=  ((2UL << 4) | (2UL << 6));

    // Set both pins to AF7 so they route internally to USART2
    GPIOA_AFRL  &= ~((0xFUL << 8) | (0xFUL << 12));
    GPIOA_AFRL  |=  ((7UL   << 8) | (7UL   << 12));

    // Set baud rate to 115200 (16000000 / 115200 = 139) and turn on TX, RX, and USART2
    USART2_CR1 = 0;                        /* turn off USART2 while changing settings */
    USART2_BRR = 139UL;                    /* divider for 115200 baud at 16 MHz */
    USART2_CR1 = (1UL << 13) | (1UL << 3) | (1UL << 2); /* enable USART2, TX, and RX */
}

// Sends one character out over USART2
void io_putc(char c) {
    // Add a carriage return before newline so serial terminals start back at column 1
    if (c == '\n') {
        while ((USART2_SR & (1UL << 7)) == 0); /* wait until TX buffer is empty */
        USART2_DR = '\r';                      /* send carriage return */
    }
    while ((USART2_SR & (1UL << 7)) == 0);     /* wait until TX buffer is empty */
    USART2_DR = (uint8_t)c;                    /* write byte to data register */
}

// Waits for one character from the keyboard over USART2
char io_getc(void) {
    while ((USART2_SR & (1UL << 5)) == 0);     /* wait until a byte arrives */
    return (char)(USART2_DR & 0xFFU);          /* read lowest 8 bits */
}

#else

#include <stdio.h>

// Fallback standard I/O functions for testing on a PC
void io_init(void) {
    /* nothing to set up on PC */
}

void io_putc(char c) {
    putchar((int)c);
    fflush(stdout); /* push output right away */
}

char io_getc(void) {
    int ch = getchar();
    return (ch == EOF) ? '\n' : (char)ch;
}

#endif

// Prints a full null terminated string one character at a time
void io_puts(const char *str) {
    while (*str) {
        io_putc(*str++); /* send current char and move to next */
    }
}

// Converts a signed integer to text and prints it without needing printf
void io_put_int(int32_t val) {
    char buf[12]; /* holds digits in reverse order */
    int i = 0;

    // Handle zero right away so the loop does not print nothing
    if (val == 0) {
        io_putc('0');
        return;
    }

    // Print minus sign and flip negative values to positive
    if (val < 0) {
        io_putc('-');
        val = -val;
    }

    // Peel off digits from right to left using modulo 10
    while (val > 0 && i < 11) {
        buf[i++] = (char)('0' + (val % 10));
        val /= 10;
    }

    // Print the stored digits back out in the right order
    while (i > 0) {
        io_putc(buf[--i]);
    }
}

// Reads a line of text until Enter is pressed and handles backspace
void io_getline(char *buf, int max_len) {
    int idx = 0;
    char c;
    while (1) {
        c = io_getc();

        // Stop reading once the user presses Enter
        if (c == '\r' || c == '\n') {
            if (idx == 0 && c == '\n') {
                #if USE_BARE_METAL_UART
                io_putc('\n');
                break;
                #else
                break;
                #endif
            }
            #if USE_BARE_METAL_UART
            io_putc('\n'); /* echo newline to move terminal cursor down */
            #endif
            break;
        } else if ((c == '\b' || c == 127) && idx > 0) {
            // Remove the last character when Backspace or Delete is pressed
            idx--;
            #if USE_BARE_METAL_UART
            io_puts("\b \b"); /* erase the character on the terminal screen */
            #endif
        } else if (c >= 32 && c <= 126 && idx < max_len - 1) {
            // Store normal printable ASCII characters if buffer still has room
            buf[idx++] = c;
            #if USE_BARE_METAL_UART
            io_putc(c); /* echo what the user typed */
            #endif
        }
    }
    buf[idx] = '\0'; /* end the string with a null terminator */
}

// Reads a line of text and turns it into a signed integer
int io_read_int(void) {
    char buf[16];
    int sign = 1;
    int result = 0;
    int i = 0;

    io_getline(buf, sizeof(buf));
    while (buf[i] == ' ') i++; /* skip leading spaces */

    // Check if the user typed a negative number
    if (buf[i] == '-') {
        sign = -1;
        i++;
    }

    // Build the integer one digit at a time
    while (buf[i] >= '0' && buf[i] <= '9') {
        result = result * 10 + (buf[i] - '0');
        i++;
    }
    return sign * result;
}

// Clears the terminal window and puts the cursor back at the top left
void io_clear_screen(void) {
    io_puts("\033[2J\033[H"); /* ANSI clear screen and home cursor code */
}
