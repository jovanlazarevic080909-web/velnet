// Bluetooth LE mit Nordic UART Service: funktioniert mit jeder BLE-Terminal-App.
#pragma once
#include "esp_err.h"
#include <stddef.h>

esp_err_t ble_init(const char *device_name);
void ble_send(const char *text, size_t len);    // nur aus der Haupt-Task
