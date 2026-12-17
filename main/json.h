// Kleiner JSON-Schreiber fuer die App: eine Nachricht pro Zeile. Reines C (siehe test/).
#pragma once
#include "discovery.h"

typedef void (*json_sink_t)(const char *data, size_t len);

void json_init(json_sink_t sink);
void json_begin(const char *type);                   // {"t":"<type>"
void json_int(const char *key, int value);
void json_dec(const char *key, float value);         // eine Nachkommastelle
void json_str(const char *key, const char *value);
void json_array(const char *key);
void json_array_int(int value);
void json_array_end(void);
void json_end(void);                                 // }\n

const char *neighbor_kind(uint16_t caps);
void json_neighbor(const disc_neighbor_t *n);
