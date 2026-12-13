# Projektaudit FermentationSensor – 12. Dezember 2026

Geprüfter Stand: Commit `2353ec1`, Firmwareversion `1.0.0-5-g2353ec1`, Target Arduino Nano ESP32. Die Firmware ist baubar, enthält aber mehrere relevante Funktions- und Zuverlässigkeitsfehler. Für einen unbeaufsichtigten Dauerbetrieb sollten insbesondere Befunde 1–3 und 8 behoben werden. Die Temperaturregelung ist derzeit ausschließlich Shadow Mode; die Befunde dazu betreffen gegenwärtig simulierte Schaltentscheidungen.

Der Audit umfasst Quellcodeprüfung von Anwendungsablauf, Temperatur-/Druckerfassung, Regelung, Netzwerk, HTTP-Konfiguration, WebSocket-Protokoll, Persistenz und Tests. Zusätzlich wurden die vorhandene Hosttestsuite, ein Firmware-Build und gezielte C++-Verhaltensproben ausgeführt. Es wurden keine Firmware-Funktionsänderungen vorgenommen, keine Geräte geflasht und keine Requests an reale Geräte oder Gateways gesendet. Vorhandene IDE-Änderungen wurden nicht bearbeitet. Dies ist kein Hardwaretest und kein Penetrationstest eines laufenden Netzwerks.

**Nachweise und Einordnung**

- `pio run -e nanoesp32`: erfolgreich, 60.116 Byte statischer RAM (18,3 %), 869.369 Byte Flash (27,6 %). Das belegt keine ausreichende Heapreserve unter Last. Vollständiges [Buildprotokoll](build.log).
- Installierte Versionen: Espressif32 7.1.2, Arduino-ESP32-Paket `4.20017.260907+sha.dcc1105b`, DallasTemperature 4.0.6, OneWire 2.3.8, ArduinoHttpClient 0.6.1.
- `python3 -m unittest discover -s tests -v`: 156 Tests ausgeführt, 9 Fehlschläge, 20 Fehler. Ein Klassen-Setup scheitert bereits vor Ausführung seiner Testfälle. Daher lässt sich daraus keine einfache Gesamt-Erfolgsquote für alle vorgesehenen Testfälle ableiten. Kompakte [Fehlerliste](tests-summary.txt).
- Zusätzliche [C++-Probe](probe.cpp): kompiliert und ausgeführt gegen die tatsächlichen Implementierungen von Controller und Aggregator; Ergebnisse unten.
- P1: vor verlässlichem Einsatz beheben. P2: relevante Funktions-, Sicherheits- oder Wartbarkeitslücke. Sicherheitseinstufungen setzen die jeweils genannte Erreichbarkeit voraus. Kein bestätigter P0-Befund.

**1. P1 – Remote-Logging setzt einen Timeout von 800 Sekunden**

Fundstelle: `src/network/RemoteLogger.cpp:234`, Aufruf aus `src/app/FermentationSensorApplication.cpp:124`.

`_client.setTimeout(800)` wird unmittelbar vor dem synchronen TCP-Verbindungsaufbau ausgeführt. Im tatsächlich installierten Framework nimmt `WiFiClient::setTimeout(uint32_t seconds)` Sekunden entgegen und setzt auch den Connect-Timeout auf `seconds * 1000` (`libraries/WiFi/src/WiFiClient.cpp:325`). Hier werden somit 800.000 ms konfiguriert. Der eigene `REQUEST_TIMEOUT_MS = 1200` greift erst nach erfolgreichem Connect und Versand.

Bei einem Ziel, dessen Verbindungsversuch bis zum Timeout wartet, kann der Hauptloop extrem lange stehen bleiben; frühere TCP-/Netzwerkfehler können die Wartezeit verkürzen. Druckmessung, Tasterverarbeitung und Regelungsupdates finden währenddessen nicht statt. Logging ist standardmäßig aktiv und verwendet eine fest eingetragene private IP-Adresse.

Abhilfe: Connect-Timeout ausdrücklich in der richtigen Einheit setzen; DNS, Connect und Schreiben zeitlich begrenzen beziehungsweise aus dem Messloop entkoppeln. Fehlversuche mit Backoff behandeln. Abnahme: unerreichbaren beziehungsweise Pakete verwerfenden Logserver simulieren und maximale Loop-Latenz messen. Der Einheitenfehler ist durch den installierten Bibliothekscode bestätigt; die tatsächliche Wartezeit wurde nicht am Gerät gemessen.

