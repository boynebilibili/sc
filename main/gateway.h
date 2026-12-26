#pragma once
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "wire.h"

#define NODE_LIMIT 12
#define HISTORY_LENGTH 151
typedef struct {
    uint8_t mac[6], type;
    bool online, received;
    TickType_t last_seen, last_data;
    uint32_t uptime;
    frame_t sample;
    uint8_t history[HISTORY_LENGTH]; // 5 Hz, 30 seconds, 255 marks a gap
} node_t;

typedef struct {
    node_t nodes[NODE_LIMIT];
    unsigned count;
} registry_t;

void gateway_ui_start(void);
void gateway_ui_publish(const registry_t *snapshot);
