#include "clock_monitor.h"
#include "dht11.h"
#include "lcd.h"
#include "tim.h"
#include "usart.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint8_t year, month, day, weekday;
    uint8_t hour, minute, second;
} DateTime;

typedef struct {
    uint32_t accepted_packets, rejected_packets, uart_errors;
    uint8_t ack;
} ProtocolStats;

static volatile DateTime clock_time;
static volatile bool clock_set;
static volatile ProtocolStats protocol_stats;

enum { RX_CAPACITY = 512, PACKET_SIZE = 7 };
static volatile uint16_t rx_head, rx_tail;
static volatile bool rx_restart;
static volatile uint8_t rx_queue[RX_CAPACITY];
static uint8_t rx_byte, packet[PACKET_SIZE], packet_length;

static void SendLine(const char *line)
{
    /* At 115200 bps these short lines take only a few milliseconds. */
    HAL_UART_Transmit(&huart1, (const uint8_t *)line, (uint16_t)strlen(line), 10);
}

static bool ValidDateTime(const DateTime *value)
{
    static const uint8_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

    if (value->year > 99 || value->month < 1 || value->month > 12) {
        return false;
    }
    uint8_t max_day = days[value->month - 1];
    if (value->month == 2 && value->year % 4 == 0) {
        ++max_day; /* This shortcut holds for every year in 2000 through 2099. */
    }
    return value->day >= 1 && value->day <= max_day &&
           value->weekday >= 1 && value->weekday <= 7 &&
           value->hour < 24 && value->minute < 60 && value->second < 60;
}

static void HandleUart(void)
{
    if (rx_restart) {
        const uint32_t primask = __get_PRIMASK();
        __disable_irq();
        rx_tail = rx_head;
        packet_length = 0;
        rx_restart = false;
        __set_PRIMASK(primask);
    }

    for (unsigned processed = 0; processed < 16 && rx_tail != rx_head && !rx_restart; ++processed) {
        packet[packet_length++] = rx_queue[rx_tail];
        rx_tail = (rx_tail + 1u) % RX_CAPACITY;
        char ack_line[12];
        snprintf(ack_line, sizeof(ack_line), "ACK,%u\n", (unsigned)++protocol_stats.ack);
        if (packet_length == PACKET_SIZE) {
            DateTime next = {packet[0], packet[1], packet[2], packet[3],
                             packet[4], packet[5], packet[6]};
            packet_length = 0;
            const bool valid = ValidDateTime(&next);
            if (valid) {
                const uint32_t primask = __get_PRIMASK();
                __disable_irq();
                clock_time = next;
                clock_set = true;
                /* The incoming second starts a fresh one-second TIM6 period. */
                __HAL_TIM_SET_COUNTER(&htim6, 0);
                __HAL_TIM_CLEAR_FLAG(&htim6, TIM_FLAG_UPDATE);
                __set_PRIMASK(primask);
                ++protocol_stats.accepted_packets;
            } else {
                ++protocol_stats.rejected_packets;
            }
            SendLine(ack_line);
            SendLine(valid ? "TIME,OK\n" : "TIME,INVALID\n");
        } else {
            SendLine(ack_line);
        }
    }
}

static void ReportReading(void)
{
    static uint32_t reported;
    const uint32_t completed = dht11.successes + dht11.failures;
    if (reported == completed) {
        return;
    }
    reported = completed;

    char line[64];
    if (dht11.status == DHT11_OK) {
        const char *sign = (dht11.raw[3] & 0x80u) ? "-" : "";
        snprintf(line, sizeof(line), "ENV,%lu,%s%u.%u,%u.%u,OK\n",
                 (unsigned long)completed, sign, (unsigned)dht11.raw[2],
                 (unsigned)(dht11.raw[3] & 0x7fu),
                 (unsigned)dht11.raw[0], (unsigned)dht11.raw[1]);
    } else {
        snprintf(line, sizeof(line), "ERR,DHT11,%u\n", (unsigned)dht11.status);
    }
    SendLine(line);
}

