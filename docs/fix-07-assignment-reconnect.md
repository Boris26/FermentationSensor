# Fix 07 – Konsistente Sud-Zuordnung beim Reconnect

## Ursache und geprüfter Vertrag

`ASSIGN_MEASUREMENT` wurde vom Coordinator mit Session-Reset verarbeitet,
`REGISTER_SENSOR_ACK` setzte die aktive `beerId` dagegen direkt im ServerClient.
Beim Offline-Wechsel A → B blieben deshalb Session, Outbox und Bubble-Zustand von
A erhalten. Die Messpakete enthalten selbst keine Sud-ID.

Der bestehende Gateway-Vertrag und seine Implementierung wurden im lokalen
BeerDataStore ausschließlich gelesen:
`docs/fermentation-sensor-gateway.md`, Abschnitt „Manuelle Assignment-Auslieferung
und Reconciliation“, und `src/FermentationSensorGateway/websocket_server.py`.
Eine vorhandene `beerId` im Registrierungs-ACK ist die aktuelle persistente
Zuordnung. **Ohne aktive Zuordnung fehlt das Feld**; Abwesenheit bedeutet hier
also nicht „unbekannt/unverändert“. Explizite Aufhebung erfolgt über
`STOP_MEASUREMENT`. `null`, leere oder unsichere IDs sind keine definierten
Aufhebungsformate und werden nicht als solche neu eingeführt.

## Lösung und Lebenszyklus

Beide Zuordnungsnachrichten erzeugen nun ein Ereignis für den Coordinator.
`applyMeasurementAssignment()` vergleicht die bisherige und die angekündigte ID
und verwendet bei einer tatsächlichen Änderung den vorhandenen gemeinsamen
`resetSessionRuntime(true)`-Pfad. Es gibt keine zweite Reset-Implementierung.
Der Übergang erfolgt vor weiterer Temperaturerfassung/-antwort; der Sender
verweigert Messpakete, solange die Zuordnung noch auf Verarbeitung wartet.

| Ereignis | Verhalten |
| --- | --- |
| Erstregistrierung ohne ID | Unzugeordnet und IDLE; bei bereits leerem Kontext kein zusätzlicher Reset. |
| Erstregistrierung mit ID | Kontext setzen, IDLE; gegebenenfalls zuvor unzugeordnet gepufferte Daten verwerfen. |
| Reconnect mit gleicher ID | Session, Outbox, Retry-Zustand, Temperaturpolicy und Bubble-Zustand erhalten. |
| Reconnect mit anderer ID | Alten Runtime-Zustand zurücksetzen, dann neue ID setzen; IDLE. |
| Reconnect ohne ID nach Zuordnung A | Gemäß Gateway-Vertrag Aufhebung: alten Zustand zurücksetzen und Kontext leeren. |
| Wiederholtes ASSIGN mit derselben ID | In IDLE, RUNNING und PAUSED idempotent; bestehende Session/Puffer erhalten. |
| ASSIGN mit anderer ID | Derselbe Übergang wie Registrierung; anschließend bestehendes ASSIGN_ACK. |
| STOP_MEASUREMENT | Vorhandener vollständiger Reset und Aufhebung samt STOP_ACK bleiben erhalten. |
| ACK mit ungültiger/leerem/null-ID | Registrierung nicht freigeben; bisherigen lokalen Zustand nicht umdeuten. |

Registrierung erzeugt kein zusätzliches `ASSIGN_MEASUREMENT_ACK`. Der bestehende
Registrierungs-/Laufzeitstatus-Sync erfolgt nach der Zuordnung, sodass keine alte
RUNNING-Session als Zustand von B gemeldet wird. Bei Transportverlust werden noch
nicht verarbeitete Zuordnungsereignisse des alten Sockets entfernt; die aktive
lokale ID und Offline-Messdaten bleiben bis zur neuen Reconciliation erhalten.

## Reset, Messdaten und Diagnose

Der gemeinsame Reset stoppt die Session, leert die Outbox einschließlich
Send-/Retry-Zustand, setzt Temperaturpolicy und Initialmessungsstatus zurück und
beendet die Pressure-/Bubble-Session samt ausstehenden Fenstern. Der vorhandene
Regelungs-Runtime-Zustand wird ebenfalls geleert. Veraltete ausstehende
Measurement-ACKs und gespeicherter Temperaturregelungskontext im Client werden
beim Leeren des Sud-Kontexts entfernt. Spätere alte ACKs können wegen der
fortlaufenden Sequenzen keinen neuen Eintrag bestätigen.

Der persistente Sequenzallocator wird weder zurückgesetzt noch neu initialisiert.
Die bestehende `MeasurementOutbox::resetRuntimeState()`-Semantik ist dafür bereits
geeignet und wird für Fix 07 nicht verändert.

