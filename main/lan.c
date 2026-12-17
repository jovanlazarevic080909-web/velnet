#include "lan.h"
#include "app.h"
#include "json.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_eth.h"
#include "esp_event.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#define MAX_NEIGHBORS 6
#define LLDP_INTERVAL_US (30 * 1000000LL)
#define LLDP_FAST_US     (1 * 1000000LL)
#define LLDP_FAST_COUNT  4

static const char *TAG = "lan";

typedef struct {
    bool used, changed;
    int64_t expires;
    disc_neighbor_t info;
} slot_t;

static esp_eth_handle_t s_eth;
static esp_netif_t *s_netif;
static const char *s_name;
static uint8_t s_mac[6];
static bool s_link;
static int64_t s_next_lldp;
static int s_fast_left;

static SemaphoreHandle_t s_lock;            // schuetzt s_slots
static slot_t s_slots[MAX_NEIGHBORS];
static uint32_t s_tagged[4096 / 32];        // im Verkehr gesehene 802.1Q-VLANs

static void store_neighbor(const disc_neighbor_t *n)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    slot_t *hit = NULL, *spare = NULL;
    for (int i = 0; i < MAX_NEIGHBORS; i++) {
        slot_t *s = &s_slots[i];
        if (!s->used) {
            if (!spare) spare = s;
        } else if (s->info.cdp == n->cdp && !strcmp(s->info.chassis, n->chassis) &&
                   !strcmp(s->info.port_id, n->port_id)) {
            hit = s;
        }
    }
    if (n->ttl == 0) {
        if (hit) hit->used = false;
    } else if (hit || spare) {
        slot_t *s = hit ? hit : spare;
        if (!hit || memcmp(&s->info, n, sizeof *n)) s->changed = true;
        s->used = true;
        s->info = *n;
        s->expires = esp_timer_get_time() + n->ttl * 1000000LL;
    }
    xSemaphoreGive(s_lock);
}

// Laeuft in der Empfangs-Task des Treibers; der Puffer gehoert danach uns.
static esp_err_t on_frame(esp_eth_handle_t eth, uint8_t *buf, uint32_t len, void *priv)
{
    static disc_neighbor_t n;               // zu gross fuer den Stack, nur eine Task

    const uint16_t vlan = disc_frame_vlan(buf, len);
    if (vlan) s_tagged[vlan / 32] |= 1u << (vlan % 32);

    if (disc_parse(buf, len, &n)) store_neighbor(&n);

    // Im Promiscuous-Modus kommt auch fremder Verkehr an: nicht an den IP-Stack geben.
    if (len >= 14 && !vlan && ((buf[0] & 1) || !memcmp(buf, s_mac, 6))) {
        return esp_netif_receive(s_netif, buf, len, NULL);
    }
    free(buf);
    return ESP_OK;
}

static void on_eth_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (id == ETHERNET_EVENT_CONNECTED) app_post(EV_LINK_UP, NULL);
    else if (id == ETHERNET_EVENT_DISCONNECTED) app_post(EV_LINK_DOWN, NULL);
}

static void on_got_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    app_post(EV_GOT_IP, NULL);
}

