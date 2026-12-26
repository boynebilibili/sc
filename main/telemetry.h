#pragma once
#include <stdbool.h>
#include "smoke.h"
#include "smoke_index.h"

esp_err_t telemetry_start(void);
// NULL reports an unavailable sensor. Only the latest pending report is kept.
void telemetry_publish(uint32_t sequence, const smoke_sample_t *sample, smoke_index_t index);

bool telemetry_gateway_online(void);
