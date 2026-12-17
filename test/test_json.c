// Gibt JSON-Zeilen aus: gcc -I../main test_json.c ../main/json.c ../main/discovery.c -o j && ./j | python3 -c "import sys,json;[json.loads(l) for l in sys.stdin]"
#include "json.h"
#include <stdio.h>
#include <string.h>
static void sink(const char *d, size_t n) { fwrite(d, 1, n, stdout); }
int main(void)
{
    json_init(sink);
    disc_neighbor_t n = { .caps = 4, .pvid = 10, .voice_vlan = 20, .sys_name = "sw \"A\" \\ b", .port_id = "Gi1/0/7",
                          .chassis = "00:11", .vlan_count = DISC_MAX_VLANS };
    memset(n.sys_desc, '"', sizeof n.sys_desc - 1);
    for (int i = 0; i < DISC_MAX_VLANS; i++) { n.vlans[i].id = 4000 + i; memset(n.vlans[i].name, '\\', 32); }
    json_neighbor(&n);
    json_begin("m"); json_int("rssi", -52); json_dec("avg", -52.25f);
    json_array("a"); json_array_int(1); json_array_int(2); json_array_end(); json_array("b"); json_array_end();
    json_str("s", "x\ny"); json_end();
}