**2. P1 – Die automatische Temperaturmessung ignoriert weitgehend ihr Intervall**

Fundstelle: `src/sensors/TemperatureSensor.cpp:137`, insbesondere Zeilen 144–157.

Wenn weder ein Auftrag noch eine automatische Messung fällig ist, wird nur in den letzten 800 ms vor dem Intervallende zurückgekehrt. Bei beispielsweise `elapsedMs = 1000` und dem 60.000-ms-Intervall fällt der Code bis `requestTemperatures()` durch. Anschließend wird `_lastMeasurementMs` erneut gesetzt. Nach Abschluss der Konvertierung beginnt damit praktisch sofort die nächste; auch in IDLE wird dieser Pfad aufgerufen.

Das erzeugt unnötige Busaktivität, verändert Mess-/Übertragungsverhalten und lässt für Scan-/Resetoperationen wenig Zeit ohne laufende Konvertierung. Außerdem enthält `automaticDue` die Bedingung `!onDemandRequested`: Ein eingehender Sonderauftrag kann die eigentlich fällige Automatik verdrängen, entgegen der beschriebenen Priorität.

Abhilfe: Ohne fällige Automatik und ohne Sonderauftrag sofort zurückkehren; die Vorrangregel separat und ausdrücklich modellieren. Abnahme mit kontrollierter Uhr: kein automatischer Start vor Fälligkeit, genau ein Start bei Fälligkeit, Immediate-Start und Sonderauftrag am Intervallrand prüfen. Statisch eindeutig nachgewiesen; keine Frequenzmessung auf Hardware.

**3. P1 – Taster und Session-LED sind gegenüber der Dokumentation vertauscht**

Fundstelle: `include/config/Config.h:32`, `README.md:27`.

README: Taster D3/GPIO6, Session-LED D6/GPIO9. Firmware: Taster `D6`, Session-LED `D3`; die danebenstehenden GPIO-Kommentare entsprechen weiterhin der alten Belegung. Bei Verkabelung nach README liegt der Taster damit am als Ausgang verwendeten LED-Pin. Das kann neben Fehlfunktion beim Betätigen den Ausgang gegen GND ziehen. Der bestehende Pin-Test schlägt ebenfalls fehl.

`BOARD_USES_HW_GPIO_NUMBERS` ist aktiv; die Board-Aliasse D3 und D6 werden im installierten Variant-Header korrekt auf GPIO6 beziehungsweise GPIO9 abgebildet. Der konkrete Fehler ist die vertauschte Rollenbelegung. Abhilfe: tatsächliche Verdrahtung feststellen, Firmware, Kommentare und README auf dieselbe Belegung bringen, anschließend Taster und LED am Board prüfen.

**4. P2 – Veraltete Regelzustände werden akzeptiert**

Fundstellen: `src/network/ServerClient.cpp:833`, `src/control/TemperatureController.cpp:23`.

`sequence` wird eingelesen, aber vor Übernahme nicht mit dem letzten akzeptierten Wert verglichen. Die vorgesehenen Sequenzzustandsfelder werden beim Disconnect zurückgesetzt, jedoch nicht zur Ablehnung alter Nachrichten verwendet. Die Dokumentation verspricht diese Ablehnung ausdrücklich.

Die C++-Probe setzt zunächst Sequenz 10 mit deaktivierter Regelung und danach Sequenz 9 mit aktivierter Regelung. Ergebnis: Die simulierte Heizanforderung schaltet ein. Alte oder doppelte Nachrichten können außerdem durch einen neuen Empfangszeitpunkt wieder frisch erscheinen.

Abhilfe: monotone Sequenzprüfung mit eindeutig definierter Semantik für Duplikate, fehlende Sequenz und neue Gateway-Session. Abnahme mit Sequenzen 10 → 9 → 10 → 11 und wechselnder Freigabe.

**5. P2 – Reconnect kann die alte Heizfreigabe wiederverwenden**

Fundstellen: `src/control/TemperatureController.cpp:60`, `src/network/ServerClient.cpp:474`, `src/app/FermentationSensorApplication.cpp:132`.

