#include "ble.h"
#include "app.h"
#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

static const char *TAG = "ble";

// 6E40000x-B5A3-F393-E0A9-E50E24DCCA9E (Byte-Reihenfolge: little endian)
#define NUS_UUID(x) BLE_UUID128_INIT(0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, \
                                     0x93, 0xf3, 0xa3, 0xb5, (x), 0x00, 0x40, 0x6e)
static const ble_uuid128_t UUID_SVC = NUS_UUID(0x01);
static const ble_uuid128_t UUID_RX = NUS_UUID(0x02);
static const ble_uuid128_t UUID_TX = NUS_UUID(0x03);

static uint16_t s_tx_handle;
static volatile uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static volatile bool s_subscribed;
static uint8_t s_addr_type;

static void advertise(void);

static int on_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
    char cmd[64];
    uint16_t len = 0;
    if (ble_hs_mbuf_to_flat(ctxt->om, cmd, sizeof cmd - 1, &len) != 0) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }
    cmd[len] = 0;
    app_post(EV_COMMAND, cmd);
    return 0;
}

static const struct ble_gatt_svc_def SERVICES[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &UUID_SVC.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            { .uuid = &UUID_RX.u, .access_cb = on_access,
              .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP },
            { .uuid = &UUID_TX.u, .access_cb = on_access, .val_handle = &s_tx_handle,
              .flags = BLE_GATT_CHR_F_NOTIFY },
            { 0 },
        },
    },
    { 0 },
};

static int on_gap(struct ble_gap_event *ev, void *arg)
{
    switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (ev->connect.status == 0) s_conn = ev->connect.conn_handle;
        else advertise();
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        s_subscribed = false;
        app_post(EV_BLE_GONE, NULL);
        advertise();
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (ev->subscribe.attr_handle == s_tx_handle) {
            const bool was = s_subscribed;
            s_subscribed = ev->subscribe.cur_notify;
            if (s_subscribed && !was) app_post(EV_BLE_READY, NULL);
        }
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        break;
    default:
        break;
    }
    return 0;
}

static void advertise(void)
{
    const char *name = ble_svc_gap_device_name();
    struct ble_hs_adv_fields adv = {
        .flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
        .name = (const uint8_t *)name,
        .name_len = strlen(name),
        .name_is_complete = 1,
    };
    struct ble_hs_adv_fields rsp = { .uuids128 = &UUID_SVC, .num_uuids128 = 1, .uuids128_is_complete = 1 };
    const struct ble_gap_adv_params params = { .conn_mode = BLE_GAP_CONN_MODE_UND, .disc_mode = BLE_GAP_DISC_MODE_GEN };

    int rc = ble_gap_adv_set_fields(&adv);
    if (rc == 0) rc = ble_gap_adv_rsp_set_fields(&rsp);
    if (rc == 0) rc = ble_gap_adv_start(s_addr_type, NULL, BLE_HS_FOREVER, &params, on_gap, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) ESP_LOGE(TAG, "Advertising fehlgeschlagen: %d", rc);
}

static void on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    if (ble_hs_id_infer_auto(0, &s_addr_type) == 0) advertise();
}

static void host_task(void *arg)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

esp_err_t ble_init(const char *device_name)
{
    ESP_RETURN_ON_ERROR(nimble_port_init(), TAG, "nimble");
    ble_hs_cfg.sync_cb = on_sync;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ESP_RETURN_ON_FALSE(ble_gatts_count_cfg(SERVICES) == 0, ESP_FAIL, TAG, "gatt count");
    ESP_RETURN_ON_FALSE(ble_gatts_add_svcs(SERVICES) == 0, ESP_FAIL, TAG, "gatt add");
    ESP_RETURN_ON_FALSE(ble_svc_gap_device_name_set(device_name) == 0, ESP_FAIL, TAG, "name");
    nimble_port_freertos_init(host_task);
    return ESP_OK;
}

void ble_send(const char *text, size_t len)
{
    while (len) {
        const uint16_t conn = s_conn;
        if (conn == BLE_HS_CONN_HANDLE_NONE || !s_subscribed) return;

        const uint16_t mtu = ble_att_mtu(conn);
        size_t chunk = (mtu > 23 ? mtu : 23) - 3;
        if (chunk >= len) {
            chunk = len;
        } else {
            while (chunk > 1 && ((uint8_t)text[chunk] & 0xc0) == 0x80) chunk--;   // Umlaute nicht zerteilen
        }

        // Sendepuffer voll: kurz warten statt Daten zu verlieren.
        int rc = BLE_HS_ENOMEM;
        for (int attempt = 0; attempt < 100 && rc == BLE_HS_ENOMEM; attempt++) {
            struct os_mbuf *om = ble_hs_mbuf_from_flat(text, chunk);
            if (om) rc = ble_gatts_notify_custom(conn, s_tx_handle, om);   // gibt om immer frei
            if (rc == BLE_HS_ENOMEM) vTaskDelay(pdMS_TO_TICKS(20));
        }
        if (rc != 0) return;
        text += chunk;
        len -= chunk;
    }
}
