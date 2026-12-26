#pragma once
#include "esp_now.h"

esp_err_t radio_init(void);
esp_err_t radio_broadcast(const void *data, size_t size);
esp_err_t radio_add_peer(const uint8_t mac[6]);
