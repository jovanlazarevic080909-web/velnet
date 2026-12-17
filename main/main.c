// Velnet: Netzwerktester fuer Waveshare ESP32-S3-ETH
#include "app.h"
#include "ble.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "json.h"
#include "lan.h"
#include "nvs_flash.h"
#include "wlan.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char *TAG = "velnet";
static QueueHandle_t s_events;
static char s_name[16];
static bool s_app_mode;                         // Gegenstelle ist die Velnet-App: JSON statt Text

void app_post(event_type_t type, const char *text)
{
    app_event_t ev = { .type = type };
    if (text) strlcpy(ev.text, text, sizeof ev.text);
    if (xQueueSend(s_events, &ev, pdMS_TO_TICKS(100)) != pdTRUE) ESP_LOGW(TAG, "Ereignis verworfen");
}

void out(const char *fmt, ...)
{
    static char buf[512];                       // nur die Haupt-Task ruft out() auf
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= (int)sizeof buf) n = sizeof buf - 1;
    fputs(buf, stdout);
    fflush(stdout);
    if (!s_app_mode) ble_send(buf, n);
}

static void send_json(const char *data, size_t len)
{
    if (s_app_mode) ble_send(data, len);
}

static void help(void)
{
    out("Befehle:\n"
        "lan       Switch, Port, VLANs, IP\n"
        "lldp      LLDP-Paket sofort senden\n"
        "wlan      WLANs suchen\n"
        "mess <Nr> Signal live messen\n"
        "ref       Bezugspunkt für Dämpfung setzen\n"
        "sende <dBm> Sendeleistung des Access Points\n"
        "stop      Messung beenden\n"
        "hilfe     diese Liste\n");
}

static void run_command(char *line)
{
    char *save = NULL;
    const char *cmd = strtok_r(line, " \t\r\n", &save);
    const char *arg = strtok_r(NULL, " \t\r\n", &save);
    if (!cmd) return;
    const int num = arg ? atoi(arg) : -1;

    if (!strcasecmp(cmd, "app")) {
        s_app_mode = true;
        json_begin("hello");
        json_str("name", s_name);
        json_int("api", 1);
        json_end();
        lan_print();
    } else if (!strcasecmp(cmd, "lan")) {
        lan_print();
    } else if (!strcasecmp(cmd, "lldp")) {
        esp_err_t err = lan_send_lldp();
        if (err == ESP_OK) out("LLDP gesendet.\n");
        else if (err == ESP_ERR_INVALID_STATE) out("Kein LAN-Link.\n");
        else out("Fehler: %s\n", esp_err_to_name(err));
    } else if (!strcasecmp(cmd, "wlan")) {
        wlan_scan();
    } else if (!strcasecmp(cmd, "mess")) {
        wlan_measure_start(num);
    } else if (!strcasecmp(cmd, "ref")) {
        wlan_set_reference();
    } else if (!strcasecmp(cmd, "sende")) {
        wlan_set_tx_power(num);
    } else if (!strcasecmp(cmd, "stop")) {
        wlan_measure_stop();
    } else {
        help();
    }
}

static void handle(app_event_t *ev)
{
    switch (ev->type) {
    case EV_BLE_READY:
        s_app_mode = false;
        out("%s bereit.\n", s_name);
        help();
        lan_print();
        break;
    case EV_BLE_GONE:
        s_app_mode = false;
        wlan_measure_stop();
        break;
    case EV_LINK_UP:
        lan_on_link(true);
        lan_send_status();
        out("LAN verbunden, warte auf Switch ...\n");
        break;
    case EV_LINK_DOWN:
        lan_on_link(false);
        lan_send_status();
        out("LAN getrennt.\n");
        break;
    case EV_GOT_IP:
        lan_send_status();
        out("IP per DHCP erhalten.\n");
        break;
    case EV_COMMAND:
        run_command(ev->text);
        break;
    }
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    uint8_t mac[6];
    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_ETH));
    snprintf(s_name, sizeof s_name, "Velnet-%02X%02X", mac[4], mac[5]);
    s_events = xQueueCreate(12, sizeof(app_event_t));
    ESP_ERROR_CHECK(s_events ? ESP_OK : ESP_ERR_NO_MEM);

    json_init(send_json);
    ESP_ERROR_CHECK(wlan_init());
    ESP_ERROR_CHECK(ble_init(s_name));
    // LAN-Fehler (z. B. falsche Pins) sollen WLAN und Bluetooth nicht mitreissen.
    err = lan_init(s_name);
    if (err != ESP_OK) ESP_LOGE(TAG, "LAN nicht verfuegbar: %s", esp_err_to_name(err));

    for (;;) {
        static app_event_t ev;
        const TickType_t wait = wlan_measuring() ? 0 : pdMS_TO_TICKS(200);
        if (xQueueReceive(s_events, &ev, wait) == pdTRUE) handle(&ev);
        lan_tick();
        if (wlan_measuring()) wlan_measure_step();
    }
}
