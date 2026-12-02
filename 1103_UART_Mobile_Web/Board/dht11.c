#include "dht11.h"
#include "main.h"

enum { DHT_IDLE, DHT_START_LOW, DHT_CAPTURE };
enum { DHT_PULSES = 41 };

DhtReading dht11;
static uint8_t phase;
static uint32_t phase_start;
static uint32_t cycles_per_us;
static volatile uint32_t high_cycles[DHT_PULSES];
static volatile uint8_t pulse_count;
static volatile uint8_t seen_fall;
static volatile uint8_t seen_rise;
static uint32_t rise_cycle;

void DHT11_Init(void)
{
    EXTI->IMR &= ~DHT11_D_Pin;
    GPIOC->OTYPER |= DHT11_D_Pin;
    HAL_GPIO_WritePin(GPIOC, DHT11_D_Pin, GPIO_PIN_SET);

    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    cycles_per_us = SystemCoreClock / 1000000u;
    phase_start = HAL_GetTick();
}

void DHT11_EdgeIRQ(void)
{
    const uint32_t now = DWT->CYCCNT;
    if ((GPIOC->IDR & DHT11_D_Pin) != 0u) {
        if (seen_fall) {
            rise_cycle = now;
            seen_rise = 1;
        }
    } else {
        seen_fall = 1;
        if (seen_rise && pulse_count < DHT_PULSES) {
            high_cycles[pulse_count] = now - rise_cycle;
            ++pulse_count;
        }
        seen_rise = 0;
    }
}

static DhtStatus Decode(uint8_t raw[5])
{
    if (pulse_count != DHT_PULSES) {
        return DHT11_TIMEOUT;
    }
    if (high_cycles[0] < 60u * cycles_per_us ||
        high_cycles[0] > 110u * cycles_per_us) {
        return DHT11_PULSE_ERROR;
    }
    for (unsigned bit = 0; bit < 40; ++bit) {
        const uint32_t width = high_cycles[bit + 1];
        if (width < 15u * cycles_per_us || width > 100u * cycles_per_us) {
            return DHT11_PULSE_ERROR;
        }
        raw[bit / 8] = (uint8_t)((raw[bit / 8] << 1) |
                                  (width > 48u * cycles_per_us));
    }
    const uint8_t sum = (uint8_t)(raw[0] + raw[1] + raw[2] + raw[3]);
    return sum == raw[4] ? DHT11_OK : DHT11_CHECKSUM_ERROR;
}

void DHT11_Task(void)
{
    const uint32_t elapsed = HAL_GetTick() - phase_start;

    switch (phase) {
    case DHT_IDLE:
        if (elapsed >= 2100u) {
            HAL_GPIO_WritePin(GPIOC, DHT11_D_Pin, GPIO_PIN_RESET);
            MODIFY_REG(GPIOC->MODER, GPIO_MODER_MODER13, GPIO_MODER_MODER13_0);
            phase = DHT_START_LOW;
            phase_start = HAL_GetTick();
            ++dht11.attempts;
        }
        break;

    case DHT_START_LOW:
        if (elapsed >= 20u) {
            pulse_count = seen_rise = seen_fall = 0;
            __HAL_GPIO_EXTI_CLEAR_IT(DHT11_D_Pin);
            EXTI->IMR |= DHT11_D_Pin;
            /* Release the open-drain line. PC13 remains routed to EXTI13. */
            HAL_GPIO_WritePin(GPIOC, DHT11_D_Pin, GPIO_PIN_SET);
            phase = DHT_CAPTURE;
            phase_start = HAL_GetTick();
        }
        break;

    case DHT_CAPTURE:
        if (pulse_count == DHT_PULSES || elapsed >= 12u) {
            uint8_t raw[5] = {0};
            EXTI->IMR &= ~DHT11_D_Pin;
            __HAL_GPIO_EXTI_CLEAR_IT(DHT11_D_Pin);
            dht11.status = Decode(raw);
            if (dht11.status == DHT11_OK) {
                for (unsigned i = 0; i < sizeof(raw); ++i) {
                    dht11.raw[i] = raw[i];
                }
                dht11.valid = 1;
                ++dht11.successes;
            } else {
                ++dht11.failures;
            }
            phase = DHT_IDLE;
            phase_start = HAL_GetTick();
        }
        break;
    }
}
