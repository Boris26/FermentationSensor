# Fix 06 – Gültigkeit und Aktualität von Druckmesswerten

## Ursache und Protokollprüfung

`PressureSensor::isAvailable()` bestätigt ausschließlich die Initialisierung.
Transport und Coordinator verwendeten dieses Flag trotzdem als Freigabe für
`pressurePa`. Der Cache enthielt vor dem ersten Read bzw. nach Stop eine 0 und
nach Lesefehlern weiterhin den alten Wert. Es fehlten ein Erfolgszeitstempel und
eine Altersprüfung. Die HTTP-Statusanzeige behandelte zudem einen erfolgreichen
alten Read ohne Frischeprüfung weiterhin als bereit.

Der bestehende `ServerClient::sendMeasurement()` serialisierte `pressurePa`
bereits vor dem Fix nur bedingt. Bei `pressureAvailable == false` fehlte das Feld
vollständig. Das Weglassen ist damit vorhandenes Firmware-Protokollverhalten;
kein Konflikt und keine Änderung von WebSocket-Feldern, Nachrichtentypen oder
Fehlercodes erforderlich. Insbesondere wird fehlender Druck weder als 0 noch als
`pressurePa: null` übertragen.

## Geänderte Dateien

- `include/sensors/PressureSensor.h`, `src/sensors/PressureSensor.cpp`:
  separate Messwertgültigkeit, letzter erfolgreicher Messzeitpunkt und Frische-API.
- `include/app/MeasurementTransport.h`, `src/app/MeasurementTransport.cpp`,
  `src/app/SensorSessionCoordinator.cpp`: gemeinsame Druckprüfung im Transport
  für reguläre und angeforderte Temperaturmessungen. Der Coordinator übergibt
  keine vermeintliche Druckgültigkeit aus `isAvailable()` mehr.
- `include/network/MeasurementOutbox.h`, `src/network/MeasurementOutbox.cpp`:
  interne Restgültigkeit des erfassten Druck-Snapshots.
- `src/network/ServerClient.cpp`: Restgültigkeit bei jedem Versand prüfen.
- `src/network/ConfigHttpServer.cpp`: HTTP-Status nutzt Frische für `ready` und
  `pa`; Hardwareverfügbarkeit und letzter Read-Status bleiben separat.
- `tests/test_pressure_freshness.py`: neue Verhaltens-/Serialisierungsprüfungen.
- `tests/test_bubble_window_delivery.py`, `tests/test_initial_session_measurement.py`,
  `tests/test_measurement_outbox.py`: betroffene Doubles/API- und Größenannahmen angepasst.
- `docs/fix-06-pressure-freshness.md`: dieser Bericht.

Die bereits uncommittierten Änderungen aus Fix 05-1 bleiben erhalten.

## Lebenszyklus und maximales Alter

| Ereignis | Messwertgültigkeit |
| --- | --- |
| Initialisierung erfolgreich | Sensor verfügbar, noch kein gültiger Messwert. |
| Erfolgreicher Read | Cache gültig; Zeitstempel wird nach Ende des Reads gesetzt. |
| Tatsächlich gemessene 0 Pa oder negativer Wert | Gültig; keine Prüfung auf positiven bzw. von null verschiedenen Druck. |
| Lesefehler | Live-Wert sofort ungültig; Verfügbarkeit und letzter Erfolgszeitpunkt bleiben erhalten. |
| Nächster erfolgreicher Read | Neuer Wert und Zeitstempel stellen die Gültigkeit wieder her. |
| Pause, Stop, Eintritt in RUNNING, Neukonfiguration oder erneutes begin() | Live-Wert ungültig bis zum nächsten erfolgreichen Read. |
| Alter oberhalb der Grenze | Frischeprüfung schlägt fehl, auch ohne weiteren Read. |

Maximales Alter: **3 × konfiguriertes `sampleIntervalMs`**, standardmäßig
**300 ms** bei unverändertem 100-ms-Sampling. Das erlaubt zwei ausgefallene
Zeitfenster bzw. normale Loop-Verzögerungen; ein tatsächlicher Read-Fehler
invalidiert unabhängig vom Restalter sofort. Alter genau an der Grenze ist noch
zulässig, darüber nicht mehr. Zeitdifferenzen sind unsigned; ein Erfolgszeitpunkt
von exakt 0 ist durch das separate Gültigkeitsflag eindeutig gültig.

`isAvailable()` bleibt Initialisierungsstatus, `isLastReadValid()` bleibt Ergebnis
des letzten Read-Versuchs. `hasFreshMeasurement(now)` kombiniert Verfügbarkeit,
Messwertgültigkeit und Alter. Ein abgelaufener Wert kann deshalb einen historisch
erfolgreichen Read haben, ohne aktuell sendbar zu sein.

## Erfassung, Outbox und Versand

Der Transport bestimmt die Druckgültigkeit selbst und speichert bei Erfassung
nur die verbleibende Lebensdauer im bestehenden Outbox-Payload. Der interne Name
`pressureAvailable` bezeichnet dort einen gültigen Snapshot, nicht die Hardware.
Der Sender prüft in Millisekunden erneut, ob diese Restgültigkeit abgelaufen ist.
So entfällt Druck auch bei verzögertem Erstversand oder Retry; Temperaturwerte,
Sequenz, ACK-Verhalten und bestehende Altersfelder bleiben erhalten. Die
Restgültigkeit wird nicht auf den WebSocket übertragen.

