# Velnet: Netzwerktester für ESP32-S3-ETH

Firmware für das Waveshare **ESP32-S3-ETH** / **ESP32-S3-POE-ETH** (W5500-LAN). Bedienung per Bluetooth vom Handy.

## Flashen

`velnet-esp32s3-eth.bin` ist komplett (Bootloader, Partitionen, App) und gehört an Adresse `0x0`:

    pip install esptool
    esptool --chip esp32s3 write-flash 0x0 velnet-esp32s3-eth.bin

Wird das Board nicht gefunden: BOOT gedrückt halten, RESET kurz drücken, BOOT loslassen.

## iPhone-App

`docs/index.html` ist die App: eine einzige Datei, veröffentlicht über GitHub Pages.

1. Einmalig: Settings → Pages → Branch `main`, Ordner `/docs` → Save.
2. Nach etwa einer Minute läuft die App unter https://jovanlazarevic080909-web.github.io/velnet/
3. Auf dem iPhone die kostenlose App **Bluefy** installieren und darin die Adresse öffnen.

Auf Android läuft dieselbe Adresse in Chrome. Im Serverraum ohne Empfang: Seite vorher öffnen und offen lassen.

Nach dem Verbinden sendet die App den Befehl `app`. Ab dann schickt die Firmware JSON-Zeilen statt Text (`main/json.c`).

## Handy ohne App verbinden (Terminal)

1. BLE-Terminal-App öffnen, die den "Nordic UART Service" unterstützt
   (Android: Serial Bluetooth Terminal, iPhone: Bluefruit Connect).
2. Nach **Velnet-XXXX** suchen (in der App, nicht in den Bluetooth-Einstellungen) und verbinden.
3. Die Befehlsliste und der LAN-Status kommen von selbst.

| Befehl | Wirkung |
|---|---|
| `lan` | Link, IP, Switch-Name, Port, VLANs |
| `lldp` | LLDP-Paket sofort senden (sonst automatisch alle 30 s) |
| `wlan` | WLANs suchen: Pegel, Kanal, Verschlüsselung, Kanalempfehlung |
| `mess 3` | WLAN Nr. 3 aus der Liste live messen |
| `ref` | aktuellen Pegel als Bezugspunkt setzen |
| `sende 20` | Sendeleistung des Access Points in dBm für die Schätzung |
| `stop` | Messung beenden |

Switch-Daten erscheinen von selbst, sobald der Switch sie sendet.

## Wanddämpfung messen

`wlan`, dann `mess <Nr>`. Vor der Wand etwa 5 s warten, `ref`, hinter die Wand gehen, wieder etwa 5 s warten.
Angezeigt wird der Unterschied in dB. Ohne `ref` ist der Wert nur eine Schätzung
(angenommene Sendeleistung minus Pegel).

## Grenzen

- **Switch-Daten** gibt es nur, wenn der Switch LLDP oder CDP sendet. Unmanaged Switches tun das nicht.
- **VLANs**: Das untagged VLAN melden viele Switches, die ganze Liste nur, wenn der VLAN-Name-TLV aktiv ist.
  Zusätzlich zeigt `lan` getaggte VLANs, die im Verkehr auftauchen.
- **LAN-Kabeldämpfung** kann der W5500 nicht messen. Link maximal 100 Mbit/s.
- **WLAN nur 2,4 GHz**, der ESP32-S3 hat kein 5-GHz-Funkteil.
- **Bluetooth ohne PIN**: Wer in Reichweite ist, kann sich verbinden und die Daten lesen.

## Selbst bauen

Mit ESP-IDF 5.5: `idf.py set-target esp32s3 && idf.py build flash monitor`.
Andere Pins: `idf.py menuconfig` → Velnet.
Test der Paketauswertung am PC:

    cd test && gcc -g -fsanitize=address,undefined -I../main test_discovery.c ../main/discovery.c -o t && ./t
