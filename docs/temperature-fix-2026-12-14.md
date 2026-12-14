# Temperaturmanagement – Abschlussbericht 14.12.2026

## Basis und Erhalt des Arbeitsbaums

Basis: `7487d679ef4d5e8b22f9a11426f6565e807c39dd`, Branch `main`; lokaler Hauptbranch und Remote vor Beginn abgeglichen. Der Arbeitsbaum war bereits durch abgeschlossene WLAN-Fixes verändert. Keine Commits, Pushes, Firmware-Uploads, neuen Abhängigkeiten oder Frameworkänderungen. Historische Analysen bleiben unverändert. Temperaturänderungen liegen zusätzlich im Arbeitsbaum; der bestehende Index wird nicht verändert.

## Aufteilung und Architektur

Fünf spezialisierte Arbeitsbereiche wurden wegen der verfügbaren Parallelplätze teilweise nacheinander bearbeitet: OneWire/Treiber, Zustände/Recovery, Status/ROM-Speicher, Timing sowie unabhängige QA. Der Hauptagent integrierte Schnittstellen, Fehlerhistorie in der Anzeige, explizite Discovery und Dokumentation.

| Arbeitsbereich | Änderungen |
|---|---|
| Agent 1 – OneWire/Treiber | Adressierte Konvertierung, Busy/Ready, CRC, begrenzte Discovery und Protokolltestmigration. |
| Agent 2 – Zustände/Recovery | Gemeinsame Snapshot-Schnittstelle, Sicherung abgeschlossener Teilresultate, konsistente Readiness und Diagnoseübergänge im Koordinator. |
| Agent 3 – Status/ROM | Passive Statusdarstellung, ROM-CRC/Familie/Eindeutigkeit, persistierte Fehlerzustände und GPIO-Kommentare. |
| Agent 4 – Timing | Korrekte SLOW_LOOP-Zuordnung, Scheduling-/Cancellation-/Druckharnessmigration, Request-Ownership-Regressionen. |
| Agent 5 – QA | Dauerhafte Protokollproben, echte Store-/Regler-/WLAN-Integration und unabhängiges Review. |

`TemperatureSensor` besitzt exklusiv OneWire. Start/ausdrückliche Discovery führt höchstens eine ROM-Suche je `update()` aus (maximal 16 Versuche, acht gültige ROMs). Bekannte Rollen benötigen bei regulären Messungen und Recovery keine erneute ROM-Suche. Ungültige gespeicherte IDs werden nicht zu leeren, automatisch lernbaren Rollen umgedeutet. Die bestehende vorsichtige Erstzuordnung bleibt: einzelner Sensor zuerst Ambient, anschließend einzelner unbekannter Sensor Beer; zwei unzugeordnete Sensoren werden nicht willkürlich zugeordnet.

Messzyklus: IDLE → Ambient adressieren, Versorgung und Convert-T-Busy prüfen → mindestens 750 ms ohne Buszugriffe warten → Ready/Scratchpad/CRC prüfen → Beer entsprechend → unveränderliches abgeschlossenes Ergebnis veröffentlichen → IDLE. Einzelne fehlerhafte Rollen verhindern nicht die Messung der anderen. Beide erfolgreichen Konvertierungen benötigen zusammen etwa 1,5 s plus Loop-Latenz. Es gibt keine neuen Tasks, `delay()`-Aufrufe oder blockierenden Wartephasen.

Aktuelle Werte, Rolle/Gültigkeit/Zeitstempel, Gesundheitszustand und abgeschlossenes Zyklusergebnis sind getrennt. Der Koordinator verarbeitet abgeschlossene Teilresultate vor Recovery. Recovery wird höchstens einmal je fünf Sekunden angefordert; fehlende bekannte Sensoren werden direkt wieder angesprochen. Ein Fehler entwertet den Bierwert sofort beim Erkennen; die bestehende Regelung prüft zusätzlich dessen Alter. Konvertierungswartezeit blockiert weder Druckerfassung noch Netzwerkupdates. Session-Abbruch und automatische/angeforderte Messungen behalten getrennte Veröffentlichungseigentümerschaft.

## Befunde

| Befund | Status | Umsetzung |
|---|---|---|
| T1 ROM-Suche vor jeder Messung | Behoben | Direkte Adressierung; Discovery separat und begrenzt. |
| T2 zu kurze Konvertierung/alte Werte | Behoben innerhalb der Protokollgrenzen | 750 ms je Rolle; Busy→Ready erforderlich, CRC/POR/Unterspannung/Messbereich geprüft. Kein Übernehmen des Scratchpads nach abgelehntem Convert-T. |
| T3 aktive HTTP-Statusabfragen | Behoben | GET serialisiert ausschließlich passive Getter/Snapshots. Explizites POST-Discovery wird bei belegtem Bus abgelehnt. |
| T4 verlorene Teilmessung bei Recovery | Behoben | Abgeschlossene Ergebnisse mit Sequenz werden vor Recovery gesichert und verarbeitet. |
| T5 ungültige/doppelte ROM-Zuordnung | Behoben | Familie 0x28, ROM-CRC und Eindeutigkeit geprüft; persistierte Fehler explizit angezeigt, keine automatische Ersatzzuordnung. |
| T6 unvollständige Zustände/Diagnose | Behoben | Rollenweise Zustand und Zeitstempel; Fehlergrundänderungen/Recovery protokolliert; letzter historischer Fehler und begrenzte Zähler bleiben erhalten. |
| T7 Latenzen | Temperaturanteil behoben; Netzwerkanteil offen | Kein Dallas `begin()` in Recovery; begrenzte Discovery, adressierte Zugriffe; SLOW_LOOP trennt Netzwerk, Logger, Messkoordinator und Heizungsregelung. |

