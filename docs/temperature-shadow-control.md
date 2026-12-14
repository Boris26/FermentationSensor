# Lokale Temperaturregelung im Shadow Mode

## Status

Diese Firmware enthält ausschließlich eine simulierte Heizanforderung. `SerialHeatingActuator` meldet den Initialzustand und Zustandsänderungen über das zentrale Logging. Es gibt keine ESP-NOW-Kommunikation und keine reale Heizungsansteuerung.

## Architektur

- `TemperatureController` wertet Isttemperatur, Sollwert, Regelfreigabe, Hysterese, Schaltzeiten und Sicherheitszustände aus.
- `IHeatingActuator` trennt die Regelungslogik vom Aktor.
- `SerialHeatingActuator` protokolliert `[SHADOW] Heating ON` und `[SHADOW] Heating OFF` auf `INFO` unter der Komponente `HeatingActuator`. Die Meldungen enthalten `physical_heating=false` und beim Startzustand `initial=true`.
- `ServerClient` empfängt `TEMPERATURE_CONTROL_STATE` über die bestehende WebSocket-Verbindung.
- `FermentationSensorApplication` führt den Controller unabhängig vom Messwert-Transfer aus.

## WebSocket-Vertrag

Nach Sensorregistrierung, Reconnect und Zuordnungsänderungen kann der Gateway folgende Nachricht senden:

```json
{"type":"TEMPERATURE_CONTROL_STATE","targetTemperature":19.0,"controlEnabled":true,"sequence":123}
```

`targetTemperature` ist nullable. `controlEnabled` ist erforderlich. Eine bestehende WebSocket-Verbindung allein erzeugt keinen gültigen Steuerzustand. Sequenznummern werden verwendet, um ältere Zustände abzulehnen; die Sensorseite verwirft Zustände außerdem bei Ablauf oder Verbindungstrennung.

## Regelparameter

- Hysterese: `temperatureHysteresisC`, Standard 0.5 K
- Mindest-Einschaltzeit: `minimumHeatingOnTimeSeconds`, Standard 30 s
- Mindest-Ausschaltzeit: `minimumHeatingOffTimeSeconds`, Standard 30 s
- Maximalalter der Biertemperatur: `temperatureMeasurementMaxAgeMs`, Standard 180000 ms
- Maximalalter des Steuerzustands: `temperatureControlStateMaxAgeMs`, Standard 60000 ms

Bei Erreichen oder Überschreiten des Sollwerts erfolgt die Abschaltung immer sofort und hat Vorrang vor Mindest-Einschaltzeiten.

## Sicherheitsabschaltungen

Die simulierte Heizanforderung wird unverzüglich AUS geschaltet bei fehlender oder veralteter Steuerfreigabe, fehlendem oder ungültigem Sollwert, fehlender oder veraltetem Biertemperaturmesswert, Gateway- oder Registrierungsverlust, pausierter Messung und Zuordnungswechsel.

Nach Neustart wird der Aktor einmalig AUS gesetzt. Es wird kein alter Steuerzustand wiederhergestellt.

## Diagnose fehlender Heizmeldungen

`ServerClient::handleIncomingMessages()` leitet Textframes an `handleMessage()`
weiter. `WS_RX` entsteht vor den fachlichen Prüfungen. Danach prüft
`ServerClient` Registrierung, Felder und Sequenz und speichert einen
gültigen Zustand für die aktuelle Verbindung. `takeTemperatureControlState()`
übergibt ihn einmalig an `FermentationSensorApplication::update()`, das zuerst
die Gateway-Session setzt und dann den Zustand an `TemperatureController::setControlState()`
weitergibt. Anschließend übergibt die Anwendung die letzte Biertemperatur und
ruft `TemperatureController::update()` auf. Eine tatsächliche Änderung der
Heizanforderung ruft `SerialHeatingActuator::setHeating()` auf. Der Aktor
schreibt über den zentralen Logger mit der Komponente `HeatingActuator`.
Der bisherige Aktortext lautete `Heating ON mode=SHADOW ...`. Eine Suche
nach dem Präfix `[SHADOW]` konnte diese Meldung nicht finden.

### Bestätigte Ursache am Gerät