esp_err_t lan_init(const char *device_name)
{
    s_name = device_name;
    s_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_lock, ESP_ERR_NO_MEM, TAG, "mutex");

    esp_err_t err = gpio_install_isr_service(0);
    if (err != ESP_ERR_INVALID_STATE) ESP_RETURN_ON_ERROR(err, TAG, "isr");

    const spi_bus_config_t bus = {
        .mosi_io_num = CONFIG_VELNET_ETH_MOSI,
        .miso_io_num = CONFIG_VELNET_ETH_MISO,
        .sclk_io_num = CONFIG_VELNET_ETH_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "spi");

    spi_device_interface_config_t dev = {
        .mode = 0,
        .clock_speed_hz = CONFIG_VELNET_ETH_SPI_MHZ * 1000 * 1000,
        .spics_io_num = CONFIG_VELNET_ETH_CS,
        .queue_size = 20,
    };
    eth_w5500_config_t w5500 = ETH_W5500_DEFAULT_CONFIG(SPI2_HOST, &dev);
    w5500.int_gpio_num = CONFIG_VELNET_ETH_INT;
    eth_mac_config_t mac_cfg = ETH_MAC_DEFAULT_CONFIG();
    mac_cfg.rx_task_stack_size = 4096;
    eth_phy_config_t phy_cfg = ETH_PHY_DEFAULT_CONFIG();
    phy_cfg.reset_gpio_num = CONFIG_VELNET_ETH_RST;

    esp_eth_mac_t *mac = esp_eth_mac_new_w5500(&w5500, &mac_cfg);
    esp_eth_phy_t *phy = esp_eth_phy_new_w5500(&phy_cfg);
    ESP_RETURN_ON_FALSE(mac && phy, ESP_FAIL, TAG, "w5500");
    esp_eth_config_t cfg = ETH_DEFAULT_CONFIG(mac, phy);
    ESP_RETURN_ON_ERROR(esp_eth_driver_install(&cfg, &s_eth), TAG, "Treiber (Pins pruefen)");

    // Der W5500 hat keine eigene MAC-Adresse.
    ESP_RETURN_ON_ERROR(esp_read_mac(s_mac, ESP_MAC_ETH), TAG, "mac");
    ESP_RETURN_ON_ERROR(esp_eth_ioctl(s_eth, ETH_CMD_S_MAC_ADDR, s_mac), TAG, "set mac");

    // Ohne diese beiden Schalter verwirft der W5500 die LLDP/CDP-Multicasts.
    bool on = true;
    ESP_RETURN_ON_ERROR(esp_eth_ioctl(s_eth, ETH_CMD_S_ALL_MULTICAST, &on), TAG, "multicast");
    ESP_RETURN_ON_ERROR(esp_eth_ioctl(s_eth, ETH_CMD_S_PROMISCUOUS, &on), TAG, "promiscuous");

    const esp_netif_config_t nif = ESP_NETIF_DEFAULT_ETH();
    s_netif = esp_netif_new(&nif);
    ESP_RETURN_ON_FALSE(s_netif, ESP_ERR_NO_MEM, TAG, "netif");
    ESP_RETURN_ON_ERROR(esp_netif_attach(s_netif, esp_eth_new_netif_glue(s_eth)), TAG, "attach");
    ESP_RETURN_ON_ERROR(esp_netif_set_hostname(s_netif, s_name), TAG, "hostname");
    // attach() traegt den Standard-Empfangsweg ein, deshalb erst danach umbiegen.
    ESP_RETURN_ON_ERROR(esp_eth_update_input_path(s_eth, on_frame, NULL), TAG, "input");

    ESP_RETURN_ON_ERROR(esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, on_eth_event, NULL), TAG, "ev");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_got_ip, NULL), TAG, "ev");
    return esp_eth_start(s_eth);
}

void lan_on_link(bool up)
{
    s_link = up;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!up) memset(s_slots, 0, sizeof s_slots);
    xSemaphoreGive(s_lock);
    if (up) {
        s_fast_left = LLDP_FAST_COUNT;      // Schnellstart: Switch antwortet frueher
        s_next_lldp = 0;
    } else {
        memset(s_tagged, 0, sizeof s_tagged);
    }
}

static void link_params(bool *speed_100, bool *full)
{
    eth_speed_t speed = ETH_SPEED_10M;
    eth_duplex_t duplex = ETH_DUPLEX_HALF;
    esp_eth_ioctl(s_eth, ETH_CMD_G_SPEED, &speed);
    esp_eth_ioctl(s_eth, ETH_CMD_G_DUPLEX_MODE, &duplex);
    *speed_100 = speed == ETH_SPEED_100M;
    *full = duplex == ETH_DUPLEX_FULL;
}

esp_err_t lan_send_lldp(void)
{
    if (!s_link) return ESP_ERR_INVALID_STATE;
    uint8_t frame[256];
    disc_self_t self = { .name = s_name, .description = "Velnet Netzwerktester" };
    memcpy(self.mac, s_mac, 6);
    link_params(&self.speed_100, &self.full_duplex);
    esp_netif_ip_info_t ip;
    if (esp_netif_get_ip_info(s_netif, &ip) == ESP_OK) memcpy(self.ip, &ip.ip.addr, 4);
    const size_t len = disc_build_lldp(&self, frame, sizeof frame);
    return len ? esp_eth_transmit(s_eth, frame, len) : ESP_ERR_INVALID_SIZE;
}

