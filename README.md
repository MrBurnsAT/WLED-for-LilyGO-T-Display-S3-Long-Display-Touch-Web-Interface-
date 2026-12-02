# WLED für LilyGO T-Display-S3-Long (Display + Touch + Web-Interface)

Basis: WLED `main` (Build 2607201), ESP32-S3, 16 MB Flash, 8 MB PSRAM.

## Flashen mit esptool.spacehuhn.com

1. Board per USB-C anschließen. Falls kein Port erscheint: **BOOT** gedrückt halten, kurz **RST** drücken, BOOT loslassen.
2. Auf https://esptool.spacehuhn.com/ **Connect** klicken und den Port wählen.
3. Datei `WLED_T-Display-S3-Long_merged_v5.bin` bei **Offset `0x0`** hinzufügen.
4. Optional zuerst **Erase** (empfohlen bei Erstinstallation, löscht alte Einstellungen).
5. **Program** klicken. Danach **RST** drücken.

`WLED_T-Display-S3-Long_update_only.bin` ist nur die App (für spätere Updates über WLED -> Config -> Update Software). Nicht bei `0x0` flashen.

## Erster Start

- Das Display schaltet sich nach ca. 0,5 s ein.
- WLED öffnet das WLAN **WLED-AP** (Passwort `wled1234`), Adresse `4.3.2.1`. Auf dem Display, Tab **Info**, stehen IP-Adresse, WLAN-Name und ein QR-Code zum Web-Interface.
- LED-Daten: **GPIO 6** (Header). Im Web-Interface unter Config -> LED Preferences änderbar.
- **BOOT-Taste (GPIO 0):** kurz drücken = Display an/aus (aus bleibt es, bis du die Taste wieder drückst; LEDs laufen weiter), 1 s lang halten = LEDs an/aus. Abschaltbar mit `bootButton` in den Usermod-Einstellungen, dann gilt wieder die normale WLED-Tastenbelegung.
- Der Schiebeschalter am Board trennt nur den Akku und ist per Software nicht auslesbar.

## Bedienung am Display (Querformat 640x180)

Links sechs große Tasten (Licht, Effekte, Paletten, Farbe, Presets, Info), rechts der jeweilige Bereich. Es wird nicht gewischt, nur getippt bzw. Regler/Liste gezogen.

| Taste | Funktion |
|---|---|
| Licht | Power-Taste, Helligkeit, Tempo, Intensität |
| Effekte | alle WLED-Effekte (alphabetisch) |
| Paletten | alle festen WLED-Paletten |
| Farbe | Farbrad (Farbton), 3 Farbslots, 10 Schnellfarben inkl. Weiß |
| Presets | gespeicherte Presets (ca. 4 s nach dem Start geladen) |
| Info | IP, WLAN, RAM/PSRAM, Laufzeit, Touch-Typ mit Rohkoordinaten, Display-Helligkeit |

Änderungen im Web-Interface erscheinen am Display und umgekehrt.

## Einstellungen (WLED -> Config -> Usermods -> TDisplayS3Long)

- **rotation**: 0 normal, 1 um 180° gedreht, 2/3 gespiegelt. Falls das Bild auf dem Kopf steht oder gespiegelt ist, hier ändern (gilt sofort).
- **backlight**: Helligkeit beim Start (5-255).
- **bootButton**: BOOT-Taste für Display an/aus nutzen (Standard: an).
- **timeoutS**: Display dimmt nach X Sekunden aus (0 = nie). Der erste Touch weckt nur auf und löst nichts aus.
- **touchFlipX / touchFlipY**: Falls Touch gespiegelt reagiert (Tab Info zeigt die Rohkoordinaten zur Kontrolle).

## Bootloop / Fehlersuche

- Serial-Log: USB-Anschluss des Boards, 115200 Baud (z. B. Console-Tab auf esptool.spacehuhn.com oder ein Serial-Monitor). Beim Start kurz RST drücken und das Log kopieren.
- `ets_loader.c 78` mit `TG0WDT_SYS_RST`: Flash-Header falsch (QIO statt DIO) – ab `_v2` behoben.
- Verschmiertes Bild, Streifen, Geisterbilder: Das Panel braucht komplette Bilder statt Teilbereiche – ab `_v3` behoben (Frame-Buffer im PSRAM, ganzes Bild pro Aktualisierung).
- Regler springen auf 0 / Listen springen nach oben / nichts lässt sich auswählen: fehlerhafte Touch-Koordinaten bei fehlenden Messwerten – ab `_v5` behoben.
- Bei jedem Problem: vor dem Neu-Flashen einmal **Erase** ausführen.

## Wichtig / Einschränkungen

- **Nicht auf echter Hardware getestet.** Die Firmware wurde nur kompiliert und das Image auf Gültigkeit geprüft. Display-Ausrichtung und Touch-Richtung können eine Korrektur über die Einstellungen oben brauchen.
- Zwei Hardware-Varianten des Boards werden automatisch erkannt: AXS15231B mit integriertem Touch (I²C 0x3B) und Hynitron CST3530 (I²C 0x58/0x5A). Bleibt der Touch ohne Reaktion, steht auf dem Info-Tab "Touch: keiner".
- Umlaute fehlen in den eingebauten Schriften (daher "Intensitaet"). Presetnamen mit Umlauten werden evtl. mit Lücken angezeigt.
- Die Power-Management-Chip (SY6970) wird nicht angesprochen. Batteriebetrieb und Akkuanzeige sind nicht eingebaut.

## Selbst bauen

```
git clone https://github.com/wled/WLED.git
# Inhalt dieses Pakets (quellcode/) in den WLED-Ordner kopieren:
#   usermods/tdisplay_s3_long/, lib/hyn_touch/, lib/lvgl/, lib/lv_conf.h, platformio_override.ini
npm ci && npm run build
pio run -e tdisplay_s3_long
```

LVGL ist das unveränderte `v8.3.11` (nur `src/` und `lvgl.h`). Das Image entsteht aus `bootloader.bin` (0x0), `partitions.bin` (0x8000), `boot_app0.bin` (0xe000) und `firmware.bin` (0x10000) per `esptool merge-bin --flash-mode dio --flash-freq 80m --flash-size 16MB`. **Wichtig:** Der Header muss DIO sein (wie bei LilyGOs Werks-Firmware und Arduino-IDE mit "QIO 80MHz" + OPI-PSRAM). Mit QIO im Header findet der ROM-Bootloader dieses Board nicht mehr (Bootloop mit `ets_loader.c 78`).
