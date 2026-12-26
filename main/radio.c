#include <string.h>
#include "radio.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

#define TRY(call) ESP_RETURN_ON_ERROR(call, "radio", #call)
static const uint8_t broadcast[6] = {255,255,255,255,255,255};

esp_err_t radio_init(void)
{
    TRY(nvs_flash_init());
    TRY(esp_netif_init());
    TRY(esp_event_loop_create_default());
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    TRY(esp_wifi_init(&cfg));
    TRY(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    TRY(esp_wifi_set_mode(WIFI_MODE_STA));
    TRY(esp_wifi_start());
    TRY(esp_wifi_set_channel(CONFIG_PARTICLE_CHANNEL, WIFI_SECOND_CHAN_NONE));
    TRY(esp_now_init());
    esp_now_peer_info_t peer = {.channel = CONFIG_PARTICLE_CHANNEL, .ifidx = WIFI_IF_STA};
    memcpy(peer.peer_addr, broadcast, sizeof broadcast);
    TRY(esp_now_add_peer(&peer));
    return ESP_OK;
}

esp_err_t radio_broadcast(const void *data, size_t size)
{
    return esp_now_send(broadcast, data, size);
}

esp_err_t radio_add_peer(const uint8_t mac[6])
{
    if (esp_now_is_peer_exist(mac)) return ESP_OK;
    esp_now_peer_info_t peer = {.channel = CONFIG_PARTICLE_CHANNEL, .ifidx = WIFI_IF_STA};
    memcpy(peer.peer_addr, mac, sizeof peer.peer_addr);
    return esp_now_add_peer(&peer);
}