Beim Verbindungsverlust schaltet der Controller AUS, behält aber `_hasControlState` und den bisherigen Zustand. `ServerClient::disconnect()` löscht nur seine eigene Kopie. Nach erneuter Registrierung kann der noch nicht abgelaufene Zustand deshalb wieder einschalten, ohne einen neuen `TEMPERATURE_CONTROL_STATE` zu empfangen.

In der C++-Probe reproduziert: EIN → disconnected/AUS → connected/EIN, ohne neue Freigabe. Das widerspricht dem dokumentierten Verwerfen bei Trennung.

Abhilfe: Controllerzustand bei jedem Verlust der Verbindung/Registrierung invalidieren und an eine Verbindungs-Generation binden. Abnahme mit kurzem Reconnect innerhalb der 60-sekündigen Gültigkeit und ausbleibender neuer Freigabe.

**6. P1 bei nicht vertrauenswürdigem LAN – Konfiguration ohne Authentisierung beschreibbar**

Fundstellen: `src/network/ConfigHttpServer.cpp:239`, `src/network/WifiSetupPortal.cpp:16`, `src/network/ServerClient.cpp:336`.

Der Konfigurationsserver erlaubt erreichbaren LAN-Clients Schreibzugriffe ohne Zugangsnachweis. Im IDLE-Zustand können unter anderem Konfiguration, Logziel und Sensorzuordnungen geändert werden; die Namensänderung ist auch während RUNNING erlaubt und löst einen Reconnect aus. Die IDLE-Abfrage ist keine Authentisierung. Origin-, Host- und Content-Type-Prüfungen fehlen ebenfalls.

Zusätzlich startet die Einrichtung einen offenen SoftAP; die WLAN-Zugangsdaten werden über unverschlüsseltes HTTP übertragen. Die Gatewayverbindung verwendet `ws://` ohne kryptografischen Identitätsnachweis. Ein Angreifer mit entsprechendem Funk-/Netzzugang kann damit Einrichtung beziehungsweise Steuerung beeinflussen. Eine Geräte-UUID ist kein geheimer Zugangsnachweis.

Abhilfe: pro Gerät abgesicherte Einrichtung, autorisierte Konfigurationszugriffe und authentisierte Gatewayverbindung; Browserzugriffe zusätzlich gegen fremde Origins absichern. Ein isoliertes vertrauenswürdiges Netz reduziert die Exposition, ersetzt aber keine Identitätsprüfung. Kein Angriff gegen ein laufendes Gerät durchgeführt.

**7. P2 – Schwaches WLAN führt regelmäßig zu Trennungen und blockierendem Scan**

Fundstellen: `src/network/NetworkManager.cpp:134`, `:211`, `:251`.

Bei RSSI ≤ −70 dBm wird nach 60 Sekunden eine AP-Auswahl angestoßen. Dabei wird die bestehende Verbindung schon vor Kenntnis eines besseren AP getrennt. Danach läuft `WiFi.scanNetworks(false, true)` synchron. Gibt es nur den bisherigen schwachen AP, wiederholt sich dieser Ablauf nach der Wiederverbindung regelmäßig.

Folgen: vermeidbare Gatewayabbrüche und Messlücken während des Scans. README und ein Kommentar im Gatewaymanager beschreiben dagegen keine beziehungsweise eine asynchrone Scanlogik.

Abhilfe: asynchron scannen, bestehende Verbindung möglichst behalten und erst nach nachgewiesener Verbesserung mit Hysterese/Cooldown wechseln. Abnahme: ein einzelner AP bei dauerhaft −75 dBm darf nicht jede Minute eine absichtliche Trennung verursachen.

**8. P1 – Mehrere verpasste Blasenfenster überschreiben echte Daten mit einem leeren Fenster**

Fundstellen: `src/sensors/BubbleActivityAggregator.cpp:35`, `:104`, `src/network/MeasurementOutbox.cpp:55`.

`update()` kann mehrere Fenster schließen. `completeWindow()` überschreibt jedes Mal denselben `_completedWindow`-Slot. Dauert eine Loop-Unterbrechung über mehrere Fenstergrenzen, wird das erste Fenster mit tatsächlichen Messwerten durch nachfolgende leere Fenster ersetzt. Die Outbox lehnt das verbleibende leere Fenster wegen `pressureSampleCount == 0` ab; die zuerst erfassten Blasen sind verloren.

