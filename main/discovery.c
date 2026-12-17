#include "discovery.h"
#include <stdio.h>
#include <string.h>

static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }

// Fremde Daten: Steuerzeichen ersetzen, immer terminieren.
static void copy_text(char *dst, size_t size, const uint8_t *src, size_t len)
{
    size_t n = 0;
    for (; n < len && n + 1 < size && src[n]; n++) {
        dst[n] = (src[n] < 0x20 || src[n] == 0x7f) ? ' ' : (char)src[n];
    }
    while (n && dst[n - 1] == ' ') n--;
    dst[n] = 0;
}

static void copy_mac(char *dst, size_t size, const uint8_t *m)
{
    snprintf(dst, size, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

static void copy_ip(char *dst, size_t size, const uint8_t *a)
{
    snprintf(dst, size, "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
}

// Chassis-ID und Port-ID: erstes Byte ist der Subtyp.
static void copy_id(char *dst, size_t size, const uint8_t *v, size_t len, uint8_t mac_subtype)
{
    if (v[0] == mac_subtype && len == 7) {
        copy_mac(dst, size, v + 1);
    } else if (v[0] == mac_subtype + 1 && len == 6 && v[1] == 1) {
        copy_ip(dst, size, v + 2);   // Netzwerkadresse, IPv4
    } else {
        copy_text(dst, size, v + 1, len - 1);
    }
}

static void add_vlan(disc_neighbor_t *n, uint16_t id, const uint8_t *name, size_t name_len)
{
    if (id == 0 || id > 4094) return;
    for (int i = 0; i < n->vlan_count; i++) {
        if (n->vlans[i].id == id) {
            if (name_len) copy_text(n->vlans[i].name, sizeof n->vlans[i].name, name, name_len);
            return;
        }
    }
    if (n->vlan_count == DISC_MAX_VLANS) {
        n->vlans_truncated = true;
        return;
    }
    disc_vlan_t *v = &n->vlans[n->vlan_count++];
    v->id = id;
    copy_text(v->name, sizeof v->name, name, name_len);
}

static void parse_org_tlv(disc_neighbor_t *n, const uint8_t *v, size_t len)
{
    if (len < 4) return;
    const uint8_t sub = v[3], *d = v + 4;
    const size_t dl = len - 4;

    if (!memcmp(v, "\x00\x80\xc2", 3)) {              // IEEE 802.1
        if (sub == 1 && dl >= 2) {
            n->pvid = be16(d) & 0x0fff;
        } else if (sub == 2 && dl >= 3) {             // Port and Protocol VLAN
            add_vlan(n, be16(d + 1), d, 0);
        } else if (sub == 3 && dl >= 3) {             // VLAN Name
            size_t name_len = d[2];
            if (name_len > dl - 3) name_len = dl - 3;
            add_vlan(n, be16(d), d + 3, name_len);
        } else if (sub == 7 && dl >= 2) {
            n->mgmt_vlan = be16(d) & 0x0fff;
        }
    } else if (!memcmp(v, "\x00\x12\xbb", 3)) {       // LLDP-MED
        if (sub == 2 && dl >= 4 && d[0] == 1 && !(d[1] & 0x80)) {   // Policy "Voice"
            n->voice_vlan = (uint16_t)((d[1] & 0x1f) << 7 | d[2] >> 1);
        }
    }
}

static bool parse_lldp(const uint8_t *p, size_t len, disc_neighbor_t *n)
{
    bool chassis = false, port = false, ttl = false;
    while (len >= 2) {
        const uint16_t head = be16(p);
        const uint8_t type = head >> 9;
        const size_t tl = head & 0x1ff;
        const uint8_t *v = p + 2;
        if (type == 0) break;
        if (tl > len - 2) return false;

        switch (type) {
        case 1: if (tl >= 2) { copy_id(n->chassis, sizeof n->chassis, v, tl, 4); chassis = true; } break;
        case 2: if (tl >= 2) { copy_id(n->port_id, sizeof n->port_id, v, tl, 3); port = true; } break;
        case 3: if (tl >= 2) { n->ttl = be16(v); ttl = true; } break;
        case 4: copy_text(n->port_desc, sizeof n->port_desc, v, tl); break;
        case 5: copy_text(n->sys_name, sizeof n->sys_name, v, tl); break;
        case 6: copy_text(n->sys_desc, sizeof n->sys_desc, v, tl); break;
        case 7: if (tl >= 4) n->caps = be16(v + 2); break;
        case 8:
            if (tl >= 6 && v[0] == 5 && v[1] == 1 && !n->mgmt_ip[0]) {
                copy_ip(n->mgmt_ip, sizeof n->mgmt_ip, v + 2);
            }
            break;
        case 127: parse_org_tlv(n, v, tl); break;
        default: break;
        }
        p += 2 + tl;
        len -= 2 + tl;
    }
    return chassis && port && ttl;
}

static void parse_cdp_addresses(const uint8_t *v, size_t len, disc_neighbor_t *n)
{
    if (len < 4) return;
    v += 4; len -= 4;                                  // Anzahl, Laenge begrenzt ohnehin
    while (len >= 2) {
        const size_t proto_len = v[1];
        if (len < 2 + proto_len + 2) return;
        const uint8_t *a = v + 2 + proto_len;
        const size_t addr_len = be16(a);
        if (len < 4 + proto_len + addr_len) return;
        if (proto_len == 1 && v[2] == 0xcc && addr_len == 4) {
            copy_ip(n->mgmt_ip, sizeof n->mgmt_ip, a + 2);
            return;
        }
        v += 4 + proto_len + addr_len;
        len -= 4 + proto_len + addr_len;
    }
}

static bool parse_cdp(const uint8_t *p, size_t len, disc_neighbor_t *n)
{
    if (len < 4) return false;
    n->cdp = true;
    n->ttl = p[1];
    p += 4; len -= 4;
    while (len >= 4) {
        const uint16_t type = be16(p);
        size_t tl = be16(p + 2);
        if (tl < 4 || tl > len) break;
        const uint8_t *v = p + 4;
        const size_t vl = tl - 4;
        switch (type) {
        case 0x01:
            copy_text(n->chassis, sizeof n->chassis, v, vl);
            copy_text(n->sys_name, sizeof n->sys_name, v, vl);
            break;
        case 0x03: copy_text(n->port_id, sizeof n->port_id, v, vl); break;
        case 0x04:                                     // Capabilities -> LLDP-Bits
            if (vl >= 4) {
                if (v[3] & 0x01) n->caps |= 0x10;      // Router
                if (v[3] & 0x0a) n->caps |= 0x04;      // Bridge/Switch
                if (v[3] & 0x80) n->caps |= 0x20;      // Telefon
            }
            break;
        case 0x06: copy_text(n->sys_desc, sizeof n->sys_desc, v, vl); break;
        case 0x0a: if (vl >= 2) n->pvid = be16(v) & 0x0fff; break;
        case 0x0e: if (vl >= 3) n->voice_vlan = be16(v + 1) & 0x0fff; break;
        case 0x16: parse_cdp_addresses(v, vl, n); break;   // Management-Adresse hat Vorrang
        case 0x02: if (!n->mgmt_ip[0]) parse_cdp_addresses(v, vl, n); break;
        default: break;
        }
        p += tl;
        len -= tl;
    }
    return n->chassis[0] && n->port_id[0];
}

uint16_t disc_frame_vlan(const uint8_t *f, size_t len)
{
    if (len < 18 || be16(f + 12) != 0x8100) return 0;
    const uint16_t id = be16(f + 14) & 0x0fff;
    return id == 0x0fff ? 0 : id;
}

bool disc_parse(const uint8_t *f, size_t len, disc_neighbor_t *out)
{
    size_t off = 12;
    if (len >= 18 && be16(f + 12) == 0x8100) off = 16;
    if (len < off + 2) return false;

    const uint16_t type = be16(f + off);
    const uint8_t *p = f + off + 2;
    size_t left = len - off - 2;

    if (type == 0x88cc) {
        memset(out, 0, sizeof *out);
        return parse_lldp(p, left, out);
    }
    if (type <= 1500 && !memcmp(f, "\x01\x00\x0c\xcc\xcc\xcc", 6)) {
        if (left > type) left = type;                  // Padding abschneiden
        if (left < 8 || memcmp(p, "\xaa\xaa\x03\x00\x00\x0c\x20\x00", 8)) return false;
        memset(out, 0, sizeof *out);
        return parse_cdp(p + 8, left - 8, out);
    }
    return false;
}

typedef struct { uint8_t *buf; size_t size, len; bool overflow; } writer_t;

static void put(writer_t *w, const void *d, size_t n)
{
    if (w->overflow || n > w->size - w->len) { w->overflow = true; return; }
    memcpy(w->buf + w->len, d, n);
    w->len += n;
}

static void put_tlv(writer_t *w, uint8_t type, const void *prefix, size_t pl, const void *d, size_t dl)
{
    const uint16_t head = (uint16_t)(type << 9 | (pl + dl));
    const uint8_t h[2] = { head >> 8, head & 0xff };
    put(w, h, 2);
    put(w, prefix, pl);
    put(w, d, dl);
}

size_t disc_build_lldp(const disc_self_t *s, uint8_t *buf, size_t size)
{
    writer_t w = { buf, size, 0, false };
    put(&w, "\x01\x80\xc2\x00\x00\x0e", 6);
    put(&w, s->mac, 6);
    put(&w, "\x88\xcc", 2);

    put_tlv(&w, 1, "\x04", 1, s->mac, 6);              // Chassis-ID: MAC
    put_tlv(&w, 2, "\x03", 1, s->mac, 6);              // Port-ID: MAC
    put_tlv(&w, 3, "\x00\x78", 2, "", 0);              // TTL 120 s
    put_tlv(&w, 4, "LAN", 3, "", 0);
    put_tlv(&w, 5, s->name, strlen(s->name), "", 0);
    put_tlv(&w, 6, s->description, strlen(s->description), "", 0);
    put_tlv(&w, 7, "\x00\x80\x00\x80", 4, "", 0);      // Station only
    if (s->ip[0]) {
        uint8_t m[12] = { 5, 1, s->ip[0], s->ip[1], s->ip[2], s->ip[3], 2, 0, 0, 0, 1, 0 };
        put_tlv(&w, 8, m, sizeof m, "", 0);
    }
    // 802.3 MAC/PHY: Autoneg an, 10/100 HD/FD, aktueller MAU-Typ (RFC 4836)
    const uint8_t mau = s->speed_100 ? (s->full_duplex ? 16 : 15) : (s->full_duplex ? 11 : 10);
    const uint8_t phy[9] = { 0x00, 0x12, 0x0f, 0x01, 0x03, 0x6c, 0x00, 0x00, mau };
    put_tlv(&w, 127, phy, sizeof phy, "", 0);
    // LLDP-MED Capabilities, Endpoint Klasse I: viele Switches senden ihre
    // MED-Daten (Voice-VLAN) erst, wenn sie ein MED-Geraet sehen.
    put_tlv(&w, 127, "\x00\x12\xbb\x01\x00\x03\x01", 7, "", 0);
    put_tlv(&w, 0, "", 0, "", 0);

    if (w.overflow) return 0;
    while (w.len < 60 && w.len < size) buf[w.len++] = 0;
    return w.len;
}
