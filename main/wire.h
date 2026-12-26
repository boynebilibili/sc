#pragma once
#include "procotol.h"
#include "smoke_index.h"

// Wire format v2: little-endian uint32 fields on ESP32-S3.
typedef struct {
    uint8_t magic[3], valid;
    uint32_t seq, red, ir, green;
    smoke_index_t index;
} frame_t;
_Static_assert(sizeof(frame_t) == 24, "Unexpected telemetry padding");

typedef struct {
    struct FrameHeader header;
    struct HeartbeatData data;
} heartbeat_t;

typedef struct {
    struct FrameHeader header;
    struct AckData data;
} ack_t;

_Static_assert(sizeof(heartbeat_t) == 16 && sizeof(ack_t) == 12, "Check protocol ABI");

