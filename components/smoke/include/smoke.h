#pragma once
#include <stdint.h>
#include "esp_err.h"

#define SMOKE_BATCH_SIZE 16

// Raw 18-bit ADC counts, not calibrated mass concentrations.
typedef struct {
    uint32_t red, ir, green;
} smoke_sample_t;

// Single owner, dedicated I2C port 0. Call init once, then restart to begin.
esp_err_t smoke_init(int sda, int scl);
esp_err_t smoke_restart(void);
// A successful poll may return zero samples. Restart on any read error.
esp_err_t smoke_read(smoke_sample_t out[SMOKE_BATCH_SIZE], int *count);
esp_err_t smoke_deinit(void);