Reproduktion mit Originalcode: 60-s-Fenster starten, einen Druckwert und eine Blase erfassen, `update(120001)` aufrufen. Ergebnis: Revision 2, Samplezahl 0, Blasenzahl 0. Befund 1 kann solche langen Pausen begünstigen; kurze konfigurierbare Fenster machen das Problem auch bei kürzeren Unterbrechungen sichtbar.

Abhilfe: abgeschlossene nichtleere Fenster vor dem nächsten Abschluss übergeben/puffern; fehlende Beobachtungszeit gesondert kennzeichnen. Abnahme: zwei und mehr übersprungene Grenzen, pausierte Fenster und volle Outbox.

**9. P2 – Veraltete beziehungsweise ungemessene Druckwerte werden als Messwert übertragen**

Fundstellen: `src/app/MeasurementTransport.cpp:91`, `src/app/SensorSessionCoordinator.cpp:120`, `src/sensors/PressureSensor.cpp:96`, `src/network/ServerClient.cpp:1020`.

Die Entscheidung, `pressurePa` mitzusenden, basiert auf `isAvailable()`. Dieses Flag bedeutet nur, dass die Initialisierung erfolgreich war. Nach einem Lesefehler bleibt der letzte Druckwert erhalten; vor der ersten Messung beziehungsweise nach Stop kann auch der initialisierte Wert 0 übertragen werden. Der Versand setzt weder einen gültigen letzten Read noch ein Höchstalter voraus.

Sondertemperaturaufträge funktionieren in IDLE und PAUSED, während Druck nur in RUNNING gemessen wird. Damit ist dieser Pfad regulär erreichbar. Die gemeinsame Altersangabe des Temperaturpakets macht das Alter des angehängten Druckwerts nicht sichtbar.

Abhilfe: Druckwert nur bei gültiger, hinreichend frischer Druckmessung mitsenden oder mit eigenem Zeitstempel/Gültigkeitsstatus versehen. Abnahme: erster Auftrag in IDLE, Pause nach einer Messung, I2C-Lesefehler und Stop.

**10. P2 – JSON-Parser verletzt die Semantik des Protokolls**

Fundstellen: `src/network/ServerClient.cpp:897`, `:950`, `:1103`, `src/network/ConfigHttpServer.cpp:17`.

`parseMessageType()` verlangt `type` als erstes Feld. Der ACK-Parser verlangt exakt die Reihenfolge `type`, `sequence`. Ein semantisch gleichwertiges `{"sequence":123,"type":"MEASUREMENT_ACK"}` wird daher verworfen, und die Outbox wiederholt weiter. Falls das Gateway die Reihenfolge garantiert, bleibt das eine verdeckte Protokollkopplung.

In der anderen Richtung akzeptieren Teilparser ungültige Werte: `readBool()` prüft nur das Präfix `true`/`false`; der Temperatursteuerparser akzeptiert ebenfalls Präfixe und prüft nicht das gesamte JSON-Dokument. Ein Komma nach `type` reicht für die Typprüfung, ohne den Rest syntaktisch zu validieren. Schlüssel werden teils ohne Beachtung ihrer Objektebene gesucht.

Abhilfe: begrenzten echten JSON-Parser verwenden, Dokument und Typen vollständig validieren, Feldreihenfolge freigeben, doppelte Felder eindeutig behandeln. Abnahme: vertauschte Feldreihenfolge, abgeschnittene Dokumente, doppelte Schlüssel, verschachtelte Schlüssel und `trueXYZ`.

**11. P2 – Gatewaywechsel bei REGISTER_ACK umgeht das Session-Reset**

Fundstellen: `src/network/ServerClient.cpp:780`, `src/app/SensorSessionCoordinator.cpp:258`.

Eine explizite `ASSIGN_MEASUREMENT`-Nachricht setzt Session, Outbox und Detektor zurück. Die optionale `beerId` in `REGISTER_SENSOR_ACK` wird dagegen direkt übernommen. Ändert sich die Zuordnung während einer Offlinephase, bleiben damit die laufende Session und gepufferte Messwerte der alten Zuordnung erhalten. Die Messpakete enthalten keine eigene Sud-ID.

Die fehlende lokale Rücksetzung ist im Code nachgewiesen. Ob das Gateway alte Messwerte tatsächlich dem neuen Sud zuordnet, hängt von seiner Implementierung ab; dessen Quellcode ist nicht Teil dieses Audits.

