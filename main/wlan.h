#pragma once
#include "esp_err.h"
#include <stdbool.h>

esp_err_t wlan_init(void);
void wlan_scan(void);
void wlan_measure_start(int number);    // Nummer aus der letzten Liste
void wlan_measure_stop(void);
bool wlan_measuring(void);
void wlan_measure_step(void);           // ein Messdurchlauf, ca. 0,5 s
void wlan_set_reference(void);
void wlan_set_tx_power(int dbm);