Hauptstellen: `src/sensors/TemperatureSensor.cpp`, `include/sensors/TemperatureSnapshot.h`, `src/app/SensorSessionCoordinator.cpp`, `include/sensors/TemperatureSensorId.h`, `src/storage/TemperatureSensorStore.cpp`, `src/network/ConfigHttpServer.cpp`, `src/network/ConfigPage.h`, `src/app/FermentationSensorApplication.cpp`. GPIO-Kommentare korrigiert; tatsächliche D2/GPIO5-Sensorbelegung unverändert.

## Validierung

`pio run -e nanoesp32`: erfolgreich. Keine Firmware übertragen.

| Ressource | Vorher (inkl. WLAN-Fixes) | Nachher | Änderung |
|---|---:|---:|---:|
| Statisches RAM | 62.388 B | 62.676 B | +288 B |
| Flash | 877.261 B | 877.933 B | +672 B |

Das sind Linkerwerte, keine Messung des minimal freien Laufzeit-Heaps oder der Stackreserven.

Die elf Analyseproben wurden in dauerhafte Tests überführt. Zusätzlich werden Scratchpad-CRC, Konvertierungsstart/-timeout, Verlust während Konvertierung, Versorgung, 32-Bit-Überlauf, historische Fehler, explizite Discovery und reale Heizungsabschaltung geprüft. Echte Store-Implementierung gegen beschädigte/duplizierte ROMs und Speicherlesefehler getestet. Der WLAN-/Temperaturintegrationstest umfasst 1.400 simulierte Loop-Ticks und ein 25 Sekunden verzögertes Scan-Ereignis; Sensorzyklen laufen weiter. Der Gateway-Code wird dort mitgebaut, seine Zustandsübergänge sind Gegenstand der vorhandenen Gatewaytests. HTTP wird über statischen Aufrufvertrag plus laufende Getter-Proben geprüft, nicht über einen echten HTTP-Socket.

Finaler Gesamtteststand (`python3 -m unittest discover -s tests`): **358 Tests, 357 erfolgreich, ausschließlich der bereits vorher vorhandene Pinmapping-Testfehler**. Keine neuen Testfehler; gegenüber der Baseline 26 zusätzliche Tests. Die vollständige Suite enthält auch die WLAN-Regressionstests. Unabhängiges Review fand keinen verbleibenden Implementierungsblocker. Hashvergleich schützt zwölf WLAN-/Build-/Historien-Dateien; der Index ist bytegleich zur Ausgangslage. `git diff --check` ist sauber.

Basis vor Temperaturänderungen: 332 Tests, 331 erfolgreich; bereits bekannter Fehler `test_nano_esp32_port.NanoEsp32PortTests.test_documented_pin_mapping_and_led_recovery` erwartet D3 für den Button, tatsächliche bestehende Belegung D6. Basis-Firmware: RAM 62.388 B, Flash 877.261 B.

## Grenzen und Hardwareprüfung

- Nutzerangaben: beide Sensoren dreipolig, Leitungen etwa 1 m, ausschließlich Beer betroffen. Pull-up, Versorgung am Sensor, Stecker/Masse, Topologie und Signalqualität sind weiterhin ungeprüft.
- Der Treiber verlangt separate Versorgung. Low bei READ POWER wird als `PARASITE_POWER_OR_BUS_LOW` diagnostiziert; es beweist keine parasitäre Verkabelung. Parasitäre Versorgung wird nicht mehr unterstützt.
- Busy→Ready und CRC liefern Protokollnachweise, aber der DS18B20 hat keinen Messungszähler. Ein defekter oder nicht konformer Sensor kann weiterhin falsche, CRC-gültige Werte liefern. Ein echter 85-°C-Wert wird nicht pauschal verworfen; das POR-Muster wird gesondert behandelt.
- Hostsimulation beweist keine elektrische Timingfestigkeit auf dem ESP32-S3. OneWire 2.3.8, installiertes Dallas-Paket 4.0.6 (Header meldet 4.0.5), Arduino-ESP32 2.0.17 und ESP-IDF 4.4.7 bleiben unverändert. Dallas liefert nur noch Typen/Konstanten, keine laufenden Buszugriffe.
- Bestehende synchrone Gateway-/Loggerpfade können weiterhin Loop-Latenzen verursachen (u. a. WebSocket-Handshake mit Bibliotheks-Timeout). Sie werden gesondert gemessen und hier nicht umgebaut. Eine harte Echtzeitgarantie für Erfassung oder Heizungsreaktion bei blockiertem Hauptloop wird nicht behauptet.
- Hardwaretest: Beer während einer Konvertierung trennen/wiederverbinden, Statusseite parallel pollen, WLAN-Reconnect/Scan auslösen, CRC-/Convert-T-Diagnose und Wiederkehr beobachten; Ambient muss weiter gültige Werte liefern. Heizungsanforderung muss bei ungültigem/veraltetem Beer-Wert ausbleiben.
- Beer- und Ambient-Sonden bzw. Steckverbindungen kontrolliert tauschen und ROM-Rollen dokumentieren: folgt der Fehler der Sonde, der Leitung oder dem Anschluss? Versorgung/GND am Beer-Sensor unter Last messen, Pull-up nach 3,3 V prüfen, bei Bedarf OneWire-Flanken am Sensor mit Oszilloskop/Logikanalysator vergleichen. Keine unbekannte Hardwareeigenschaft als feststehende Ursache behandeln.
