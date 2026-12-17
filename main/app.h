#pragma once
#include <stdbool.h>
#include <stdint.h>

// Alle Ereignisse laufen in eine Queue; nur die Haupt-Task gibt Text aus.
typedef enum { EV_BLE_READY, EV_BLE_GONE, EV_LINK_UP, EV_LINK_DOWN, EV_GOT_IP, EV_COMMAND } event_type_t;

typedef struct {
    event_type_t type;
    char text[64];
} app_event_t;

void app_post(event_type_t type, const char *text);

// Text an USB-Konsole und, ausser im App-Modus, ans Handy.
void out(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