Abhilfe: Zuordnungsänderungen aus Registrierung und expliziter Zuweisung über denselben Übergang abwickeln oder Messwerte dauerhaft mit ihrer ursprünglichen Zuordnung korrelieren. Abnahme gegen das reale Gateway: Sud A offline puffern, Zuordnung auf B ändern, erneut registrieren.

**12. P2 – Die Testsuite liefert derzeit keine belastbare Regressionsfreigabe**

Fundstellen: `tests/test_network_architecture.py`, `tests/test_storage_maintenance.py`, `tests/test_temperature_controller.py`, `src/network/MeasurementSequenceAllocator.cpp:2`.

Viele Tests suchen alte Funktionsnamen und Implementierungsfragmente in `src/main.cpp`, obwohl der Ablauf inzwischen unter `src/app/` liegt. Daraus entstehen zahlreiche `ValueError`-/`IndexError`-Abbrüche und String-Assertions. Zusätzlich zieht der Sequenzallocator `SerialLogger.h` außerhalb des `ARDUINO`-Guards herein; der Hosttest scheitert an fehlendem `Arduino.h`. Die Session-Teststubs bilden die neue Print-/Stream-Abhängigkeit ebenfalls nicht ab.

Die vier bestehenden Controller-Tests prüfen überwiegend das Vorhandensein von Quelltextfragmenten und bleiben trotz der in Befunden 4 und 5 reproduzierten Verhaltensfehler grün. Die fehlgeschlagenen Pin- und Immediate-Cancellation-Prüfungen sollten dagegen fachlich geprüft und nicht bloß an den aktuellen Text angepasst werden.

Abhilfe: Testpfade aktualisieren, Host-Abhängigkeiten sauber trennen und Ablaufprüfungen mit kontrollierter Uhr, Aktor- und Transport-Doubles ergänzen. Build und vollständige Testsuite in CI verbindlich ausführen. Die 29 gemeldeten Probleme sind ausdrücklich nicht 29 bestätigte Firmware-Laufzeitfehler.

**13. P2 – Nicht festgelegte Abhängigkeitsversionen verhindern reproduzierbare Builds**

Fundstelle: `platformio.ini:2`, `:15`.

Weder Plattform noch die drei Bibliotheken sind auf konkrete Versionen festgelegt. Eine frische Installation kann damit andere Implementierungen erhalten; gerade der Timeout-Vertrag und das WebSocket-Verhalten sind hier relevant. Der erfolgreiche lokale Build validiert nur die oben protokollierten Versionen. Daraus folgt keine Aussage über bekannte Sicherheitslücken; ein CVE-/Lieferkettenaudit wurde nicht durchgeführt.

Abhilfe: geprüfte Versionen festlegen und Aktualisierungen als explizite, getestete Änderungen behandeln. Abnahme: sauberer Build mit denselben Versionen in einer unabhängigen Umgebung.

**Weitere konkrete Beobachtungen mit niedrigerer Priorität beziehungsweise zusätzlichem Prüfbedarf**

