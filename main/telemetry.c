#include <inttypes.h>
#include <stdatomic.h>
#include <string.h>
#include "telemetry.h"
#include "wire.h"
#include "radio.h"
#include "esp_random.h"
#include "esp_check.h"
#include "esp_mac.h"
#include "esp_now.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#define TAG "espnow"
#define TRY(call) ESP_RETURN_ON_ERROR(call, TAG, #call)
typedef struct {
    ack_t ack;
    uint8_t mac[6];
} received_t;

static QueueHandle_t tx, rx;
static TaskHandle_t worker;

static atomic_bool online;

bool telemetry_gateway_online(void)
{
    return atomic_load(&online);
}

static void receive_cb(const esp_now_recv_info_t *info, const uint8_t *bytes, int len)
{
    if (!info || !bytes) return;
    received_t msg = {0};
    if (len != sizeof(ack_t)) return;
    memcpy(&msg.ack, bytes, sizeof msg.ack);
    const struct FrameHeader *h = &msg.ack.header;
    if (h->src_id != NODE_GATEWAY || h->dst_id != NODE_ENV ||
        h->type != MSG_ACK || h->len != sizeof(struct AckData) ||
        msg.ack.data.result != 0) return;
    memcpy(msg.mac, info->src_addr, sizeof msg.mac);
    xQueueSend(rx, &msg, 0);
}

static void sent_cb(const esp_now_send_info_t *info, esp_now_send_status_t status)
{
    (void)info;
    xTaskNotify(worker, status == ESP_NOW_SEND_SUCCESS ? 1 : 2, eSetValueWithOverwrite);
}

static void radio_task(void *arg)
{
    bool pending = false, awaiting = false;
    uint16_t last_seq = (uint16_t)esp_random();
    bool first = true;
    uint8_t gateway[6] = {0};
    uint8_t request = MSG_HELLO;
    TickType_t sent_at = 0, ack_at = 0;
    for (;;) {
        if (telemetry_gateway_online() &&
            xTaskGetTickCount() - ack_at >= pdMS_TO_TICKS(3000)) {
            atomic_store(&online, false);
            awaiting = false;
            first = true;
            esp_now_del_peer(gateway);
            ESP_LOGW(TAG, "Gateway offline, registering again");
        }
        received_t msg;
        if (xQueueReceive(rx, &msg, pdMS_TO_TICKS(20))) {
            TickType_t now = xTaskGetTickCount();
            if (awaiting && msg.ack.data.seq == last_seq && msg.ack.data.type == request &&
                now - sent_at < pdMS_TO_TICKS(1000)) {
                if (request == MSG_HELLO) {
                    if (radio_add_peer(msg.mac) != ESP_OK) continue;
                    memcpy(gateway, msg.mac, sizeof gateway);
                    atomic_store(&online, true);
                    ESP_LOGI(TAG, "Registered gateway: " MACSTR " HELLO ACK seq=%u",
                             MAC2STR(gateway), last_seq);
                } else if (memcmp(msg.mac, gateway, sizeof gateway)) continue;
                awaiting = false;
                ack_at = now;
            }
        }
        uint32_t result;
        if (pending && xTaskNotifyWait(0, UINT32_MAX, &result, 0)) {
            pending = false;
            if (result != 1) ESP_LOGW(TAG, "Send failed");
        }
        frame_t frame;
        if (pending) continue;
        TickType_t now = xTaskGetTickCount();
        if (first || now - sent_at >= pdMS_TO_TICKS(1000)) {
            first = false;
            sent_at = now;
            heartbeat_t beat;
            memset(&beat, 0, sizeof beat);
            beat.header.src_id = NODE_ENV;
            beat.header.dst_id = NODE_GATEWAY;
            request = telemetry_gateway_online() ? MSG_HEARTBEAT : MSG_HELLO;
            beat.header.type = request;
            beat.header.seq = ++last_seq;
            if (request == MSG_HELLO) {
                ESP_LOGI(TAG, "Registering ENV HELLO seq=%u", last_seq);
                pending = radio_broadcast(&beat.header, sizeof beat.header) == ESP_OK;
            } else {
                beat.header.len = sizeof beat.data;
                beat.data.uptime = pdTICKS_TO_MS(now);
                pending = esp_now_send(gateway, (const uint8_t *)&beat, sizeof beat) == ESP_OK;
            }
            awaiting = pending;
            if (!pending) ESP_LOGW(TAG, "Control send failed");
        } else if (telemetry_gateway_online() && xQueueReceive(tx, &frame, 0)) {
            esp_err_t err = esp_now_send(gateway, (const uint8_t *)&frame, sizeof frame);
            pending = err == ESP_OK;
            if (!pending) ESP_LOGW(TAG, "Send: %s", esp_err_to_name(err));
        }
    }
}

esp_err_t telemetry_start(void)
{
    TRY(radio_init());
    tx = xQueueCreate(1, sizeof(frame_t));
    rx = xQueueCreate(12, sizeof(received_t));
    if (!tx || !rx) return ESP_ERR_NO_MEM;
    TRY(esp_now_register_recv_cb(receive_cb));
    TRY(esp_now_register_send_cb(sent_cb));
    if (xTaskCreate(radio_task, "espnow_io", 4096, NULL, 3, &worker) != pdPASS)
        return ESP_ERR_NO_MEM;
    ESP_LOGI(TAG, "Broadcast on channel %d", CONFIG_PARTICLE_CHANNEL);
    return ESP_OK;
}

void telemetry_publish(uint32_t sequence, const smoke_sample_t *sample, smoke_index_t index)
{
    if (!worker) return;
    frame_t f = {.magic = {'S','M','2'}, .seq = sequence, .valid = sample != NULL};
#if CONFIG_PARTICLE_DEMO
    f.magic[1] = 'D'; // SD2 distinguishes synthetic data from SM2 measurements.
#endif
    if (sample) {
        f.index = index;
        f.red = sample->red;
        f.ir = sample->ir;
        f.green = sample->green;
    }
    xQueueOverwrite(tx, &f);
}
