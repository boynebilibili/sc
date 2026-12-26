#include <inttypes.h>
#include <stdio.h>
#include "sdkconfig.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "smoke.h"
#include "smoke_index.h"
#if CONFIG_PARTICLE_LCD
#include "display.h"
#endif
#if CONFIG_PARTICLE_ESPNOW
#include "telemetry.h"
#endif

#if !CONFIG_PARTICLE_DEMO
_Static_assert(CONFIG_PARTICLE_SDA != CONFIG_PARTICLE_SCL, "SDA and SCL must differ");
#endif

typedef struct {
    esp_err_t error;
    uint32_t first;
    int count;
    smoke_sample_t samples[SMOKE_BATCH_SIZE];
} sensor_event_t;

static QueueHandle_t events;

#if CONFIG_PARTICLE_DEMO
#include "esp_random.h"

// A 30-second sequence at 100 Hz: baseline, rise, plateau, decay.
static smoke_sample_t demo_sample(uint32_t seq)
{
    unsigned t = seq % 3000;
    unsigned level = t < 600 ? 0 : t < 1200 ? (t - 600) * 2 :
                     t < 1500 ? 1200 : t < 2700 ? 2700 - t : 0;
    uint32_t noise = esp_random();
    return (smoke_sample_t){
        .red = 3400 + 12 * level + (noise & 63),
        .ir = 5100 + 18 * level + ((noise >> 6) & 63),
        .green = 2200 + 9 * level + ((noise >> 12) & 63),
    };
}

static void sensor_task(void *arg)
{
    ESP_LOGW("particle", "DEMO: simulated samples, MAX30105 disabled");
    sensor_event_t event = {.count = 2};
    TickType_t next = xTaskGetTickCount();
    for (;;) {
        event.samples[0] = demo_sample(event.first);
        event.samples[1] = demo_sample(event.first + 1);
        (void)xQueueSend(events, &event, 0);
        event.first += 2;
        xTaskDelayUntil(&next, pdMS_TO_TICKS(20));
    }
}
#else
static void sensor_task(void *arg)
{
    ESP_ERROR_CHECK(smoke_init(CONFIG_PARTICLE_SDA, CONFIG_PARTICLE_SCL));
    sensor_event_t event = {0};
    for (;;) {
        event.first = 0;
        event.error = smoke_restart();
        while (event.error == ESP_OK) {
            event.error = smoke_read(event.samples, &event.count);
            if (event.error != ESP_OK) break;
            if (event.count) {
                // Never stall the FIFO reader on a slow serial terminal.
                (void)xQueueSend(events, &event, 0);
                event.first += event.count;
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        event.count = 0;
        xQueueSend(events, &event, portMAX_DELAY);
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

#endif

static void report(uint32_t seq, const smoke_sample_t *sample, smoke_index_t index)
{
#if CONFIG_PARTICLE_ESPNOW
    telemetry_publish(seq, sample, index);
#endif
#if CONFIG_PARTICLE_LCD
    display_update(sample);
#endif
}

static void event_task(void *arg)
{
    sensor_event_t event;
    uint32_t expected = 0;
    bool started = false;
    smoke_filter_t filter = {0};
    for (;;) {
        if (!xQueueReceive(events, &event, portMAX_DELAY)) continue;
        if (event.error != ESP_OK) {
            ESP_LOGW("particle", "Sensor: %s, retry in 2s", esp_err_to_name(event.error));
            report(event.first, NULL, (smoke_index_t){0});
            filter = (smoke_filter_t){0};
            started = false;
            expected = 0;
            continue;
        }
        if (!started) {
#if CONFIG_PARTICLE_DEMO
            puts("demo_sample,red,ir,green");
#else
            puts("sample,red,ir,green");
#endif
            started = true;
        }
        if (expected != event.first) {
            ESP_LOGW("particle", "Dropped %" PRIu32 " samples", event.first - expected);
            filter = (smoke_filter_t){0};
        }
        for (int i = 0; i < event.count; ++i) {
            const smoke_sample_t *s = &event.samples[i];
            uint32_t seq = event.first + i;
            printf("%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 "\n",
                   seq, s->red, s->ir, s->green);
            smoke_index_t index = smoke_index_push(&filter, s->red, s->ir, s->green);
            if (filter.count % 20 == 0) report(seq, s, index);
        }
        expected = event.first + event.count;
    }
}

void app_main(void)
{
#if CONFIG_PARTICLE_LCD
    display_init();
#endif
#if CONFIG_PARTICLE_ESPNOW
    esp_err_t err = telemetry_start();
    if (err != ESP_OK)
        ESP_LOGW("particle", "ESP-NOW disabled: %s", esp_err_to_name(err));
#endif
    events = xQueueCreate(12, sizeof(sensor_event_t));
    ESP_ERROR_CHECK(events ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(event_task, "smoke_events", 4096, NULL, 4, NULL)
                    == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(xTaskCreate(sensor_task, "smoke_sensor", 4096, NULL, 5, NULL)
                    == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}
