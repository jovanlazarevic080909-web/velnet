#include "wlan.h"
#include "app.h"
#include "esp_check.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "json.h"
#include "freertos/task.h"
#include <math.h>
#include <string.h>

#define MAX_APS 40
#define AVG_LEN 8

static const char *TAG = "wlan";
static wifi_ap_record_t s_aps[MAX_APS];
static uint16_t s_count;
static int s_tx_dbm = CONFIG_VELNET_AP_TX_DBM;

static struct {
    bool active, has_ref;
    wifi_ap_record_t ap;
    int8_t ring[AVG_LEN];
    int samples, min, max, misses;
    float ref;
} m;

esp_err_t wlan_init(void)
{
    const wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&cfg), TAG, "init");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "storage");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "mode");
    ESP_RETURN_ON_ERROR(esp_wifi_set_country_code("DE", true), TAG, "country");   // Kanal 1-13
    return esp_wifi_start();
}

static const char *security(wifi_auth_mode_t a)
{
    switch (a) {
    case WIFI_AUTH_OPEN: return "offen!";
    case WIFI_AUTH_WEP: return "WEP!";
    case WIFI_AUTH_WPA_PSK: return "WPA!";
    case WIFI_AUTH_WPA2_PSK: return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2";
    case WIFI_AUTH_WPA3_PSK: return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3";
    case WIFI_AUTH_OWE: return "OWE";
    default: return "Enterprise/andere";
    }
}

static const char *quality(int rssi)
{
    if (rssi >= -55) return "sehr gut";
    if (rssi >= -67) return "gut";
    if (rssi >= -75) return "mäßig";
    if (rssi >= -82) return "schwach";
    return "unbrauchbar";
}

// SSIDs sind fremde Daten: Steuerzeichen ersetzen.
static const char *ssid_text(const wifi_ap_record_t *ap, char buf[33])
{
    if (!ap->ssid[0]) return "(versteckt)";
    strlcpy(buf, (const char *)ap->ssid, 33);
    for (char *c = buf; *c; c++) if ((unsigned char)*c < 0x20 || *c == 0x7f) *c = ' ';
    return buf;
}

static void send_scan_done(int best)
{
    json_begin("scan");
    json_int("busy", 0);
    json_int("best", best);
    json_end();
}

static int print_channels(void)
{
    static const uint8_t candidates[] = { 1, 6, 11 };
    float load[14] = { 0 };
    int aps[14] = { 0 };
    for (int i = 0; i < s_count; i++) {
        const int ch = s_aps[i].primary;
        if (ch < 1 || ch > 13) continue;
        aps[ch]++;
        for (int c = 1; c <= 13; c++) {         // 20-MHz-Kanaele ueberlappen bis Abstand 4
            const int d = abs(c - ch);
            if (d < 5) load[c] += powf(10, s_aps[i].rssi / 10.0f) * (5 - d) / 5.0f;
        }
    }
    out("Kanäle belegt:");
    for (int c = 1; c <= 13; c++) if (aps[c]) out(" K%d:%d", c, aps[c]);
    int best = candidates[0];
    for (int i = 1; i < 3; i++) if (load[candidates[i]] < load[best]) best = candidates[i];
    out("\nAm wenigsten gestört (1/6/11): Kanal %d\n", best);
    return best;
}

void wlan_scan(void)
{
    wlan_measure_stop();
    out("Suche WLANs (2,4 GHz) ...\n");
    json_begin("scan");
    json_int("busy", 1);
    json_end();
    const wifi_scan_config_t cfg = { .show_hidden = true };
    esp_err_t err = esp_wifi_scan_start(&cfg, true);
    s_count = MAX_APS;
    if (err == ESP_OK) err = esp_wifi_scan_get_ap_records(&s_count, s_aps);
    if (err != ESP_OK) {
        s_count = 0;
        out("WLAN-Scan fehlgeschlagen: %s\n", esp_err_to_name(err));
        json_begin("err");
        json_str("msg", "WLAN-Suche fehlgeschlagen. Bitte noch einmal versuchen.");
        json_end();
        send_scan_done(0);
        return;
    }
    if (!s_count) {
        out("Keine WLANs gefunden.\n");
        send_scan_done(0);
        return;
    }
    for (int i = 0; i < s_count; i++) {          // Treiber liefert nach Pegel sortiert
        const wifi_ap_record_t *a = &s_aps[i];
        char name[33];
        out("%2d) %s\n    %d dBm (%s)  K%d  %s  Dämpfung ~%d dB\n", i + 1, ssid_text(a, name),
            a->rssi, quality(a->rssi), a->primary, security(a->authmode), s_tx_dbm - a->rssi);
        json_begin("ap");
        json_int("nr", i + 1);
        json_str("ssid", a->ssid[0] ? ssid_text(a, name) : "");
        json_int("rssi", a->rssi);
        json_int("ch", a->primary);
        json_str("sec", security(a->authmode));
        json_end();
    }
    send_scan_done(print_channels());
    out("Live messen: mess <Nr>\n");
}