Verwürfe werden vor dem Leeren über die bestehende Serial-/RemoteLogger-Brücke
sichtbar: `MEASUREMENT_ASSIGNMENT_CHANGED` mit alter/neuer ID,
`MEASUREMENT_OUTBOX_DISCARDED warning` mit Anzahl sowie erster/letzter Sequenz und
`BUBBLE_WINDOWS_DISCARDED warning` mit Zahl abgeschlossener Fenster und Information
über ein verworfenes Teilfenster. Eine volle Outbox erzeugt eine begrenzte
Zusammenfassung statt hunderter serieller Einzelmeldungen. Warnungen werden bei
aktivem Remote-Logging auch ohne Extended-Logging weitergereicht.

## Geänderte Dateien für Fix 07

- `include/network/ServerClient.h`, `src/network/ServerClient.cpp`: Ereignisse für
  beide Quellen, Quellkennzeichen für ACK, Versandbarriere und Kontextbereinigung.
- `include/app/SensorSessionCoordinator.h`, `src/app/SensorSessionCoordinator.cpp`:
  zentraler Vergleich/Übergang, Verarbeitung vor Messungen und Status-Sync.
- `src/app/MeasurementTransport.cpp`: Diagnose vor dem Outbox-Reset.
- `include/sensors/BubbleActivityAggregator.h`, `src/sensors/PressureSensor.cpp`:
  nur lesender Fensterzähler und Diagnose beim vorhandenen Session-Reset;
  keine Änderung der Blasenerkennung.
- `tests/test_assignment_reconnect.py`: neue Verhaltensprüfungen.
- `tests/test_measurement_assignment.py`, `tests/test_pressure_freshness.py`:
  betroffene Erwartungen und Sender-Fassade angepasst.
- `docs/fix-07-assignment-reconnect.md`: dieser Bericht.

Die vorherigen uncommittierten Fixes 05-1 und 06 bleiben erhalten.

## Validierung

- `python3 -m unittest discover -s tests -p test_assignment_reconnect.py -v`:
  **16/16 erfolgreich** (15 Verhaltensprüfungen und eine Prüfung der Aufrufreihenfolge).
  Abgedeckt: beide Erstregistrierungen, identische ID in RUNNING/PAUSED,
  identische wiederholte ASSIGNs, geändertes/fehlendes Registrierungsfeld,
  explizite Aufhebung/Neuzuordnung, volle Outbox, ausstehendes und verspätetes ACK,
  A offline puffern → B registrieren, ungültige/null/leere IDs sowie fortlaufende
  Sequenzen. Kein alter A-Eintrag wird nach dem Übergang als B gesendet.
- Die Tests kompilieren die relevanten Parser-, Sender- und Coordinator-Methoden
  wörtlich aus dem Produktionscode gegen Socket/LED/Controller-Fassaden. Session,
  Outbox, Transport, Drucktreiber und Bubble-Komponenten werden tatsächlich ausgeführt.
- Gegenprobe mit ursprünglichem REGISTER_ACK-Handler: `changed-registration`
  scheitert erwartungsgemäß an der direkten Kontextübernahme ohne Reconciliation.
- Bestehende `test_measurement_assignment.py`: **6/6 erfolgreich**.
- Gesamtsuite vor Fix 07: **234 Tests, 9 Failures, 20 Errors**;
  danach **250 Tests, dieselben 9 Failures und 20 Errors**. Alle 29 fehlgeschlagenen
  Testnamen sind exakt identisch. Keine fremden Fehler korrigiert; bestehende
  Modulverteilung im [Fix-03-Bericht](fix-03-temperature-scheduling.md#validierung).
- `pio run -e nanoesp32`: **SUCCESS**, RAM 61892 Byte (18,9 %),
  Flash 872329 Byte (27,7 %).
- `git diff --check`: erfolgreich. Kein Commit, Push oder Eingriff in die Git-Historie.

## Auswirkungen auf BeerDataStore und Grenzen

Keine Änderungen an BeerDataStore oder am WebSocket-Protokoll. Bekannte alte,
nicht bestätigte lokale Messwerte werden beim erkannten Sud-Wechsel bewusst
verworfen und nicht unter B erneut eingereiht. Neue Zuordnungen starten keine
Messung automatisch; bei unveränderter ID bleibt die bisherige Historienübertragung
möglich. Bereits serverseitig gespeicherte Werte werden nicht verändert.

**Eine vollständige Zuordnungsgarantie ist mit dem bestehenden Protokoll nicht
möglich:** Bereits versandte/in Bearbeitung befindliche Pakete tragen weder Sud-ID
noch Zuordnungsversion. Eine serverseitige Neuzuordnung vor dem Empfang des
Sensorbefehls kann die Firmware nicht rückwirkend absichern. Ebenso bleibt eine
zwischenzeitliche Änderung A → B → A während Offline mit abschließend gleicher ID
unerkennbar. Die lokale Versandbarriere und Reconciliation sichern nur die danach
neu gesendeten Pakete ab. Alte Historie wird weder umgehängt noch rekonstruiert.

Ein älterer Gateway, der beerId auch bei aktiver Zuordnung grundsätzlich weglässt,
entspricht nicht dem geprüften Vertrag und würde als unzugeordnet behandelt.
Diagnosen bleiben best effort und nicht persistent. Keine Hardwaretests, Uploads
oder End-to-End-Prüfung mit realem Gateway/BeerDataStore durchgeführt.