static void DrawCentered(const char *text, uint16_t y, uint8_t height,
                         uint16_t foreground, uint16_t background)
{
    const uint16_t width = (uint16_t)(strlen(text) * (height / 2u));
    LCD_ShowString((lcddev.width - width) / 2u, y, (const uint8_t *)text,
                   foreground, background, height);
}

static void UpdateLCD(void)
{
    static const char *const weeks[] = {
        "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"
    };
    static const char *const statuses[] = {
        "DHT11: WAIT", "DHT11: OK", "DHT11: TIMEOUT", "DHT11: PULSE ERROR", "DHT11: CHECKSUM ERROR"
    };
    static char previous_time[9];
    static char previous_date[32];
    static uint32_t displayed_readings = UINT32_MAX;
    char text[32];

    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    const DateTime now = clock_time;
    const bool synced = clock_set;
    __set_PRIMASK(primask);

    snprintf(text, sizeof(text), "%02u:%02u:%02u",
             (unsigned)now.hour, (unsigned)now.minute, (unsigned)now.second);
    if (strcmp(previous_time, text) != 0) {
        DrawCentered(text, 64, 32, RED, GREEN);
        strcpy(previous_time, text);
    }

    if (synced) {
        snprintf(text, sizeof(text), "20%02u-%02u-%02u  %s",
                 (unsigned)now.year, (unsigned)now.month, (unsigned)now.day,
                 weeks[now.weekday - 1]);
    } else {
        strcpy(text, "Waiting for PC time");
    }
    if (strcmp(previous_date, text) != 0) {
        LCD_Fill(0, 100, lcddev.width, 116, WHITE);
        DrawCentered(text, 100, 16, BLACK, WHITE);
        strcpy(previous_date, text);
    }

    const uint32_t completed = dht11.successes + dht11.failures;
    if (displayed_readings != completed) {
        if (dht11.valid) {
            const char *sign = (dht11.raw[3] & 0x80u) ? "-" : "";
            snprintf(text, sizeof(text), "Temp: %s%u.%u C", sign,
                     (unsigned)dht11.raw[2], (unsigned)(dht11.raw[3] & 0x7fu));
        } else {
            strcpy(text, "Temp: --.- C");
        }
        LCD_Fill(0, 120, lcddev.width, 168, BLUE);
        LCD_ShowString(16, 120, (const uint8_t *)text, WHITE, BLUE, 24);
        if (dht11.valid) {
            snprintf(text, sizeof(text), "Humi: %u.%u %%RH",
                     (unsigned)dht11.raw[0], (unsigned)dht11.raw[1]);
        } else {
            strcpy(text, "Humi: --.- %RH");
        }
        LCD_ShowString(16, 144, (const uint8_t *)text, WHITE, BLUE, 24);

        LCD_Fill(0, 208, lcddev.width, 224, BLUE);
        LCD_ShowString(16, 208, (const uint8_t *)statuses[dht11.status], WHITE, BLUE, 16);
        displayed_readings = completed;
    }
}

static const uint16_t key_pins[] = {GPIO_PIN_0, GPIO_PIN_1, GPIO_PIN_2};
static volatile uint8_t key_pending;

static void HandleKeys(void)
{
    static uint32_t key_seen[3];
    static uint8_t pressed;
    static uint8_t debouncing;
    const uint32_t tick = HAL_GetTick();

    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    const uint8_t falling = key_pending;
    key_pending = 0;
    __set_PRIMASK(primask);

    for (unsigned i = 0; i < 3; ++i) {
        const uint8_t mask = 1u << i;
        if ((falling & mask) != 0u) {
            key_seen[i] = tick;
            debouncing |= mask;
        }
        if (HAL_GPIO_ReadPin(GPIOE, key_pins[i]) == GPIO_PIN_SET) {
            if (tick - key_seen[i] >= 25u) {
                pressed &= (uint8_t)~mask;
                debouncing &= (uint8_t)~mask;
            }
        } else if ((debouncing & mask) != 0u && (pressed & mask) == 0u &&
                   tick - key_seen[i] >= 25u) {
            pressed |= mask;
            debouncing &= (uint8_t)~mask;
            __disable_irq();
            if (i == 0) {
                clock_time.hour = (clock_time.hour + 1u) % 24u;
            } else if (i == 1) {
                clock_time.minute = (clock_time.minute + 1u) % 60u;
            } else {
                clock_time.second = (clock_time.second + 1u) % 60u;
            }
            __set_PRIMASK(primask);
        }
    }
}

