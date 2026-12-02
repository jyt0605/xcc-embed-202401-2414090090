#ifndef DHT11_H
#define DHT11_H

#include <stdint.h>

typedef enum {
    DHT11_WAIT,
    DHT11_OK,
    DHT11_TIMEOUT,
    DHT11_PULSE_ERROR,
    DHT11_CHECKSUM_ERROR
} DhtStatus;

typedef struct {
    uint32_t attempts;
    uint32_t successes;
    uint32_t failures;
    uint8_t raw[5];
    uint8_t valid;
    DhtStatus status;
} DhtReading;

extern DhtReading dht11;

void DHT11_Init(void);
void DHT11_Task(void);
void DHT11_EdgeIRQ(void);

#endif
