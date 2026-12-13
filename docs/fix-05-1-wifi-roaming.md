# Fix 05-1 – Unnötige WLAN-Trennungen verhindern

## Ursache und geänderte Dateien

Bei RSSI <= -70 dBm startete `NetworkManager` alle 60 Sekunden eine AP-Auswahl.
`scheduleAccessPointSelection()` trennte dabei die Station grundsätzlich vor dem
Scan. Anschließend wurde der stärkste SSID-Treffer gewählt, ohne die aktuelle
BSSID oder einen Mindestgewinn zu berücksichtigen. Auch ein einzelner AP führte
so regelmäßig zu einer unnötigen Trennung und Wiederanmeldung.

Geändert sind:

- `include/network/NetworkManager.h`: Zustand für Wechsel-Cooldown und Rückkehr
  zur vorherigen BSSID; Hilfsmethode zum Behalten der Verbindung.
- `src/network/NetworkManager.cpp`: verbundene Suche, Kandidatenfilter,
  Wechselbedingungen, Cooldown und Wiederherstellung nach fehlgeschlagenem Wechsel.
- `tests/test_wifi_roaming.py`: Erwartungen an die bisherige Trennung vor dem
  Scan an das neue Verhalten angepasst.
- `tests/test_wifi_roaming_behavior.py`: 20 neue Verhaltenstests mit tatsächlichem
  NetworkManager-Code, kontrollierter Uhr und WiFi-Double.
- `docs/fix-05-1-wifi-roaming.md`: dieser Bericht.

## Lösung, Hysterese und Cooldown

Schwaches Signal löst weiterhin frühestens nach **60 Sekunden** eine Suche aus,
aber keine Trennung. Während der 500-ms-Vorlaufzeit und des Scans bleibt die
bestehende Station-Verbindung bestehen. Der installierte ESP32-Core führt
`scanNetworks(false, true)` ohne eigenen Disconnect aus; die Anwendung entfernt
nur alte Scan-Ergebnisse. Initiale und tatsächlich getrennte Verbindungen behalten
ihren bisherigen Auswahl-/Reconnect-Pfad.

Ein verbundener AP-Wechsel setzt sämtliche folgenden Bedingungen voraus:

1. Der Scan liefert einen Kandidaten mit exakt der konfigurierten SSID und BSSID.
2. Die Kandidaten-BSSID unterscheidet sich von der aktuellen BSSID.
3. Die aktuelle Verbindung gehört zur konfigurierten SSID; ihre BSSID ist bekannt.
4. Die aktuelle Signalstärke ist **nach dem Scan weiterhin <= -70 dBm**.
5. Der Kandidat ist mindestens **10 dB stärker** als der aktuelle Live-RSSI.
6. Seit dem letzten Wechselversuch sind mindestens **300000 ms / fünf Minuten**
   vergangen; vor dem ersten Versuch gilt kein zusätzlicher Cooldown.

Unter den zulässigen Kandidaten gewinnt der stärkste RSSI. Erst dann trennt die
Firmware die bisherige Verbindung und verbindet gezielt mit Kandidaten-BSSID und
Kanal. Der Cooldown beginnt bei jedem Versuch, auch wenn dieser fehlschlägt;
Zeitdifferenzen sind unsigned und funktionieren über `millis()`-Überlauf hinweg.
Ohne besseren Kandidaten, bei fehlenden Treffern, unbekannter aktueller BSSID,
erholtem Live-RSSI oder Scanfehler bleibt die Verbindung erhalten. Es gibt dann
keinen automatischen Verbindungs-Fallback; die nächste Prüfung folgt frühestens
60 Sekunden nach Abschluss der Suche. `WIFI_AP_KEEP_CURRENT` nennt den Grund.