- `SensorConfig::validate()` erlaubt Fenster von 1 bis 3.600.000 ms, während `MeasurementOutbox.cpp:62` auf ganze Sekunden abrundet. Ein zulässiges 500-ms-Fenster wird als `windowSeconds:0` übertragen. Untergrenze/Granularität und Übertragungsvertrag müssen zusammenpassen.
- `SensorConfig.cpp:55` verwendet `strlen(remoteLoggingUrl)` auch für aus binären NVS-Records geladene Daten. Eine fehlende Nullterminierung wird nicht vor dem Stringzugriff ausgeschlossen. Begrenzte Längenprüfung direkt am Record vorsehen; ein korruptes Record wurde hier nicht eingespeist.
- `GatewayDiscovery.cpp:148` ersetzt `_instance`, ohne bereits gelernte Host-/TXT-/Adressdaten zurückzusetzen. Bei mehreren Dienstinstanzen oder einem Wechsel innerhalb der Discovery können Daten unterschiedlicher Instanzen vermischt werden. Recordzustand pro Instanz halten; Paketfolgen mit zwei Gateways testen.
- `RemoteLogger.cpp:225` entfernt Einträge vor erfolgreichem Versand und wertet die HTTP-Antwort nicht aus. Fehlerantworten und Transportfehler führen zu stillem Logverlust. Eine begrenzte Retrystrategie und Verlustzähler wären für die Diagnose hilfreich.
- `PressureSensor::begin()` initialisiert einmalig; nach fehlgeschlagenem Start kehrt `update()` dauerhaft zurück. Anders als bei Temperatursensoren gibt es keinen erneuten Initialisierungsversuch. Hotplug beziehungsweise verzögerte Sensorversorgung benötigen einen Recoverypfad.
- `StorageMaintenance.cpp:170` löscht vor dem Wiederherstellen den gesamten Namespace. Der Code warnt selbst vor Stromverlust; die Operation ist nicht transaktional. Besonders relevant ist ein Ausfall nach Wiederherstellung der Geräte-ID, aber vor der Sequenzreservierung: dieselbe ID kann später erneut mit dem initialen Sequenzbereich starten. Diesen Wartungspfad gesondert mit Stromunterbrechung prüfen beziehungsweise ohne vollständiges Löschen gestalten.
- HTTP-Header werden in beiden Servern bezüglich `Content-Length` case-sensitiv erkannt. Gültige kleingeschriebene Header können deshalb fehlschlagen. Die Antwortschreibvorgänge sind zudem synchron; das Lesebudget allein begrenzt die Loop-Latenz nicht.
- README enthält zwei widersprüchliche Beschreibungen der Temperaturanforderung (nur RUNNING/mit Sud versus unabhängig vom Zustand/ohne Sud). Pinbelegung und WLAN-Scanbeschreibung sind ebenfalls überholt.

**Positive Befunde**

Die Trennung von Session, Transport, Outbox und Sensorlogik erleichtert gezielte Korrekturen. Die Outbox hat feste Kapazität und explizite Überlaufdiagnose. Sequenzblöcke werden vor Verwendung persistent reserviert; ungültiger Sequenzspeicher verhindert die Ausgabe. Die Konfigurationsübernahme erfolgt erst nach Speicherverifikation. Für Konfigurationsrequests existieren Größen- und Lesebudgets. Der Controller startet mit AUS und prüft Temperatur-/Steuerzustandsalter sowie Gatewaystatus. Diese Mechanismen sind sinnvoll, auch wenn die beschriebenen Lücken ihre Wirksamkeit teilweise einschränken.

**Reproduktion der zusätzlichen C++-Prüfung**

Im Projektverzeichnis ausführen; die Arduino-Uhr wird nur für diesen Hosttest ersetzt:

```bash
mkdir -p /tmp/fermentation-audit
printf '#pragma once\nunsigned long millis();\n' > /tmp/fermentation-audit/Arduino.h
g++ -std=c++17 -I/tmp/fermentation-audit -Iinclude \
  docs/audit-2026-12-12/probe.cpp \
  src/control/TemperatureController.cpp src/config/SensorConfig.cpp \
  src/sensors/BubbleActivityAggregator.cpp \
  -o /tmp/fermentation-audit/probe
/tmp/fermentation-audit/probe
```

Beobachtete Ausgabe:

```text
sequence=10 disabled: 0
older sequence=9 enabled: 1
disconnected: 0
reconnected without new state: 1
after missed windows: revision=2 samples=0 bubbles=0
```

**Empfohlene Bearbeitungsfolge und verbleibende Validierung**

Zuerst Timeout, Temperaturscheduler, Pinvertrag und Fensterverlust korrigieren. Parallel dazu die Testsuite wieder ausführbar machen und für jeden korrigierten Fehler einen Verhaltenstest ergänzen. Anschließend Regelzustandslebenszyklus, Druckgültigkeit und Zuordnungswechsel vereinheitlichen. Vor Betrieb außerhalb eines vertrauenswürdigen isolierten Netzes die Zugangssicherung umsetzen. Danach Parser und Abhängigkeitsversionen stabilisieren.

Für eine belastbare Einsatzfreigabe fehlen reale Messungen von Loop-Latenz und Heap unter Netzwerkausfällen, Tests mit dem tatsächlichen Gateway, Sensorabziehen/-wiederanstecken, USB-/Pinprüfung und NVS-Power-Cycles. Den Dauerlauf auch über einen simulierten `millis()`-Überlauf hinweg prüfen. Die erfolgreiche Kompilierung und die hier ausgeführten Hostproben ersetzen diese Nachweise nicht.
