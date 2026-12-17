// LLDP/CDP: Frames bauen und auswerten. Reines C ohne ESP-Abhaengigkeit (siehe test/).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DISC_MAX_VLANS 48

typedef struct {
    uint16_t id;
    char name[33];
} disc_vlan_t;

typedef struct {
    bool cdp;                 // false = LLDP
    uint16_t ttl;             // Sekunden, 0 = Nachbar meldet sich ab
    char chassis[64];
    char port_id[64];
    char port_desc[64];
    char sys_name[64];
    char sys_desc[128];       // bei CDP: Plattform
    char mgmt_ip[16];
    uint16_t caps;            // LLDP-Capabilities (aktivierte)
    uint16_t pvid;            // untagged/native VLAN, 0 = nicht gemeldet
    uint16_t voice_vlan;      // 0 = nicht gemeldet
    uint16_t mgmt_vlan;       // 0 = nicht gemeldet
    uint8_t vlan_count;
    bool vlans_truncated;
    disc_vlan_t vlans[DISC_MAX_VLANS];
} disc_neighbor_t;

// true, wenn der Frame eine gueltige LLDP- oder CDP-Nachricht ist.
bool disc_parse(const uint8_t *frame, size_t len, disc_neighbor_t *out);

// VLAN-ID eines 802.1Q-getaggten Frames, sonst 0.
uint16_t disc_frame_vlan(const uint8_t *frame, size_t len);

typedef struct {
    uint8_t mac[6];
    const char *name;
    const char *description;
    uint8_t ip[4];            // 0.0.0.0 = keine Management-Adresse senden
    bool speed_100;
    bool full_duplex;
} disc_self_t;

// Baut einen LLDP-Frame (ohne FCS). Rueckgabe: Laenge, 0 bei zu kleinem Puffer.
size_t disc_build_lldp(const disc_self_t *self, uint8_t *buf, size_t size);
