/*
 * HD44780 character LCD, 4-bit bus on PB4..PB7, RS = PB9, EN = PB8,
 * RW = PB3 (held low: write only, so fixed delays instead of busy flag).
 */
#ifndef LCD_H
#define LCD_H

#include <stdint.h>

#define LCD_COLS 8
#define LCD_ROWS 2

void lcd_init(void);
void lcd_clear(void);
// Writes text at (col, row), padded with spaces to `width` characters
void lcd_print(uint8_t col, uint8_t row, const char *text, uint8_t width);
// Custom character 0..7 from 8 rows of 5 bits
void lcd_define_char(uint8_t index, const uint8_t rows[8]);

#endif
