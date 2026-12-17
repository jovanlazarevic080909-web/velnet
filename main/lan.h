#pragma once
#include "esp_err.h"
#include <stdbool.h>

esp_err_t lan_init(const char *device_name);
void lan_on_link(bool up);          // aus der Haupt-Task bei EV_LINK_*
void lan_tick(void);                // zyklisch: LLDP senden, neue Nachbarn melden
esp_err_t lan_send_lldp(void);
void lan_print(void);               // alles ausgeben
void lan_send_status(void);         // nur App: Link/IP/VLANs