Am 14. Dezember 2026 zeigte die Status-API des Sensors um 12:23 Uhr MEZ
`measurementState=IDLE`. Das Gateway war verbunden und registriert. Die
Biertemperatur war gültig und lag bei 21,12 °C. In VictoriaLogs hatten
`CONTROL_STATE_ACCEPTED`, `CONTROL_ENABLED` und
`TARGET_TEMPERATURE_CHANGED target_c=40.00` die Übernahme der Freigabe und
des Sollwerts bereits bestätigt. Der Controller meldete
`HEATING_INHIBITED reason=measurement_paused`. Dieser ältere Name gilt für
`IDLE` und `PAUSED`. Die neue Meldung verwendet `MEASUREMENT_INACTIVE`.

Die empfangenen Sequenzen 41 bis 50 stiegen im Abstand von etwa 15 Sekunden.
Im untersuchten Lauf sperrte die inaktive Messsitzung die Heizung. VictoriaLogs
enthielt den initialen AUS-Zustand des Shadow-Aktors und keine ON-Flanke.
Ohne ON-Flanke entsteht danach auch keine OFF-Flanke. Der Status meldete auf
dem Sensor den Firmwarestand `ce59294`. Die erweiterten Meldungen stehen ab
Firmware-Commit `329c165` zur Verfügung. Beim Wechsel der Messsitzung auf
`RUNNING` kann der Controller bei gültiger Freigabe und ausreichender
Temperaturdifferenz nach Ablauf der Mindest-Ausschaltzeit Heizen anfordern.

Der separate Fall einer tatsächlich wiederholten `sequence: 10` ist im
Hosttest abgedeckt. Dabei behält die erstmals angenommene Freigabe ihren
Empfangszeitpunkt und läuft nach mehr als 60 Sekunden ab.

## Logging

`TemperatureController` meldet die Aktivierung und Deaktivierung durch das
Gateway, Sollwertänderungen und `Heating requested: ON` beziehungsweise
`Heating requested: OFF` auf `INFO`. Die Meldungen enthalten die letzte
Biertemperatur, den Sollwert, die aktuelle Heizanforderung, die empfangene
Steuerungsfreigabe, die angewandte Sequenz und den Entscheidungsgrund.
`unavailable` kennzeichnet einen fehlenden oder ungültigen Temperaturwert.
Bei `CONTROL_STATE_EXPIRED` kann `control_enabled=true` stehen. Das Feld
zeigt die zuletzt empfangene Freigabe und der Grund erklärt ihre Sperrwirkung.

Wird die Anforderung blockiert, ist der neue Grund sichtbar, beispielsweise
`MEASUREMENT_INACTIVE`, `CONTROL_DISABLED`, `BEER_MEASUREMENT_INVALID`,
`BEER_MEASUREMENT_STALE`, `BEER_SENSOR_DISCONNECTED`, `BEER_SENSOR_NOT_CONFIGURED`,
`CONTROL_STATE_EXPIRED`, `INVALID_TARGET` oder
`TARGET_REACHED`. Sicherheitsgründe werden auf `WARN` protokolliert.
Wiederholte Schleifendurchläufe bei demselben Sperrgrund und unveränderte
Sollwerte und Freigaben bleiben still. Der Shadow-Aktor meldet den
initialen AUS-Zustand einmal und danach seine Schaltflanken. [Logging](logging.md)

## Validierung

- Der Hosttest für den WebSocket-Pfad nimmt das Beispiel mit Sequenz 10 an,
  bestätigt die Sperre bei inaktiver Messung auch bei erneuerter Freigabe
  und lässt die Freigabe bei wiederholter Sequenz ablaufen. Eine neue
  Sequenz erzeugt bei laufender Messung
  `Heating requested: ON` und `[SHADOW] Heating ON`. Eine Pause löst beide
  OFF-Meldungen aus.
- Die Controller-Tests decken den einmaligen Initialzustand, Soll- und
  Freigabewechsel, geänderte Sperrgründe, deren Deduplizierung und die
  Diagnosewerte in den Meldungen ab.
- Der Nano-ESP32-Firmware-Build war erfolgreich. Von 364 Host-Tests
  bestanden 363. Der bekannte Test zur abweichenden D3/D6-Belegung
  scheitert weiterhin.
- 78 relevante Hosttests für Controller, WebSocket und Remote-Logging
  bestanden nach der Live-Diagnose erneut.
- Status-API und VictoriaLogs bestätigten den Sperrgrund auf der
  installierten Firmware. Die Schaltflanken der korrigierten Firmware
  wurden im Hosttest geprüft.
