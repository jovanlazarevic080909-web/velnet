// Host-Test:  gcc -g -fsanitize=address,undefined -I../main test_discovery.c ../main/discovery.c -o t && ./t
#undef NDEBUG
#include "discovery.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t SWITCH_LLDP[] =
    "\x01\x80\xc2\x00\x00\x0e\x00\x11\x22\x33\x44\x55\x88\xcc"
    "\x02\x07\x04\x00\x11\x22\x33\x44\x50"
    "\x04\x08\x05" "Gi1/0/7"
    "\x06\x02\x00\x78"
    "\x08\x08" "Buero\x1b" "12"
    "\x0a\x09" "sw-core-1"
    "\x0e\x04\x00\x14\x00\x04"
    "\x10\x0c\x05\x01\xc0\xa8\x0a\x02\x02\x00\x00\x00\x01\x00"
    "\xfe\x06\x00\x80\xc2\x01\x00\x0a"
    "\xfe\x0d\x00\x80\xc2\x03\x00\x0a\x06" "Office"
    "\xfe\x0b\x00\x80\xc2\x03\x00\x14\x04" "VoIP"
    "\xfe\x08\x00\x12\xbb\x02\x01\x40\x28\x2e"
    "\x00\x00";
static const uint8_t CDP[] =
    "\x01\x00\x0c\xcc\xcc\xcc\x00\x11\x22\x33\x44\x55\x00\x45"
    "\xaa\xaa\x03\x00\x00\x0c\x20\x00" "\x02\xb4\x00\x00"
    "\x00\x01\x00\x0a" "cisco1"
    "\x00\x03\x00\x09" "Fa0/3"
    "\x00\x04\x00\x08\x00\x00\x00\x08"
    "\x00\x0a\x00\x06\x00\x1e"
    "\x00\x0e\x00\x07\x01\x00\x28"
    "\x00\x02\x00\x11\x00\x00\x00\x01\x01\x01\xcc\x00\x04\x0a\x00\x00\x01"
    "PAD";

static void fuzz(const uint8_t *seed, size_t len)
{
    for (int i = 0; i < 400000; i++) {
        size_t n = rand() % (len + 1);
        uint8_t *b = malloc(n ? n : 1);                // exakte Groesse, damit ASan greift
        memcpy(b, seed, n);
        for (int k = rand() % 6; k && n; k--) b[rand() % n] = rand();
        disc_neighbor_t o;
        if (disc_parse(b, n, &o)) assert(o.vlan_count <= DISC_MAX_VLANS && strlen(o.sys_name) < 64);
        disc_frame_vlan(b, n);
        free(b);
    }
}

int main(void)
{
    disc_neighbor_t n;
    assert(disc_parse(SWITCH_LLDP, sizeof SWITCH_LLDP - 1, &n));
    assert(!n.cdp && n.ttl == 120 && n.caps == 4);
    assert(!strcmp(n.chassis, "00:11:22:33:44:50") && !strcmp(n.port_id, "Gi1/0/7"));
    assert(!strcmp(n.sys_name, "sw-core-1") && !strcmp(n.port_desc, "Buero 12"));
    assert(!strcmp(n.mgmt_ip, "192.168.10.2") && n.pvid == 10 && n.voice_vlan == 20);
    assert(n.vlan_count == 2 && n.vlans[1].id == 20 && !strcmp(n.vlans[1].name, "VoIP"));

    assert(disc_parse(CDP, sizeof CDP - 1, &n));
    assert(n.cdp && n.ttl == 180 && n.pvid == 30 && n.voice_vlan == 40 && n.caps == 4);
    assert(!strcmp(n.sys_name, "cisco1") && !strcmp(n.port_id, "Fa0/3") && !strcmp(n.mgmt_ip, "10.0.0.1"));

    uint8_t buf[300];
    disc_self_t s = { { 2, 0, 0, 1, 2, 3 }, "Velnet-0203", "Velnet", { 10, 0, 0, 9 }, true, true };
    size_t len = disc_build_lldp(&s, buf, sizeof buf);
    assert(len >= 60 && disc_parse(buf, len, &n));
    assert(!strcmp(n.sys_name, "Velnet-0203") && !strcmp(n.mgmt_ip, "10.0.0.9") && n.caps == 0x80);
    assert(disc_build_lldp(&s, buf, 50) == 0);

    uint8_t tag[60] = { [12] = 0x81, 0x00, 0x60, 0x64 };
    assert(disc_frame_vlan(tag, 60) == 100 && disc_frame_vlan(tag, 10) == 0);

    fuzz(SWITCH_LLDP, sizeof SWITCH_LLDP - 1);
    fuzz(CDP, sizeof CDP - 1);
    puts("alle Tests ok");
}