Scheitert ein Wechsel innerhalb des bestehenden **10-Sekunden-Verbindungsbudgets**,
versucht die Firmware einmal die vorherige BSSID samt Kanal wiederherzustellen.
Scheitert auch das, greift der normale Reconnect-Pfad. Echter Verbindungsverlust
ignoriert den Roaming-Cooldown. Auch während einer Suche eingetretener Verlust
führt zur normalen Auswahl eines verfügbaren APs. Der bestehende kontrollierte
WLAN-Reset für Netzwerkfehler bleibt erhalten.

Scan-Asynchronisierung ist ausdrücklich **nicht** Teil dieses Fixes (Fix 05-2).
Keine Änderungen an WebSocket-Protokoll, Gateway-Registrierung, Sensorlogik oder
Abhängigkeiten. Keine neuen dynamischen Datenstrukturen in der Anwendung.

## Testergebnisse

- `python3 -m unittest discover -s tests -p 'test_wifi_roaming*.py' -v`:
  **28/28 erfolgreich**, davon 20 neue Verhaltenstests. Abgedeckt sind ein einzelner
  AP über zehn Suchzyklen mit -75 dBm, schwankender RSSI, gleiche SSID mit mehreren
  BSSIDs, schlechtere/gleiche/nur 9 dB bessere Kandidaten, die exakte 10-dB-Grenze,
  stärkster gültiger Kandidat und Kanalwahl, andere/verborgene SSID, fehlende BSSID,
  Scanfehler/keine Treffer, Signalverbesserung während des Scans, Cooldown inklusive
  Timer-Überlauf, echter Verlust auch im Cooldown oder während des Scans,
  fehlgeschlagener Wechsel, fehlgeschlagene Wiederherstellung und bestehender
  Scan-Retry/Fallback bei getrennter Station.
- Gegenprobe mit ursprünglichem NetworkManager: Der neue `single-ap`-Test scheitert
  erwartungsgemäß an der Trennung vor dem Scan.
- `python3 -m unittest discover -s tests -p test_network_recovery.py -v`:
  **8/8 erfolgreich**.
- Gesamtsuite vor Änderung: **195 Tests, 9 Failures, 20 Errors**.
  Danach: **215 Tests, dieselben 9 Failures und 20 Errors**.
  Alle 29 fehlgeschlagenen Testnamen sind exakt identisch. Darunter bleibt
  `test_network_disconnect_diagnostics.test_failed_wifi_connect_logs_native_status`
  unverändert fehlerhaft; keine fremden Testfehler korrigiert.
  Vollständige bestehende Modulverteilung: [Fix-03-Bericht](fix-03-temperature-scheduling.md#validierung).
- `pio run -e nanoesp32`: **SUCCESS**, RAM 60340 Byte (18,4 %),
  Flash 871161 Byte (27,7 %); vorhandene GPIO-Mapping-Warnung aus dem Board-Core.
- `git diff --check`: erfolgreich.

## Verbleibende Risiken

Der synchrone Scan blockiert weiterhin den Hauptloop; der installierte Core kann
bis zu zehn Sekunden auf das Scanereignis warten. Kanalwechsel während des Scans
können den Datenverkehr trotz erhaltener Assoziation beeinträchtigen. Das behebt
Fix 05-2 separat. Ein stärkerer RSSI garantiert weder passende AP-Zugangsdaten noch
bessere IP-/Gateway-Erreichbarkeit; ein tatsächlicher Wechsel und eine eventuelle
Wiederherstellung unterbrechen bestehende TCP-Verbindungen. Die vorherige BSSID
kann inzwischen unerreichbar sein. Zeitdifferenzen setzen weniger als einen
vollständigen Timer-Umlauf zwischen relevanten Updates voraus.

Keine Hardwaretests, Uploads oder Funkmessungen mit realen APs durchgeführt.
Host-Doubles prüfen Entscheidungen und API-Aufrufreihenfolge; die native
Unsigned-Arithmetik prüft den Timer-Überlauf. Änderungen bleiben ungestaged im
Arbeitsverzeichnis. Kein Commit und kein Push durchgeführt.
