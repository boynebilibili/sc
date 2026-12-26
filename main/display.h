#pragma once
#include "smoke.h"
void display_init(void);
#if BUILD_GATEWAY
void display_region(int x, int y, int w, int h, const void *pixels);
#else
void display_update(const smoke_sample_t *sample);
#endif