static void ScanDigits(void)
{
    static const uint8_t segments[] = {0xc0, 0xf9, 0xa4, 0xb0, 0x99,
                                       0x92, 0x82, 0xf8, 0x80, 0x90};
    static uint8_t digits[6];
    static uint8_t index;
    if (index == 0) {
        const uint32_t primask = __get_PRIMASK();
        __disable_irq();
        const DateTime now = clock_time;
        __set_PRIMASK(primask);
        digits[0] = now.hour / 10u;
        digits[1] = now.hour % 10u;
        digits[2] = now.minute / 10u;
        digits[3] = now.minute % 10u;
        digits[4] = now.second / 10u;
        digits[5] = now.second % 10u;
    }
    uint8_t pattern = segments[digits[index]];
    if (index == 1 || index == 3) {
        pattern &= 0x7fu;
    }
    const uint8_t select = (uint8_t)~(1u << index);
    *(volatile uint16_t *)0x68000000u = (uint16_t)(select << 8) | pattern;
    index = (index + 1u) % 6u;
}

void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *timer)
{
    if (timer->Instance == TIM6) {
        if (++clock_time.second == 60u) {
            clock_time.second = 0;
            if (++clock_time.minute == 60u) {
                clock_time.minute = 0;
                clock_time.hour = (clock_time.hour + 1u) % 24u;
            }
        }
    } else if (timer->Instance == TIM7) {
        ScanDigits();
    }
}

void HAL_GPIO_EXTI_Callback(uint16_t pin)
{
    if (pin == DHT11_D_Pin) {
        DHT11_EdgeIRQ();
    } else if ((pin & (GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2)) != 0u) {
        key_pending |= (uint8_t)pin;
    }
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *uart)
{
    if (uart->Instance == USART1) {
        const uint16_t next = (rx_head + 1u) % RX_CAPACITY;
        if (next == rx_tail) {
            rx_restart = true;
            ++protocol_stats.uart_errors;
        } else if (!rx_restart) {
            rx_queue[rx_head] = rx_byte;
            rx_head = next;
        }
        HAL_UART_Receive_IT(uart, &rx_byte, 1);
    }
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *uart)
{
    if (uart->Instance == USART1) {
        ++protocol_stats.uart_errors;
        rx_restart = true;
        if (uart->RxState == HAL_UART_STATE_READY) {
            HAL_UART_Receive_IT(uart, &rx_byte, 1);
        }
    }
}

void ClockMonitor_Init(void)
{
    DHT11_Init();
    __HAL_TIM_CLEAR_FLAG(&htim6, TIM_FLAG_UPDATE);
    __HAL_TIM_CLEAR_FLAG(&htim7, TIM_FLAG_UPDATE);
    HAL_TIM_Base_Start_IT(&htim6);
    HAL_TIM_Base_Start_IT(&htim7);
    HAL_UART_Receive_IT(&huart1, &rx_byte, 1);

    LCD_Init();
    LCD_Fill(0, 0, lcddev.width, 120, WHITE);
    LCD_Fill(0, 120, lcddev.width, lcddev.height, BLUE);
    DrawCentered("USART Clock + DHT11 Monitor", 24, 16, BLUE, WHITE);
    LCD_Fill(80, 64, 240, 96, GREEN);
    SendLine("Hello World\n");
}

void ClockMonitor_Run(void)
{
    HandleUart();
    HandleKeys();
    DHT11_Task();
    ReportReading();
    UpdateLCD();
}
