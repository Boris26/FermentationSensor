# Fix 03 – Temperaturmessungen korrekt planen

## Ursache und geänderte Dateien

Der Startpfad in `TemperatureSensor::update()` kehrte ohne Auftrag und ohne
fällige Automatik nur innerhalb der letzten 800 ms vor dem Intervallende zurück.
Außerhalb dieser Spanne fiel er bis `requestTemperatures()` durch und setzte den
Automatik-Zeitpunkt erneut. Nach einer Konvertierung begann so fast sofort die
nächste. Zusätzlich unterdrückte `!onDemandRequested` in `automaticDue` den
Automatik-Vorrang, wenn gleichzeitig eine Sondermessung anstand.

Geändert sind ausschließlich:

- `src/sensors/TemperatureSensor.cpp`: Auswahl und Intervallprüfung im bestehenden
  Konvertierungsstartpfad korrigiert (acht eingefügte, fünf entfernte Zeilen).
- `tests/test_temperature_scheduling.py`: 14 verhaltensbasierte Host-Tests des
  tatsächlichen TemperatureSensor-Codes mit kontrollierter Uhr und Bus-Doubles.
- `docs/fix-03-temperature-scheduling.md`: dieser Bericht.

## Scheduling und Priorisierung

| Situation | Verhalten |
| --- | --- |
| Konvertierung läuft | Kein neuer Start; Ergebnis erst nach der ermittelten Konvertierungszeit lesen. Ein Update beendet höchstens die bestehende Konvertierung. |
| Immediate angefordert oder Automatik fällig | Automatische Konvertierung hat Vorrang, auch bei gleichzeitigem On-Demand-Auftrag. |
| Weder Automatik noch On-Demand angefordert | Sofort zurückkehren, keine Bus-Konvertierung starten. |
| Nur On-Demand, mindestens 800 ms bis zur Automatik | Separate asynchrone Konvertierung starten, Automatik-Zeitpunkt unverändert lassen. |
| Nur On-Demand, weniger als 800 ms bis zur Automatik | Auftrag warten lassen; zunächst die bevorstehende Automatik ausführen. |

Die vorhandene Schutzspanne beträgt weiterhin 750 ms maximale Konvertierungszeit
plus 50 ms Reserve. Genau 800 ms Restzeit erlauben noch einen On-Demand-Start.
Die Subtraktion der Restzeit erfolgt erst nach Ausschluss einer bereits fälligen
Automatik; damit entsteht dort kein Unterlauf.

Das unveränderte `TEMPERATURE_INTERVAL_MS = 60000` gilt zwischen automatischen
**Starts**. Nur ein automatischer Start setzt `_lastMeasurementMs` neu. Späte
Updates lösen eine einzelne aktuelle Messung aus, keine Nachholserie. Immediate
umgeht weiterhin das Intervall: beim Boot, nach Scan/Reset und bei Eintritt in
RUNNING. Eine vor einem Immediate-Auftrag begonnene automatische Konvertierung
wird weiterhin erst beendet und ihr Ergebnis verworfen; ein laufendes
On-Demand-Ergebnis bleibt dabei erhalten.

Der Sensor puffert keine eigenen On-Demand-Aufträge. Der bestehende Coordinator
hält den Auftrag bis zum Start seiner separaten Konvertierung offen und erkennt
diese an `isOnDemandConversion()`. Automatische Konvertierungen übernehmen einen
wartenden Sonderauftrag nicht. On-Demand bleibt in IDLE, RUNNING und PAUSED
verfügbar; Pause und Stop verschieben den Automatik-Takt nicht. Scan und
Sensorzuordnungs-Reset bleiben während laufender Konvertierung gesperrt.
Unsigned-Zeitdifferenzen erhalten das Verhalten über `millis()`-Überlauf hinweg.

Keine neuen Wartezeiten, `delay()`-Aufrufe, Zustandsfelder oder Allokationen.
`setWaitForConversion(false)` und das asynchrone Lesen bleiben unverändert.
Keine Änderungen an Session-/WebSocket-Protokoll, Temperaturregelung,
Druckmessung, Konfiguration oder Abhängigkeiten.

## Validierung

- Neue Scheduler-Tests: **14/14 erfolgreich**. Prüfen frühe Updates und exakte
  Fälligkeit, genau einen Start, Verhalten nach Abschluss, Immediate im Leerlauf
  und während automatischer/angeforderter Konvertierung, On-Demand zwischen und
  am Rand der Automatikintervalle, die 800-ms-Grenze, wartende Aufträge,
  Scan-/Reset-Sperren und anschließenden Immediate-Start, Zustandswechsel,
  Zeitüberlauf sowie späte Updates ohne Nachholserie.
  Die Zustandstests verwenden die reale MeasurementSession und bilden die
  unveränderten Coordinator-Hooks für Eintritt in RUNNING nach.
- Gegenprobe mit ursprünglichem TemperatureSensor-Code: die neuen Szenarien
  `interval`, `demand-due` und `demand-guard` schlagen erwartungsgemäß fehl.
- `test_requested_temperature.py`: **4/4 erfolgreich**.
- `test_temperature_sensor_recovery.py`: **3/3 erfolgreich**.
- `test_initial_session_measurement.py`: **3/4 erfolgreich**; ausschließlich der
  bereits bestehende Fehler `test_stop_cancels_unconsumed_request` bleibt bestehen.
- Gesamtsuite vor Änderung: **181 Tests, 9 Failures, 20 Errors**.
  Danach: **195 Tests, dieselben 9 Failures und 20 Errors**.
  Alle 29 fehlgeschlagenen Testnamen wurden vor/nach Änderung exakt verglichen.
- `pio run -e nanoesp32`: **SUCCESS**, RAM 60324 Byte (18,4 %),
  Flash 870829 Byte (27,7 %); vorhandene GPIO-Mapping-Warnung aus dem Board-Core.
- `git diff --check`: erfolgreich.

Ausgeführte Tests jeweils mit
`python3 -m unittest discover -s tests -p <Dateiname> -v`, Gesamtsuite mit
`python3 -m unittest discover -s tests`.

Bestehende Testfehler unverändert; nicht korrigiert:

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

Überwiegend veraltete Struktur-/Textannahmen sowie bestehende Host-Kompilierfehler
bei SequenceAllocator und MeasurementSession. Der widersprüchliche bestehende
Stop-/Immediate-Cancellation-Test wurde nicht im Rahmen dieses Scheduler-Fixes geändert.

## Verbleibende Risiken

Die Ausführung bleibt kooperativ: Ein später Loop kann Messungen verzögern.
Eine Flut expliziter Immediate-Anforderungen kann On-Demand-Aufträge verzögern;
deren bestehender Coordinator-Timeout bleibt unverändert. Zeitarithmetik setzt
weniger als einen vollständigen Timer-Umlauf zwischen relevanten Updates voraus.
Die 50-ms-Reserve ist keine harte Echtzeitgarantie für Busoperationen.
Bestehende synchrone OneWire-Kommandos und Bus-Scans bleiben erhalten.
Keine Hardwaretests, Uploads oder Messungen realer Bus-/Konvertierungslatenzen;
Host-Tests prüfen die Scheduler-Logik mit nativer Unsigned-Überlaufarithmetik,
der Firmware-Build deren Übersetzbarkeit für ESP32.
