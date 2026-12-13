# Fix 03-1 – Temperature measurement cancellation

Status: **FIXED**; Hardwareverhalten nicht verifiziert.

## Ursache und Lösung

Der Session-Reset löschte nur den Initialversand-Status. Die noch ausstehende
Sofortanforderung blieb erhalten. Der bisher unbenutzte Abbruch hätte außerdem
jede laufende Konvertierung einschließlich unabhängiger On-Demand-Messungen
verworfen. Ein gemeinsames Flag vermischte Session-Initialmessung und
Boot-/Scan-Messung.

Sessionbezogene Initialanforderungen haben nun einen eigenen, begrenzten Zustand:
`NONE → START_PENDING → WAITING_RESULT → READY → NONE`.
Erst erfolgreiches Puffern bestätigt die Anforderung. Start/Resume verlangen
einen frischen Wert. Neue Konvertierungen oder ein Scan invalidieren einen bereits
bereiten Cache als Initialergebnis; nach fehlgeschlagener Messung erfolgt kein
sofortiger Wiederholungszyklus. Die Anforderung wartet auf die nächste automatische
oder Recovery-Messung. Ein On-Demand-Ergebnis erfüllt keine Initialanforderung.

Stop und tatsächlicher Sud-Wechsel verwenden denselben bestehenden Resetpfad.
Sie entfernen ausstehende Initialanforderungen und verwerfen ausschließlich das
Ergebnis einer dafür gestarteten Konvertierung. Die physikalische Konvertierung
endet weiterhin asynchron nach ihrer normalen Frist; bis dahin startet keine
zweite Konvertierung. Ein unmittelbarer Neustart wartet diese Frist ab und
fordert danach einen eigenen frischen Wert an. Ausstehende Stops werden vor dem
Lesen und Puffern in `updateMeasurements()` verarbeitet.

Unabhängige On-Demand-Anfragen bleiben sowohl vor ihrem Start als auch während
einer Konvertierung erhalten. Reguläre automatische Messungen und Boot-/Scan-
Gesundheitsmessungen bleiben ebenfalls erhalten; außerhalb von RUNNING entsteht
kein sessionbezogener Versand. Der bestehende Outbox-Reset entfernt schon
gepufferte Werte mit der vorhandenen Verwerfungsdiagnose. Die persistente
Transportsequenz wird nicht zurückgesetzt.

Das automatische Intervall bleibt **60.000 ms**, gerechnet ab dem Start der
jeweiligen automatischen Konvertierung. Eine Initialmessung darf weiterhin sofort
starten, fällige Automatik hat Vorrang, On-Demand verschiebt das Intervall nicht.
Der bestehende 800-ms-Schutz vor einer unmittelbar fälligen Automatik bleibt
unverändert. Zeitvergleiche verwenden weiterhin überlaufsichere Differenzen.

## Geänderte Dateien

- `include/sensors/TemperatureSensor.h`, `src/sensors/TemperatureSensor.cpp`:
  getrennte Anforderungszustände und Markierung der laufenden Konvertierung.
- `src/app/SensorSessionCoordinator.cpp`: gezielter Abbruch, frühe Stop-Verarbeitung,
  Prüfung und Bestätigung des Initialergebnisses.
- `tests/test_temperature_cancellation.py`: 18 neue Verhaltenstests mit echter
  Sensor-, Koordinator-, Session-, Policy-, Transport- und Outbox-Implementierung;
  kontrollierte Uhr sowie Sensor-/Netzwerk-Doubles.
- `tests/test_initial_session_measurement.py`, `tests/test_requested_temperature.py`,
  `tests/test_temperature_sensor_recovery.py`: veraltete Quelltext-Assertions durch
  gleichwertige Verhaltenstests ersetzt.
- `tests/test_assignment_reconnect.py`, `tests/test_pressure_freshness.py`:
  vorhandene Doubles um die neue interne Schnittstelle ergänzt.
- Diese Dokumentation.

## Validierung

- Ausgangsstand: **298 Tests, 2 Failures, 0 Errors**.
- Zielgerichtete Temperatur-/Session-/Reconnect-/Druckfrische-Tests:
  **78 bestanden**; zusätzlich alle Temperaturmodule zusammen: **69 bestanden**.
- Gesamte Hosttestsuite: **316 Tests, 315 bestanden, 1 Failure, 0 Errors**.
  Einzig verblieben: `test_documented_pin_mapping_and_led_recovery`
  (`test_nano_esp32_port`), unverändert zu Fix 04 zurückgestellt.
- Abgedeckt: Stop vor Start, während Konvertierung, nach Ergebnis vor Puffern und
  nach Puffern vor Versand; anstehende/laufende unabhängige Anfragen; gleichzeitige
  Initial-/On-Demand-Anforderung; wiederholter Stop; unmittelbarer Neustart;
  Sud-Wechsel; Pause/Resume; Boot/Scan/Reset; unveränderter automatischer Takt;
  keine überholten Initialergebnisse und `millis()`-Überlauf.
- `pio run -e nanoesp32`: erfolgreich. `git diff --check`: erfolgreich.

| Ressourcen | Vorher (Fix 05-2) | Nachher | Differenz |
| --- | ---: | ---: | ---: |
| Statisches RAM | 61.940 Byte | 61.940 Byte | 0 Byte |
| Flash | 876.733 Byte | 876.929 Byte | +196 Byte |

Zusätzlich ein `uint8_t`-Zustand und eine boolesche Konvertierungsmarkierung;
keine dynamischen Allokationen oder zusätzlichen Puffer. Der ausgewiesene
statische RAM-Verbrauch bleibt unverändert.

## Verbleibende Risiken

Keine Hardwaretests, kein Flashen und keine Requests an reale Geräte durchgeführt.
Das tatsächliche OneWire-Bustiming und Abziehen/Wiederanstecken der Sensoren müssen
auf Hardware geprüft werden. Vorhandene synchrone OneWire-Kommandos und
Scratchpad-Lesezugriffe bleiben bestehen; es wurden keine Wartezeiten, `delay()`-
Aufrufe oder zusätzlichen Tasks eingeführt. Eine abgebrochene logische Anforderung
beendet die laufende Hardwarekonvertierung nicht vorzeitig (bei 12 Bit bis 750 ms),
blockiert dabei aber den Hauptloop nicht.

Keine Protokoll-, Intervall-, Druckmessungs- oder Regelungsänderungen. Frühere Fixes
bleiben erhalten; Fix 04 und 13 bleiben zurückgestellt. Vorhandene Benutzeränderungen
und der Git-Index bleiben erhalten. Kein Commit, Push oder Eingriff in die Historie.
