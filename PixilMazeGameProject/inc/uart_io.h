// uart_io.h
// Serial I/O header for Pixil Maze: Dungeons Escape on the STM32L476RG
// Leave USE_BARE_METAL_UART at 1 for the Nucleo board over USART2 at 115200 baud
// Change it to 0 only if testing on a PC or using HAL printf instead

#ifndef UART_IO_H
#define UART_IO_H

#include <stdint.h>

// Default to bare metal USART2 mode unless overridden by compiler flags
#ifndef USE_BARE_METAL_UART
#define USE_BARE_METAL_UART 1
#endif

// Hardware setup and basic output functions
void io_init(void);                     /* sets up clocks, pins, and USART2 */
void io_putc(char c);                   /* sends one character to the terminal */
void io_puts(const char *str);          /* sends a full string to the terminal */
void io_put_int(int32_t val);           /* prints a signed number as text */

// Input and screen helper functions
char io_getc(void);                     /* waits for and reads one character */
void io_getline(char *buf, int max_len); /* reads a line until Enter is pressed */
int  io_read_int(void);                 /* reads a line and converts it to an int */
void io_clear_screen(void);             /* clears the terminal display */

#endif /* UART_IO_H */