Bereits korrekt erfasste Snapshots sind historische Messungen: Ein späterer
Lesefehler invalidiert den Live-Cache, nicht rückwirkend frühere Samples. Deren
Druck wird nur innerhalb der gespeicherten Altersgrenze versendet. Die vorhandene
Session-Stop-Logik leert weiterhin die Outbox. On-Demand in IDLE oder PAUSED
verwendet keinen invalidierten Druckcache und kann trotzdem Temperaturen liefern.

Die HTTP-Statusseite zeigt ohne frischen Wert `ready: false` und `pa: null`.
Hardwarefehler und Lesefehler bleiben unterscheidbar; ein lediglich fehlender
aktueller Wert erhält dort `MEASUREMENT_UNAVAILABLE`, keinen erfundenen I2C-Fehler.
Weitere Verbraucher von `getPressurePa()`/`isAvailable()` wurden geprüft; außerhalb
der genannten Stellen bestehen keine weiteren Messwertfreigaben über Verfügbarkeit.

Fester Speicher: Outbox-Eintrag **28 → 32 Byte**, bei 384 Einträgen **+1536 Byte**.
Live-Zustand und Gesamtlayout ergeben weitere 8 Byte; Build-RAM insgesamt
**+1544 Byte** gegenüber dem Stand inklusive Fix 05-1. Keine neue dynamische
Messdatenallokation, keine Änderung von Druckmessfrequenz, Treiber-Wartezeit,
Blasenerkennung, Temperaturregelung oder Abhängigkeiten.

## Validierung

- `python3 -m unittest discover -s tests -p test_pressure_freshness.py -v`:
  **19/19 erfolgreich**, davon 18 Verhaltenstests und eine Status-Anbindungsprüfung.
  Abgedeckt: Initialisierung ohne Read, erster Read, 0 Pa, negativer Druck,
  Command-/Short-Read-Fehler mit Wiederherstellung, exakte Altersgrenze/Ablauf,
  IDLE-/PAUSED-Anforderung, reguläres RUNNING mit/ohne Druck, Stop/Neustart,
  Neukonfiguration/Reinitialisierung, Outbox-Verzögerung/Retry und Timer-Überlauf
  einschließlich Erfolgszeitpunkt null sowie Outbox-Ablauf über den Überlauf.
- Tests führen PressureSensor, LWLP5000-Treiber, Bubble-Detector/-Aggregator,
  Transport und Outbox tatsächlich aus. Die unveränderten Kontextabhängigkeiten
  des Coordinators/Sockets werden durch kleine Fassaden ersetzt; die getesteten
  Methoden `queueTemperatureIfEligible()` und `sendMeasurement()` werden wörtlich
  aus dem Produktionscode kompiliert. I2C und Uhr sind kontrollierte Doubles.
- Gegenprobe mit ursprünglichem Sender: `queued-expiry` scheitert erwartungsgemäß,
  weil der ursprüngliche Code den abgelaufenen Druck noch serialisiert.
- Gesamtsuite `python3 -m unittest discover -s tests`: vorher **215 Tests,
  9 Failures, 20 Errors**; danach **234 Tests, dieselben 9 Failures und 20 Errors**.
  Alle 29 fehlgeschlagenen Testnamen sind exakt identisch. Enthält auch die
  betroffenen bestehenden Treiber-, Bubble-, Outbox-, Temperatur- und Konfigurationstests.
- Bestehende Fehler wurden nicht korrigiert: überwiegend veraltete Struktur- und
  Textannahmen, daneben bestehende Host-Kompilierfehler bei SequenceAllocator und
  MeasurementSession. Vollständige Modulverteilung im
  [Fix-03-Bericht](fix-03-temperature-scheduling.md#validierung).
- `pio run -e nanoesp32`: **SUCCESS**, RAM 61884 Byte (18,9 %),
  Flash 871561 Byte (27,7 %).
- `git diff --check`: erfolgreich. Kein Commit, Push oder Eingriff in die Git-Historie.

## Verbleibende Risiken

Frische wird kooperativ beim Zugriff und bei der Serialisierung geprüft. Spätere
Transportlaufzeit ist ohne Empfangsbestätigung/Zeitprotokollerweiterung nicht
kontrollierbar. Ein Retry derselben Sequenz kann nach Ablauf das optionale
Druckfeld weglassen; Temperatur-Snapshot und Sequenz bleiben erhalten. Sehr kleine
konfigurierte Intervalle ergeben entsprechend kurze Gültigkeit und können bei
Loop-Jitter zu häufigerem Weglassen führen. Bestehende 30-ms-Treiberwartezeit und
Funk-/Socket-Blockierungen bleiben bestehen. Die Zeitrechnung setzt weniger als
einen vollständigen Timer-Umlauf zwischen relevanten Zugriffen voraus.

Keine Hardwaretests, Uploads oder Prüfung gegen einen realen Gateway durchgeführt.
