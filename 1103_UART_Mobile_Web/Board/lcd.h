#ifndef BOARD_LCD_H
#define BOARD_LCD_H

#include "main.h"

#define WHITE 0xffffu
#define BLACK 0x0000u
#define BLUE  0x001fu
#define RED   0xf800u
#define GREEN 0x07e0u

typedef struct {
    uint16_t width;
    uint16_t height;
    uint16_t id;
} LcdDevice;

extern LcdDevice lcddev;

void LCD_Init(void);
void LCD_Fill(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t color);
void LCD_ShowString(uint16_t x, uint16_t y, const uint8_t *text,
                    uint16_t foreground, uint16_t background, uint8_t height);

#endif