static void send_measuring(bool on)
{
    json_begin("meas");
    json_int("on", on);
    json_end();
}

void wlan_measure_start(int number)
{
    if (number < 1 || number > s_count) {
        out("Erst 'wlan' eingeben, dann 'mess <Nr>' mit einer Nummer aus der Liste.\n");
        return;
    }
    memset(&m, 0, sizeof m);
    m.ap = s_aps[number - 1];
    m.active = true;
    char name[33];
    out("Messe %s auf Kanal %d. 'ref' setzt den Bezugspunkt, 'stop' beendet.\n",
        ssid_text(&m.ap, name), m.ap.primary);
    send_measuring(true);
}

void wlan_measure_stop(void)
{
    if (m.active) {
        out("Messung beendet.\n");
        send_measuring(false);
    }
    m.active = false;
}

bool wlan_measuring(void) { return m.active; }

static float average(void)
{
    const int n = m.samples < AVG_LEN ? m.samples : AVG_LEN;
    float sum = 0;
    for (int i = 0; i < n; i++) sum += m.ring[i];
    return n ? sum / n : 0;
}

void wlan_measure_step(void)
{
    // Gezielter Scan auf einem Kanal: vertraegt sich im Gegensatz zum
    // Sniffer-Modus stabil mit der laufenden Bluetooth-Verbindung.
    const wifi_scan_config_t cfg = {
        .bssid = m.ap.bssid,
        .channel = m.ap.primary,
        .show_hidden = true,
        .scan_time.active = { .min = 100, .max = 150 },
    };
    wifi_ap_record_t rec;
    uint16_t n = 1;
    esp_err_t err = esp_wifi_scan_start(&cfg, true);
    if (err == ESP_OK) err = esp_wifi_scan_get_ap_records(&n, &rec);
    if (err != ESP_OK || n == 0) {
        if (++m.misses % 4 == 0) {
            out("Kein Signal vom Access Point\n");
            json_begin("lost");
            json_end();
        }
    } else {
        m.misses = 0;
        if (!m.samples || rec.rssi < m.min) m.min = rec.rssi;
        if (!m.samples || rec.rssi > m.max) m.max = rec.rssi;
        m.ring[m.samples++ % AVG_LEN] = rec.rssi;
        const float avg = average();
        json_begin("m");
        json_int("rssi", rec.rssi);
        json_dec("avg", avg);
        json_int("min", m.min);
        json_int("max", m.max);
        json_dec("loss", s_tx_dbm - avg);
        if (m.has_ref) json_dec("diff", m.ref - avg);
        json_end();
        if (m.has_ref) {
            out("%d dBm | Ø %.1f | Dämpfung zum Bezugspunkt: %+.1f dB\n", rec.rssi, avg, m.ref - avg);
        } else {
            out("%d dBm | Ø %.1f | min %d max %d | Dämpfung ~%.0f dB | %s\n",
                rec.rssi, avg, m.min, m.max, s_tx_dbm - avg, quality((int)lroundf(avg)));
        }
    }
    vTaskDelay(pdMS_TO_TICKS(350));
}

void wlan_set_reference(void)
{
    if (!m.active || m.samples < 3) {
        out("Erst mit 'mess <Nr>' einige Messwerte sammeln.\n");
        return;
    }
    m.ref = average();
    m.has_ref = true;
    m.samples = 0;
    json_begin("ref");
    json_dec("v", m.ref);
    json_end();
    out("Bezugspunkt: %.1f dBm. Jetzt z. B. hinter die Wand gehen und kurz warten.\n", m.ref);
}

void wlan_set_tx_power(int dbm)
{
    if (dbm < 0 || dbm > 30) {
        out("Bitte 0 bis 30 dBm angeben, z. B. 'sende 20'.\n");
        return;
    }
    s_tx_dbm = dbm;
    out("Sendeleistung des Access Points angenommen: %d dBm\n", dbm);
}
