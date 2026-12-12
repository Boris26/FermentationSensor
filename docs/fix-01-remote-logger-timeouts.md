# Fix 01 – RemoteLogger TCP-Timeout

## Ursache und geprüfte Implementierung

Geprüft wurde die tatsächlich installierte und beim Build verwendete Plattform
Espressif32 7.1.2 mit `framework-arduinoespressif32
4.20017.260907+sha.dcc1105b` (Arduino-ESP32 2.0.17), nicht eine generische
Arduino-Stream-API. Keine Abhängigkeiten wurden aktualisiert.

In `libraries/WiFi/src/WiFiClient.cpp:325` setzt `setTimeout(seconds)` intern
`_timeout = seconds * 1000`. Die bisherige Angabe `800` ergab somit 800 Sekunden.
Die IP-basierte `connect(ip, port, timeout_ms)`-Überladung ab Zeile 220 wartet
mit `select()` in Millisekunden. Die Hostname-Überladung löst davor synchron DNS
auf. `WiFiGeneric.cpp:1566` wartet gegebenenfalls 16 Sekunden auf den DNS-Status
und anschließend 15 Sekunden auf die Auflösung. Der bisherige Request-Timer
begann erst nach Connect und Versand.

Die Semantik ist auch im veröffentlichten
[WiFiClient-Quelltext 2.0.17](https://github.com/espressif/arduino-esp32/blob/2.0.17/libraries/WiFi/src/WiFiClient.cpp#L220)
und im [DNS-Quelltext](https://github.com/espressif/arduino-esp32/blob/2.0.17/libraries/WiFi/src/WiFiGeneric.cpp#L1566)
nachvollziehbar.

## Geänderte Dateien und Lösung

- `include/network/RemoteLogger.h`: zusätzlicher Request-, DNS- und Backoff-Zustand.
- `src/network/RemoteLogger.cpp`: Connect explizit mit maximal 800 ms und IP-Adresse;
  höchstens verbleibendes Request-Budget. DNS allein läuft in einem kurzlebigen
  FreeRTOS-Task mit 4096 Byte Stack. Genau eine Auflösung darf ausstehen. Ihr
  Argument bleibt bei Timeout, WLAN-Verlust, Deaktivierung und URL-Wechsel bis zum
  Abschluss gültig; verspätete Ergebnisse abgebrochener Requests werden verworfen.
- `tests/test_remote_logger.py`: ausführbare Host-Regressionstests des echten
  RemoteLogger-Codes mit Clock-, Socket-, Arduino- und Task-Doubles.
- `docs/fix-01-remote-logger-timeouts.md`: dieser Bericht.

Das 1200-ms-Budget beginnt vor DNS/Connect/Versand und wird kooperativ in
`update()` geprüft. Statt der eigenen Warteschleifen von `WiFiClient::write()`
(erlauben wiederholte Ein-Sekunden-Wartezeiten) erfolgt pro Update genau ein
`send(..., MSG_DONTWAIT)`. Teilwrites werden fortgesetzt. Die Antwort wird mit
höchstens einem nicht wartenden `recv()` von 256 Byte pro Update verworfen;
ein dauerhaft sendender Server kann den Loop nicht in einer Leseschleife halten.
Nach Fehler oder Deadline gilt eine feste Retry-Pause von 5000 ms ab Abschluss
des Versuchs, auch über den `millis()`-Überlauf hinweg. Eine vollständige Übertragung
mit Antwortdaten und anschließendem Verbindungsschluss hebt die Pause auf.

JSON-Felder, HTTP-Ziel und Header bleiben erhalten. Logging bleibt best effort:
fehlgeschlagene Einträge werden wie bisher nicht erneut eingereiht, die Queue
bleibt auf 16 Einträge begrenzt. HTTP-Statuscodes werden wie bisher nicht ausgewertet.
Messwertprotokoll und Sensorlogik bleiben unverändert.

## Validierung

- `python3 -m unittest discover -s tests -p test_remote_logger.py -v`:
  **15/15 erfolgreich**. Abgedeckt: erreichbarer Server über IP und DNS,
  abgelehnter Connect, Connect-Timeout, keine Antwort, kontinuierliche Antwort,
  Teilwrites, blockierter Sendepuffer, Schreibfehler, DNS-Fehler und -Timeout,
  verspätetes DNS-Ergebnis/URL-Wechsel, fehlgeschlagene Task-Erzeugung,
  verbleibendes Connect-Budget sowie Timer-Überlauf. Wiederholte Connect-Fehler,
  Retry-Pause und anschließende Wiederherstellung werden ausführbar geprüft.
- `python3 -m unittest discover -s tests -p test_temperature_websocket_diagnostics.py -v`:
  **6/6 erfolgreich**, einschließlich bestehendem VictoriaLogs-Vertrag.
- Gesamtsuite vor Änderung: **156 Tests, 9 Failures, 20 Errors**.
  Nach Änderung: **171 Tests, dieselben 9 Failures und 20 Errors**.
  Die Mengen der fehlgeschlagenen Testnamen sind identisch; keine neuen Fehler.
- `pio run -e nanoesp32`: **SUCCESS**, RAM 60132 Byte (18,4 %),
  Flash 870329 Byte (27,7 %). Vorhandene GPIO-Mapping-Warnung aus dem Board-Core.
- `git diff --check`: erfolgreich.

Bestehende, nicht korrigierte Testfehler (Failures / Errors):

| Testmodul | Failures | Errors |
| --- | ---: | ---: |
| test_initial_session_measurement | 1 | 0 |
| test_measurement_outbox | 0 | 1 |
| test_measurement_runtime_state | 0 | 1 |
| test_measurement_sequence_allocator | 0 | 1 |
| test_measurement_stop | 0 | 2 |
| test_nano_esp32_port | 1 | 0 |
| test_network_architecture | 4 | 4 |
| test_network_disconnect_diagnostics | 1 | 0 |
| test_pressure_bubble_detector | 0 | 1 |
| test_pressure_diagnostics | 0 | 1 |
| test_storage_maintenance | 1 | 7 |
| test_temperature_transmission_policy | 1 | 2 |

Die Fehler betreffen überwiegend veraltete Struktur-/Textannahmen in Tests sowie
bestehende Host-Kompilierfehler bei SequenceAllocator und MeasurementSession.

## Verbleibende Blockierungen und Hardwaretests

TCP-Connect bleibt synchron: sein Socket-Warten ist auf maximal 800 ms begrenzt.
DNS kann im Hintergrundtask weiterhin bis etwa 31 Sekunden warten; es blockiert
dabei weder den Hauptloop noch erzeugt es weitere parallele Logger-DNS-Tasks.
Socket-Erzeugung/-Schließen, Speicherverwaltung und Task-Erzeugung bleiben kurze
synchrone Systemoperationen ohne harte Echtzeitgarantie. Das Request-Budget wird
beim nächsten `update()` nach Ablauf durchgesetzt, abhängig von der Loop-Frequenz.

Keine Hardwaretests durchgeführt: kein Upload, kein realer Logging-Server,
kein verworfener SYN unter realem WLAN, kein realer DNS-Ausfall, kein realer
Server ohne Antwort/mit vollem Sendepuffer und keine Messung der tatsächlichen
Loop-Latenzen oder Wiederherstellung am Nano ESP32. Die genannten Netzwerkszenarien
wurden durch deterministische Host-Doubles geprüft; der Firmware-Build prüft die
Kompatibilität mit der installierten ESP32-Implementierung.
