#pragma once
#include <stdint.h>

enum { INDEX_UNAVAILABLE, INDEX_BASELINE, INDEX_READY };
enum { TREND_STEADY, TREND_RISING, TREND_FALLING };
typedef struct {
    uint8_t state, value, trend, reserved;
} smoke_index_t;

typedef struct {
    uint32_t baseline;
    uint32_t window;
    unsigned count;
    uint8_t history[5];
    unsigned position;
} smoke_filter_t;

// Start with a zeroed filter. Returns a result every 20 samples at 100 Hz.
smoke_index_t smoke_index_push(smoke_filter_t *filter, uint32_t red, uint32_t ir, uint32_t green);
