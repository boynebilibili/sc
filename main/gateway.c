#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "radio.h"
#include "gateway.h"
#if CONFIG_PARTICLE_LCD
#include "display.h"
#endif
#if !CONFIG_PARTICLE_ESPNOW
#error "Gateway requires Particle monitor > ESP-NOW telemetry"
#endif

typedef struct {
    uint8_t mac[6];
    bool control;
    union {
        heartbeat_t beat;
        frame_t sample;
    };
} incoming_t;

static QueueHandle_t inbox;

static void receive_cb(const esp_now_recv_info_t *info, const uint8_t *bytes, int len)
{
    if (!info || !bytes) return;
    incoming_t event = {0};
    if (len == sizeof(struct FrameHeader) || len == sizeof(heartbeat_t)) {
        memcpy(&event.beat, bytes, len);
        const struct FrameHeader *h = &event.beat.header;
        if ((h->src_id != NODE_ENV && h->src_id != NODE_PHYSIO) || h->dst_id != NODE_GATEWAY) return;
        bool hello = h->type == MSG_HELLO && h->len == 0 && len == sizeof *h;
        bool beat = h->type == MSG_HEARTBEAT && h->len == sizeof event.beat.data &&
                    len == sizeof event.beat;
        if (!hello && !beat) return;
        event.control = true;
    } else if ((len == sizeof(frame_t) && (!memcmp(bytes, "SM2", 3) || !memcmp(bytes, "SD2", 3))) ||
               (len == 20 && (!memcmp(bytes, "SM1", 3) || !memcmp(bytes, "SD1", 3)))) {
        memcpy(&event.sample, bytes, len);
        const frame_t *s = &event.sample;
        if (s->index.state > INDEX_READY || s->index.value > 100 ||
            s->index.trend > TREND_FALLING) return;
        if (s->valid > 1 || (s->red | s->ir | s->green) > 0x3ffff) return;
    } else return;
    memcpy(event.mac, info->src_addr, sizeof event.mac);
    xQueueSend(inbox, &event, 0);
}

static void acknowledge(const node_t *node, uint8_t type, uint16_t seq)
{
    ack_t ack;
    memset(&ack, 0, sizeof ack);
    ack.header.src_id = NODE_GATEWAY;
    ack.header.dst_id = node->type;
    ack.header.type = MSG_ACK;
    ack.header.seq = seq;
    ack.header.len = sizeof ack.data;
    ack.data.seq = seq;
    ack.data.type = type;
    esp_err_t err = esp_now_send(node->mac, (const uint8_t *)&ack, sizeof ack);
    if (err != ESP_OK) ESP_LOGW("gateway", "ACK: %s", esp_err_to_name(err));
}

void app_main(void)
{
#if CONFIG_PARTICLE_LCD
    display_init();
#endif
    inbox = xQueueCreate(16, sizeof(incoming_t));
    ESP_ERROR_CHECK(inbox ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(radio_init());
    ESP_ERROR_CHECK(esp_now_register_recv_cb(receive_cb));
#if CONFIG_PARTICLE_LCD
    gateway_ui_start();
#endif
    ESP_LOGI("gateway", "Listening on channel %d", CONFIG_PARTICLE_CHANNEL);
    puts("mac,sample,valid,red,ir,green,source,index_state,smoke_index,trend");
    static registry_t registry;
    for (;;) {
        incoming_t msg;
        bool received = xQueueReceive(inbox, &msg, pdMS_TO_TICKS(100)) == pdTRUE;
        TickType_t now = xTaskGetTickCount();
        node_t *node = NULL;
        for (unsigned i = 0; i < registry.count; ++i) {
            node_t *n = &registry.nodes[i];
            if (n->online && now - n->last_seen >= pdMS_TO_TICKS(3000)) {
                n->online = false;
                esp_now_del_peer(n->mac);
                ESP_LOGW("gateway", "Node offline: " MACSTR, MAC2STR(n->mac));
            }
            if (received && !memcmp(n->mac, msg.mac, 6)) node = n;
        }
        if (received && msg.control) {
            const struct FrameHeader *h = &msg.beat.header;
            if (h->type == MSG_HELLO) {
                if (!node && registry.count == NODE_LIMIT) continue;
                if (radio_add_peer(msg.mac) != ESP_OK) continue;
                if (!node) node = &registry.nodes[registry.count++];
                memset(node, 0, sizeof *node);
                memset(node->history, 255, sizeof node->history);
                memcpy(node->mac, msg.mac, 6);
                node->type = h->src_id;
                node->online = true;
                ESP_LOGI("gateway", "Registered type=%u " MACSTR " HELLO seq=%u",
                         node->type, MAC2STR(node->mac), h->seq);
            }
            if (!node || !node->online || node->type != h->src_id) continue;
            node->last_seen = now;
            if (h->type == MSG_HEARTBEAT) node->uptime = msg.beat.data.uptime;
            acknowledge(node, h->type, h->seq);
        } else if (received && node && node->online && node->type == NODE_ENV) {
            const frame_t *f = &msg.sample;
            // Keep history for every node, including those not currently visible.
            uint32_t step = (f->seq - node->sample.seq) / 20;
            if (!node->received || !f->valid || step >= HISTORY_LENGTH) {
                memset(node->history, 255, sizeof node->history);
            } else if (step) {
                memmove(node->history, node->history + step, HISTORY_LENGTH - step);
                memset(node->history + HISTORY_LENGTH - step, 255, step);
            }
            node->history[HISTORY_LENGTH - 1] = f->valid && f->index.state == INDEX_READY
                                                 ? f->index.value : 255;
            node->sample = *f;
            node->received = true;
            node->last_data = now;
            printf(MACSTR ",%" PRIu32 ",%u,%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%s,%u,%u,%u\n",
                   MAC2STR(node->mac), f->seq, f->valid, f->red, f->ir, f->green,
                   f->magic[1] == 'D' ? "DEMO" : "MAX30105",
                   f->index.state, f->index.value, f->index.trend);
        }
#if CONFIG_PARTICLE_LCD
        gateway_ui_publish(&registry);
#endif
    }
}
