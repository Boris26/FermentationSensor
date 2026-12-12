# Lokale Temperaturregelung im Shadow Mode

## Status

Diese Firmware enthält ausschließlich eine simulierte Heizanforderung. `SerialHeatingActuator` gibt die Zustandsänderungen über Serial aus. Es gibt keine ESP-NOW-Kommunikation und keine reale Heizungsansteuerung.

## Architektur

- `TemperatureController` wertet Isttemperatur, Sollwert, Regelfreigabe, Hysterese, Schaltzeiten und Sicherheitszustände aus.
- `IHeatingActuator` trennt die Regelungslogik vom Aktor.
- `SerialHeatingActuator` ist der erste Aktor und kennzeichnet Ausgaben als `[Heating][SHADOW]`.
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

## Logging

Wichtige Zustands- und Sicherheitsereignisse werden über die bestehende `RemoteLogger`-Infrastruktur an VictoriaLogs gesendet. Serielle Aktorausgaben erfolgen ausschließlich bei Zustandsänderungen.

## Validierung

- Nano-ESP32-Firmware wurde lokal erfolgreich gebaut.
- Hosttests decken Controller-Vertrag, Serial-Aktor, WebSocket-Steuerzustand und Konfigurationsfelder ab.
- Keine reale Hardwareansteuerung, kein Flashen und keine ESP-NOW-Implementierung wurden durchgeführt.
