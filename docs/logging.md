# Logging des FermentationSensors

## Einstellung im Betrieb

Auf der lokalen HTML-Seite unter **Zentrales Logging** den **Mindest-Log-Level**
wählen und **Log-Level übernehmen** anklicken. Die Schwelle gilt sofort für
USB-Serial und VictoriaLogs, auch während einer laufenden oder pausierten
Messung. Die Firmware speichert den Wert in NVS und lädt ihn beim Neustart.
Der Standard ist `INFO`. Mit der separaten Einstellung **Remote Logging aktiv**
lässt sich der VictoriaLogs-Transport steuern.

| Level | Meldungen |
| --- | --- |
| `ERROR` | Fehlgeschlagene Operationen und technische Fehler |
| `WARN` | Kommunikationsverluste, Einschränkungen und Sicherheitsabschaltungen |
| `INFO` | Relevante Zustandswechsel, Sollwerte und Shadow-Aktorzustände |
| `DEBUG` | WebSocket-Verkehr, WLAN-Kandidaten, Druck-Rohdaten bei aktivierter Rohdiagnose und technische Details |

## Aufbau und Weiterleitung

Der bisherige Serial-Wrapper sammelte Zeilen in dynamischen Strings,
leitete sie als Komponente `Serial` weiter und leitete den Level aus
Schlüsselwörtern ab. Die erweiterte Serial-Weiterleitung hatte einen eigenen
Schalter. Der VictoriaLogs-Client konnte beim TCP-Verbindungsaufbau bis zu
800 ms im Anwendungsloop warten.

Log-Aufrufe geben nun Level und fachliche Komponente explizit an. Die Filterung
erfolgt vor dem Auswerten der Formatargumente. Der Logger wird nach den
USB-Bootmeldungen vor der Storage-Initialisierung registriert und übernimmt
nach dem Laden der Konfiguration die gespeicherte Schwelle. Der serielle
Wartungsdialog für `COMPACT_STORAGE` läuft direkt über USB-Serial.

Der Logger sendet weiterhin JSON Lines per HTTP an den konfigurierten
VictoriaLogs-Endpunkt. Ein Eintrag enthält `application`, `component`,
`deviceId`, `level`, `version` und `_msg`. Wenn beim Ereignis eine gültige
UTC-Zeit verfügbar ist, steht sie in `_time`. Anderenfalls verwendet
VictoriaLogs die Eingangszeit. Die früheren Levelnamen `WARNING` und
`CRITICAL` entfallen zugunsten von `WARN` und `ERROR`.

Die Remote-Warteschlange fasst 16 Einträge mit jeweils bis zu 383 Bytes
Meldungstext. DEBUG belegt höchstens die erste Hälfte der Kapazität.
Bei Überlauf werden alte Einträge verdrängt. Der USB-Transport überspringt
Zeilen bei vollem Puffer oder getrenntem USB-Host. DNS läuft in höchstens
einem Hintergrundtask. Der TCP-Verbindungsaufbau wird mit einem
nichtblockierenden Socket geprüft. Der Logger macht pro Schleifendurchlauf
höchstens einen Sende- oder Empfangsschritt. Er beendet Anfragen nach
1,2 Sekunden und wartet nach Fehlern 5 Sekunden bis zum nächsten Versuch.
Die Log-Ausgabe ist damit eine Diagnose mit begrenzter Pufferung.

## Temperatur und Kommunikation

`TemperatureController` meldet die Initialisierung, Aktivierung und Deaktivierung,
Sollwertänderungen und `Heating requested: ON/OFF` mit Istwert, Sollwert,
Freigabe, Sequenz und Grund. Sicherheitsbedingungen wie
`CONTROL_STATE_EXPIRED`, `BEER_MEASUREMENT_STALE` und `GATEWAY_DISCONNECTED`
sind auf `WARN` sichtbar. Die periodische Aktualisierung einer unveränderten
Steuerfreigabe löst keine zusätzliche INFO-Meldung aus.

`TemperatureSensor` meldet die bestätigte ROM-Erreichbarkeit und die
Qualität des Messwerts je Rolle. Die Warnung enthält den genauen Fehlercode.
[Erreichbarkeit und Messwertstatus](temperature-reachability.md)

`HeatingActuator` meldet den initialen Zustand und Zustandswechsel als
`[SHADOW] Heating ON` beziehungsweise `[SHADOW] Heating OFF` auf `INFO`. Der Zusatz
`physical_heating=false` kennzeichnet die simulierte Ansteuerung.
WebSocket-Nachrichtenformate, Steuergrenzen, Hysterese, Sicherheits-Timeouts
und Freigabebedingungen wurden beibehalten.

WebSocket-Payloads erscheinen auf `DEBUG`. Eingehende Nachrichten mit
unbekanntem Typ oder unbekannten Feldern werden ohne Payload protokolliert.
WLAN-Ereignisse enthalten SSID, BSSID und RSSI, soweit diese vorliegen.
Passwörter und Zugangsdaten werden an keiner WLAN-Logstelle ausgegeben.

## Verifikation

- Firmware-Build für `nanoesp32` erfolgreich. Der Build belegt 68.212 Bytes
  statischen RAM und 878.733 Bytes Flash.
- Host-Tests prüfen die Level-Filterung vor der Formatierung, die persistente
  Auswahl und Migration aus dem alten Config-Record, die Komponenten im
  VictoriaLogs-Format sowie DNS, partielle Writes und TCP-Timeouts.
- Temperaturtests prüfen Initialzustand, Shadow-Schaltflanken, Sollwertwechsel,
  Kommunikationsverlust und die Unterdrückung redundanter Meldungen.
- JavaScript-Syntax und der Aufruf von `PUT /api/log-level` über die
  HTML-Schaltfläche wurden mit Node.js und einem HTTP-Stub geprüft.
- Die Gesamtsuite lief mit 362 von 363 erfolgreichen Host-Tests. Der Test zur
  Pinbelegung scheitert bereits auf dem Ausgangscommit
  `1f8ec07`. Die Dokumentation und der Test erwarten Taster D3 und Session-LED
  D6. Der Firmwarecode verwendet Taster D6 und Session-LED D3.
- Ein Test mit physischem Nano ESP32 und einem laufenden VictoriaLogs-Server
  steht aus.
