#include "smoke_index.h"

smoke_index_t smoke_index_push(smoke_filter_t *f, uint32_t red, uint32_t ir, uint32_t green)
{
    // The first 200 samples define the reference in clean air.
    uint32_t sum = red + ir + green;
    if (f->count < 200) {
        f->baseline += sum;
        ++f->count;
        return (smoke_index_t){.state = INDEX_BASELINE};
    }
    f->window += sum;
    if (++f->count != 220) return (smoke_index_t){0};
    f->count = 200;
    uint32_t signal = f->window * 10;
    f->window = 0;
    if (!f->baseline) return (smoke_index_t){0};

    // Relative display scale only: four baseline units of increase span 0..100.
    uint32_t excess = signal > f->baseline ? signal - f->baseline : 0;
    unsigned score = ((uint64_t)excess * 25 + f->baseline / 2) / f->baseline;
    if (score > 100) score = 100;
    int delta = (int)score - f->history[f->position];
    f->history[f->position] = score;
    f->position = (f->position + 1) % 5;
    return (smoke_index_t){
        .state = INDEX_READY, .value = score,
        .trend = delta >= 2 ? TREND_RISING : delta <= -2 ? TREND_FALLING : TREND_STEADY,
    };
}