static void print_neighbor(const disc_neighbor_t *n)
{
    out("== %s per %s ==\n", neighbor_kind(n->caps), n->cdp ? "CDP" : "LLDP");
    out("Name:  %s\n", n->sys_name[0] ? n->sys_name : "(nicht gemeldet)");
    out("Port:  %s\n", n->port_id);
    if (n->port_desc[0] && strcmp(n->port_desc, n->port_id)) out("Portbeschreibung: %s\n", n->port_desc);
    if (n->pvid) out("VLAN untagged: %u\n", n->pvid);
    else out("VLAN untagged: nicht gemeldet\n");
    if (n->voice_vlan) out("VLAN Telefonie: %u\n", n->voice_vlan);
    if (n->mgmt_vlan) out("VLAN Management: %u\n", n->mgmt_vlan);
    if (n->vlan_count) {
        out("VLANs am Port:\n");
        for (int i = 0; i < n->vlan_count; i++) out("  %4u  %s\n", n->vlans[i].id, n->vlans[i].name);
        if (n->vlans_truncated) out("  ... weitere VLANs\n");
    }
    if (n->mgmt_ip[0]) out("Switch-IP: %s\n", n->mgmt_ip);
    if (strcmp(n->chassis, n->sys_name)) out("Chassis: %s\n", n->chassis);
    if (n->sys_desc[0]) out("Typ:   %s\n", n->sys_desc);
    json_neighbor(n);
}

// Kopie unter Lock ziehen, damit die (langsame) BLE-Ausgabe den Empfang nicht bremst.
static int print_slots(bool only_changed)
{
    static disc_neighbor_t copy;
    int count = 0;
    for (int i = 0; i < MAX_NEIGHBORS; i++) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        slot_t *s = &s_slots[i];
        if (s->used && esp_timer_get_time() > s->expires) s->used = false;
        const bool show = s->used && (s->changed || !only_changed);
        if (show) {
            copy = s->info;
            s->changed = false;
        }
        xSemaphoreGive(s_lock);
        if (show) {
            print_neighbor(&copy);
            count++;
        }
    }
    return count;
}

static void send_status(bool reset)
{
    bool fast = false, full = false;
    esp_netif_ip_info_t ip = { 0 };
    char text[16];
    json_begin("lan");
    json_int("reset", reset);               // App soll ihre Nachbarliste leeren
    json_int("link", s_link);
    if (s_link) {
        link_params(&fast, &full);
        json_int("speed", fast ? 100 : 10);
        json_int("full", full);
        if (esp_netif_get_ip_info(s_netif, &ip) == ESP_OK && ip.ip.addr) {
            json_str("ip", esp_ip4addr_ntoa(&ip.ip, text, sizeof text));
            json_str("mask", esp_ip4addr_ntoa(&ip.netmask, text, sizeof text));
            json_str("gw", esp_ip4addr_ntoa(&ip.gw, text, sizeof text));
        }
        json_array("tagged");
        for (int id = 1; id < 4095; id++) {
            if (s_tagged[id / 32] & (1u << (id % 32))) json_array_int(id);
        }
        json_array_end();
    }
    json_end();
}

void lan_send_status(void) { send_status(false); }

void lan_tick(void)
{
    if (!s_link) return;
    static uint32_t reported[4096 / 32];
    if (memcmp(reported, s_tagged, sizeof reported)) {
        memcpy(reported, s_tagged, sizeof reported);
        lan_send_status();
    }
    const int64_t now = esp_timer_get_time();
    if (now >= s_next_lldp) {
        esp_err_t err = lan_send_lldp();
        if (err != ESP_OK) out("LLDP senden fehlgeschlagen: %s\n", esp_err_to_name(err));
        if (s_fast_left > 0) s_fast_left--;
        s_next_lldp = now + (s_fast_left ? LLDP_FAST_US : LLDP_INTERVAL_US);
    }
    print_slots(true);
}

void lan_print(void)
{
    send_status(true);
    if (!s_link) {
        out("LAN: kein Link (Kabel oder Port prüfen)\n");
        return;
    }
    bool fast, full;
    link_params(&fast, &full);
    out("LAN: Link %d Mbit/s %s\n", fast ? 100 : 10, full ? "Vollduplex" : "Halbduplex");

    esp_netif_ip_info_t ip;
    if (esp_netif_get_ip_info(s_netif, &ip) == ESP_OK && ip.ip.addr) {
        out("IP: " IPSTR "  Maske: " IPSTR "\nGateway: " IPSTR "\n",
            IP2STR(&ip.ip), IP2STR(&ip.netmask), IP2STR(&ip.gw));
    } else {
        out("IP: noch keine (DHCP)\n");
    }

    if (!print_slots(false)) {
        out("Noch kein LLDP/CDP vom Switch. Switches senden meist alle 30-60 s; "
            "unmanaged Switches senden gar nichts.\n");
    }
    bool any = false;
    for (int id = 1; id < 4095; id++) {
        if (s_tagged[id / 32] & (1u << (id % 32))) {
            if (!any) out("Getaggte VLANs im Verkehr gesehen:");
            any = true;
            out(" %d", id);
        }
    }
    if (any) out("\n");
}
