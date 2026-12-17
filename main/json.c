#include "json.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static json_sink_t s_sink;
static char s_buf[480];
static size_t s_len;
static bool s_first;        // erstes Element eines Arrays

void json_init(json_sink_t sink) { s_sink = sink; }

static void flush(void)
{
    if (s_len && s_sink) s_sink(s_buf, s_len);
    s_len = 0;
}

static void raw(const char *d, size_t n)
{
    if (n > sizeof s_buf - s_len) flush();
    memcpy(s_buf + s_len, d, n);            // alle Stuecke sind deutlich kleiner als s_buf
    s_len += n;
}

static void rawf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void rawf(const char *fmt, ...)
{
    char t[64];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    if (n > 0) raw(t, (size_t)n < sizeof t ? (size_t)n : sizeof t - 1);
}

static void quoted(const char *s)
{
    raw("\"", 1);
    for (; *s; s++) {
        const unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            const char e[2] = { '\\', (char)c };
            raw(e, 2);
        } else if (c < 0x20) {
            rawf("\\u%04x", c);
        } else {
            raw(s, 1);
        }
    }
    raw("\"", 1);
}

void json_begin(const char *type) { s_len = 0; rawf("{\"t\":\"%s\"", type); }
void json_int(const char *key, int v) { rawf(",\"%s\":%d", key, v); }
void json_dec(const char *key, float v) { rawf(",\"%s\":%.1f", key, (double)v); }
void json_str(const char *key, const char *v) { rawf(",\"%s\":", key); quoted(v); }
void json_array(const char *key) { rawf(",\"%s\":[", key); s_first = true; }
void json_array_int(int v) { rawf(s_first ? "%d" : ",%d", v); s_first = false; }
void json_array_end(void) { raw("]", 1); }
void json_end(void) { raw("}\n", 2); flush(); }

const char *neighbor_kind(uint16_t caps)
{
    if (caps & 0x20) return "Telefon";
    if (caps & 0x04) return (caps & 0x10) ? "Switch (L3)" : "Switch";
    if (caps & 0x08) return "Access Point";
    if (caps & 0x10) return "Router";
    return "Gerät";
}

void json_neighbor(const disc_neighbor_t *n)
{
    json_begin("nbr");
    json_str("proto", n->cdp ? "CDP" : "LLDP");
    json_str("kind", neighbor_kind(n->caps));
    json_str("name", n->sys_name);
    json_str("port", n->port_id);
    json_str("desc", n->port_desc);
    json_str("chassis", n->chassis);
    json_str("ip", n->mgmt_ip);
    json_str("sys", n->sys_desc);
    json_int("pvid", n->pvid);
    json_int("voice", n->voice_vlan);
    json_int("mgmt", n->mgmt_vlan);
    json_int("more", n->vlans_truncated);
    json_array("vlans");
    for (int i = 0; i < n->vlan_count; i++) {
        rawf("%s[%d,", i ? "," : "", n->vlans[i].id);
        quoted(n->vlans[i].name);
        raw("]", 1);
    }
    json_array_end();
    json_end();
}
