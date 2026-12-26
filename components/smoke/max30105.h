#pragma once
#include "driver/i2c_master.h"

#include "smoke.h"

esp_err_t max30105_start(i2c_master_dev_handle_t dev);
// Reads up to 16 complete samples. Reinitialize on errors or overflow.
esp_err_t max30105_read(i2c_master_dev_handle_t dev, smoke_sample_t out[SMOKE_BATCH_SIZE], int *count);
