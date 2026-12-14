# Analyse der sporadischen DS18B20-Ausfälle

Stand: 14.12.2026. Ausschließlich Analyse; keine Implementierung.

## Ergebnis für den konkret beschriebenen Aufbau

Nach ergänzender Nutzerangabe sind **beide Sensoren dreipolig angeschlossen, die Kabellänge beträgt etwa 1 m und ausschließlich der Bierfühler fällt aus**. Damit stehen der Bierfühler selbst, sein Anschluss-/Leitungszweig, seine tatsächliche Versorgung und die Zuordnung seiner ROM-Adresse im Vordergrund der Hardwarediagnose. Keiner dieser Hardwarefehler ist bisher nachgewiesen.

**Die Meldung `SENSOR_NOT_FOUND` beweist kein physisches Abziehen.** Der aktuelle Code führt vor jedem Lesen wiederholte ROM-Suchen aus. Bereits ein einzelner fehlgeschlagener Suchzugriff kann einen vorhandenen Sensor als nicht gefunden einstufen. Eine temporäre Probe reproduziert genau dieses Verhalten. Zusätzlich vermischt die Diagnose Fehlerzustände und setzt ihre Historie bei jeder Recovery zurück.

Nachgewiesen sind außerdem eine möglicherweise zu kurze Konvertierungswartezeit nach Auflösungsfehlern und das Löschen einer gültigen Teilmessung vor einer angeforderten Antwort. Die Statusseite greift während laufender Konvertierung auf den Bus zu. **Bei der angegebenen dreipoligen Versorgung ist der daraus abgeleitete Parasite-Power-Konflikt keine vorrangige Erklärung**; er wäre bei tatsächlich fehlender VDD-Versorgung oder parasitärem Betrieb erneut zu bewerten.

Ein allgemeiner dauerhafter Softwarestillstand der Konvertierung wurde nicht gefunden. In Host-Proben erholen sich vorübergehend fehlende Sensoren beim Start und während des Betriebs ohne MCU-Neustart. Dauerhaft falsche Zuordnungen sind ein anderer Fehlerfall.

## Basis, Arbeitsstand und Untersuchungsmethode

- Lokaler Hauptbranch: **`main`**, kein lokaler `master`.
- Vollständiger Basis-Commit: **`7487d679ef4d5e8b22f9a11426f6565e807c39dd`**.
- Aktuelle schreibgeschützte Remote-Abfrage: `origin/HEAD → refs/heads/main`, derselbe vollständige Commit; kein Remote-`master`.
- Analysiert wurde der **aktuelle Arbeitsbaum einschließlich der abgeschlossenen, noch nicht committeten WLAN-Fixes**, nicht ausschließlich der Inhalt des Basis-Commits. Bereits vorgemerkte und nicht vorgemerkte Änderungen wurden erhalten.
- Fünf spezialisierte Subagents untersuchten Treiber/Protokoll, Zustandsmaschine/Recovery, ESP32-Timing, Bibliotheken/Hardware sowie Tests und unabhängige Gegenprüfung. Der Hauptagent führte die Befunde zusammen und berücksichtigte die nachgereichte Hardwareangabe.
- Produktive Dateien, bestehende Tests, Bibliotheken und historische Berichte wurden nicht geändert. Neue Dateien dieser Analyse: dieser Bericht sowie temporäre Proben/Logs unter `/tmp/temperature-analysis/`. Keine Installation, kein Framework-Update, kein Firmware-Build oder Upload, kein Commit/Push.

Der vollständige Git-Status zu Untersuchungsbeginn steht am Ende dieses Berichts. Arbeitsbaum- und Index-Diffs wurden zur Erhaltungskontrolle unter `/tmp/temperature-analysis/` gesichert.

## Tatsächlich verwendete Versionen und Pins

| Bestandteil | Lokal geprüfter Stand |
| --- | --- |
| Plattform | `platformio/espressif32@7.1.2` |
| Framework-Artefakt | `4.20017.260907+sha.dcc1105b` |
| Arduino-ESP32 / ESP-IDF | **2.0.17 / 4.4.7** |
| DallasTemperature | Paketmetadaten `.piopm` und `library.json`: **4.0.6**; Header und `library.properties`: **4.0.5** |
| OneWire | **2.3.8** |
| ArduinoHttpClient | **0.6.1** |
| Temperaturbus | **ein gemeinsamer OneWire-Bus für beide Rollen**, D2 = GPIO5 |

`scripts/check_build_versions.py` bestätigt die installierten Paketversionen. Die Dallas-Versionsangaben sind intern inkonsistent; sämtliche Befunde beziehen sich auf den tatsächlich gelesenen lokalen Code. Eine Versionszeichenfolge allein identifiziert dieses Verhalten daher nicht zuverlässig. Die tatsächlich geflashte Gerätefirmware wurde nicht ausgelesen; die neu ergänzte Buildanzeige kann später beim Abgleich helfen.

Bibliothekspfade im Bericht: `DallasTemperature.cpp/.h` unter `.pio/libdeps/nanoesp32/DallasTemperature/`, `OneWire.cpp` und `util/OneWire_direct_gpio.h` unter `.pio/libdeps/nanoesp32/OneWire/`. Core-Pfade sind relativ zu `/home/boris/.platformio/packages/framework-arduinoespressif32/`.

`platformio.ini:25` aktiviert `BOARD_USES_HW_GPIO_NUMBERS`; `include/config/Config.h:27` verwendet D2. Die installierte Variante `variants/arduino_nano_nora/pins_arduino.h:46–56` ergibt GPIO5. **Keine Kollision des Temperaturpins mit Button, LEDs oder I²C festgestellt.** Nebenbefund: Kommentare in `Config.h:28,31` vertauschen die GPIO-Zuordnung von D6/D3; real sind Button D6/GPIO9 und Session-LED D3/GPIO6. Dieser Dokumentationsfehler betrifft nicht GPIO5.

## Priorisierte Befunde

| ID | Priorität | Befund | Beweis und Relevanz für ausschließlich Beer |
| --- | --- | --- | --- |
| T1 | P1 zur Ursachenklärung | Fehlgeschlagene ROM-Suche erscheint als nicht gefundener Sensor | Nachgewiesen und im Host reproduziert; passt unmittelbar zum Symptom |
| T2 | P1 Messwertintegrität | Fehlerhafte Auflösungsbestimmung kann 94 statt 750 ms Wartezeit ergeben | Nachgewiesen; stabiler Ambient mit bestätigten 12 Bit verhindert diesen konkreten Fall |
| T3 | P2, bei Parasite Power P1 | Statusseite sucht auf dem Bus während laufender Konvertierung | Buszugriff nachgewiesen; parasitäre Ausfallwirkung beim angegebenen Aufbau nicht belegt |
| T4 | P2 | Recovery löscht gültigen Teilwert vor On-Demand-Antwort | Reproduziert; erklärt Verlust des gesunden Ambient-Werts bei Beer-Ausfall, nicht dessen elektrische Ursache |
| T5 | P2 | Unzureichend validierte oder doppelte gespeicherte ROMs blockieren Zuordnung dauerhaft | Nachgewiesen; tatsächlich fehlerhafte gespeicherte Beer-ID offen |
| T6 | P2 | Diagnosegrund, Recovery-Übergänge und Readiness sind nicht eindeutig | Nachgewiesen; kann das beobachtete Fehlerbild verfälschen |
| T7 | P2 | Synchrone Bus-/Netzwerkoperationen verzögern Messung und Recovery | Nachgewiesene Wartepfade; Ursache elektrischer Nichterkennung nicht bewiesen |

P1 bezeichnet hier hohe Bedeutung für Ursachenklärung oder korrekte Messwerte, keinen nachgewiesenen gefährlichen Gerätezustand.

### T1 – Wiederholte ROM-Suche statt direkten Lesens der bekannten Adresse

`TemperatureSensor::begin()` initialisiert DallasTemperature, lädt die beiden gespeicherten IDs und zählt/geht die erkannten Geräte durch (`src/sensors/TemperatureSensor.cpp:22–119`). Bei jeder Messung wird erneut über `getDeviceCount()` und `getAddress(index)` iteriert, bevor `getTempC(address)` aufgerufen wird (`:185–247`). Auch die Auflösungsbestimmung und Connected-Getter suchen erneut (`:305–325,419–455`).

Im tatsächlichen Dallas-Code ist die Gerätezahl ein **Cache des letzten `begin()`**, während jeder `getAddress()`-Aufruf die elektrische ROM-Suche neu startet (`DallasTemperature.cpp:144–162`). Die Anwendung kombiniert somit eine alte Anzahl mit mehreren neuen, voneinander unabhängigen Suchvorgängen. Ein transienter Suchfehler verwirft den Index; die gespeicherte Beer-ROM wird nicht alternativ direkt angesprochen. `beerSensorFound` bleibt false, obwohl ein Scratchpad-Lesen an der bekannten Adresse möglicherweise funktionieren würde.

**Reproduktion:** Beide Sensoren bleiben im Testmodell physisch anwesend; genau ein Beer-`getAddress()` liefert false. Ergebnis: `SENSOR_NOT_FOUND`; der nächste erfolgreiche Zyklus erholt sich. Probe `transient-search`.

Zusätzlicher Bibliotheksrandfall: `begin()` zählt nur CRC-gültige ROMs (`DallasTemperature.cpp:96–98`), `getAddress()` erhöht die Suchposition auch bei CRC-ungültigen ROMs (`:150–154`). Suchfolge „erste ROM ungültig, zweite gültig“ kann deshalb einen Zähler von 1 ergeben, obwohl `getAddress(0)` keinen gültigen Eintrag liefert. Dieser Pfad ist im Quellcode belegt, nicht elektrisch auf diesem Gerät reproduziert.

**Verbesserung:** Bekannte Rollen direkt über ihre validierten ROMs lesen; Discovery getrennt als konsistente Momentaufnahme durchführen. `ROM_SEARCH_FAILED`, fehlender Presence-Puls und ungültiger Scratchpad müssen getrennte Diagnosen sein. Wiederholung eines einzelnen fehlgeschlagenen Lesevorgangs begrenzen und zeitlich planen, statt sofort die komplette Zuordnung/Discovery als fehlerhaft zu behandeln.

### T2 – Unbekannte Auflösung wird zu einer zu kurzen Wartezeit

`getConversionTimeMs()` beginnt mit `highestResolution=9` und überspringt fehlgeschlagene Suchzugriffe (`TemperatureSensor.cpp:305–325`). Die installierte Dallas-Funktion liefert bei fehlgeschlagenem Scratchpad-Lesen 0 (`DallasTemperature.cpp:379–395`). Ohne erfolgreich erkannten höher auflösenden Sensor folgt daher eine Wartezeit von 94 ms (`TemperatureSensor.cpp:327–338`). Anschließend startet der Broadcast-Convert-T-Befehl, und nach dieser Zeit wird gelesen (`:163–176,215–216`).

Die korrekten maximalen Konvertierungszeiten sind abhängig von der Auflösung rund 94/188/375/750 ms für 9/10/11/12 Bit. [DS18B20-Datenblatt, S. 3](https://www.analog.com/media/en/technical-documentation/data-sheets/ds18b20.pdf)

**Reproduktion:** Physisch 12-Bit-Sensoren, temporär fehlerhafte Auflösungsabfragen, anschließend wieder funktionierende Buskommunikation. Die Probe `early-read` erfasst Lesezugriffe nach 94 ms. Ein CRC-gültiger alter Scratchpadwert kann dann als aktuelle Messung erscheinen. Der Beer-Zeitstempel wird beim Lesen auf jetzt gesetzt (`:239`), ohne Nachweis einer neuen abgeschlossenen Konvertierung.

**Einordnung des Nutzerfalls:** Wenn Ambient zuverlässig mit 12 Bit erkannt wird, bleibt das Maximum 12 und die Wartezeit 750 ms, selbst wenn Beer seine Auflösung nicht liefert. Nur Beer-Ausfall plus bestätigte Ambient-12-Bit-Auflösung wird durch diesen Fehler allein nicht erklärt. Relevant wird er bei niedrigerer Ambient-Auflösung, zusätzlich fehlgeschlagener Ambient-Abfrage oder geänderter Busbelegung.

**Verbesserung:** Bei unbekannter/fehlerhafter Auflösung konservativ 750 ms verwenden oder bestätigte Auflösung pro ROM speichern. Die Fehlerbedingung loggen. Keine neue blockierende Warteschleife erforderlich.

### T3 – Die Statusseite ist kein passiver Beobachter

GET `/api/status` ruft beide Connected-Getter und die Geräteliste ab (`src/network/ConfigHttpServer.cpp:177–178,190–193`). Diese führen echte ROM-Suchen aus, ohne `_conversionInProgress` zu beachten (`TemperatureSensor.cpp:419–455`). Die HTML-Seite pollt alle fünf Sekunden (`src/network/ConfigPage.h:20`). Die HTTP-Verarbeitung liegt vor dem nächsten Temperaturupdate (`src/app/FermentationSensorApplication.cpp:150–153`).

Die Probe `status-during-conversion` bestätigt `getAddress()`-Aufrufe mitten in der laufenden Konvertierung. Das ist eine Buszugriffskollision über mehrere Loop-Durchläufe, **kein nachgewiesener paralleler Threadzugriff**. Die Guards von `refresh()` und Zuordnungsreset verhindern diese GET-Zugriffe nicht.

Bei Parasite Power schreibt Dallas Convert-T mit Power-Flag (`DallasTemperature.cpp:464–473`); OneWire hält GPIO HIGH (`OneWire.cpp:266–277`). Eine ROM-Suche beginnt dagegen mit Freigabe und Reset-LOW (`OneWire.cpp:179–205`). Der Hersteller fordert bei parasitärer Konvertierung durchgehend starken Pull-up und keine weitere Busaktivität. [DS18B20-Datenblatt, S. 7 und 12](https://www.analog.com/media/en/technical-documentation/data-sheets/ds18b20.pdf)

**Für die gemeldete dreipolige Verdrahtung:** Daraus folgt kein allgemeiner Konvertierungsabbruch. Die separate VDD-Leitung muss am Bierfühler tatsächlich intakt sein; das ist noch nicht gemessen. Status offen/geschlossen bleibt ein nützlicher Vergleich, aber ein parasitärer Ausfall darf hier nicht als feststehende Ursache dargestellt werden.

**Verbesserung:** Status aus gecachten Erkennungs-/Messdaten erzeugen; aktive Busdiagnose nur in definierten freien Phasen. Alle Zugriffe auf denselben Bus müssen denselben Konvertierungszustand beachten.

### T4 – Gesunder Teilwert geht vor der Antwort verloren

Der Coordinator beendet die Messung, publiziert Diagnosen und führt dann Recovery aus (`src/app/SensorSessionCoordinator.cpp:137–141`). Bei nicht bereiten Sensoren und fälliger Wiedererkennung ruft er `refresh()` (`:73–98`). Dieses löscht beide Messwert-Gültigkeitsflags (`TemperatureSensor.cpp:517–520`). Erst danach werden die Flags für die angeforderte Teilantwort gelesen (`Coordinator.cpp:149–158`).

**Reproduktion:** Beer-Lesefehler, gültiger Ambient-Wert, On-Demand-Abschluss genau bei fälliger Recovery. Probe `partial-recovery-erasure`: statt der vorgesehenen Ambient-Teilantwort entsteht `TEMPERATURE_READ_FAILED`. Dies verstärkt die sichtbaren Folgen eines isolierten Beer-Ausfalls.

**Verbesserung:** Ergebnis vor jeder Recovery in einen unveränderlichen Datensatz übernehmen und daraus antworten. Discovery-Gültigkeit, Konvertierungszustand und Gültigkeit des abgeschlossenen Messwerts trennen.

### T5 – ROM-Zuordnung und Gültigkeit

Live-ROM-Adressen werden von Dallas auf CRC geprüft (`DallasTemperature.cpp:140–157`). Dagegen prüft `TemperatureSensorId::isValid()` nur, ob irgendein Byte ungleich null ist (`include/sensors/TemperatureSensorId.h:11–19`). Persistierte IDs werden ohne Familien-/CRC-/Eindeutigkeitsprüfung übernommen (`src/storage/TemperatureSensorStore.cpp:58–88,92–151,249–261`).

- Eine falsche, aber nichtnullige Beer-ID wird bei Recovery nicht ersetzt, weil die Lernpfade nur noch ungültige Rollen belegen (`TemperatureSensor.cpp:70,100,477,507`).
- Identische Ambient-/Beer-IDs werden ausschließlich als Ambient ausgewertet; Beer erreicht den `else if`-Zweig nicht (`:219–240`).
- `getDeviceCount()` zählt auch andere CRC-gültige OneWire-Geräte; `getAddress()` verlangt keine DS18B20-Familie. Ein fremdes Gerät kann deshalb in den Lernpfad geraten.
- Ohne gespeicherte Zuordnung und mit zwei gleichzeitig vorhandenen Sensoren wird bewusst keiner als Ambient gelernt. Wiederholte Recovery ändert daran nichts. Das ist konservative Inbetriebnahmepolicy, kein sporadischer Busfehler. Sichtbarkeit nur eines Sensors während eines Kontaktfehlers kann aber eine unerwünschte erstmalige Rolle festschreiben.

Die Proben `bad-id`, `duplicate-id` und `blank-two` bestätigen diese Anwendungszustände. Eine NVS-Korruption auf dem Gerät ist damit **nicht** nachgewiesen. Eine unverändert falsche ID erklärt längere Nichterkennung, jedoch keine echte erfolgreiche Wiederkehr desselben anderen Sensors ohne zusätzliche Veränderung.

**Verbesserung:** CRC, Familie und unterschiedliche Rollen-ROMs prüfen; ungültige Zuordnung ausdrücklich anzeigen. Ersatzsensoren nicht stillschweigend anhand der Suchreihenfolge neu zuweisen. Einlernvorgang dokumentieren beziehungsweise explizite Rollenauswahl vorsehen.

### T6 – Fehlerdiagnose, Readiness und alte Werte

`SENSOR_NOT_FOUND` bedeutet im aktuellen Code „bei diesem Durchlauf kein passender ROM-Treffer“. `INVALID_MEASUREMENT` bedeutet „ROM-Treffer vorhanden, Temperatur ungültig“ (`TemperatureSensor.cpp:574–601`). Die Ursache darunter bleibt verborgen.

Solange der boolesche Fehlerzustand gleich bleibt, wird ein geänderter Fehlergrund nicht übernommen (`:597`). Die Probe `diagnostic-reason` bestätigt, dass ein Wechsel von Lesefehler zu fehlendem ROM-Treffer beim alten Fehlertext bleibt. Jede Recovery setzt außerdem die Diagnosehistorie zurück (`:521–528`), sodass der nächste weiterhin bestehende Fehler erneut wie ein erstmaliger Fehler erscheint. Der Coordinator sendet Fehler, bestätigt eine erfolgreiche Wiederkehr aber ohne explizites Recovery-Log (`SensorSessionCoordinator.cpp:303–331`).

Nach erfolgreicher automatischer Messung prüft die Readiness-Abfrage nur den bisherigen Erfolg (`TemperatureSensor.cpp:342–349`). Ein Ausfall wird normalerweise erst mit der nächsten 60-s-Messung erkannt, nicht durch einen unabhängigen elektrischen Test jede Sekunde. On-Demand-Ergebnisse aktualisieren den aggregierten Automatik-Readiness-Cache nicht (`:263–266`); individuelle Fehler können daher bereits vorliegen, während dieser Cache noch erfolgreich ist.

Letzte Zahlenwerte bleiben nach Fehlern gespeichert; Gültigkeitsflags werden separat gelöscht (`:202–203`). HTTP zeigt nur gültige Werte, aber kein Messwertalter. Beer hat einen Erfolgszeitstempel, Ambient nicht. Die Temperaturregelung prüft zusätzlich die Beer-Gültigkeit und das konfigurierte Höchstalter (`src/control/TemperatureController.cpp:118–130`, Default 180000 ms in `include/config/SensorConfig.h:28`). Diese Altersprüfung schützt nicht davor, dass ein alter Scratchpadwert durch T2 mit neuem Zeitstempel übernommen wird.

**Verbesserung:** Pro ROM Presence, Such-/ROM-CRC, Scratchpad-CRC, Auflösung, Konvertierungsbeginn/-ende, Alter, letzter Erfolg und Fehlerzähler getrennt erfassen. Grundänderungen und `RECOVERED` protokollieren; Discovery darf den Fehlerverlauf nicht löschen. Bei einer späteren Diagnose RAW-Fehlerursachen vor Umwandlung in Celsius erhalten.

## CRC, −127 °C und 85 °C im konkret installierten Dallas-Code

- Scratchpad-Lesen prüft Presence/Reset, neun Bytes, nicht vollständig Null und CRC (`DallasTemperature.cpp:173–175,206–218`). Es fehlt also **nicht grundsätzlich eine CRC-Prüfung**.
- `getTempC()` verwendet standardmäßig keine Wiederholung (`DallasTemperature.h:113–114`, `.cpp:283–297`). Ein einzelner Kommunikationsfehler invalidiert unmittelbar diese Messung.
- Der installierte Code erkennt das typische DS18B20-Power-on-Muster sowie ein Unterversorgungsmuster (`DallasTemperature.cpp:561–566`). `rawToCelsius()` vereinheitlicht diese RAW-Fehler auf −127 (`:406–409`). Die Anwendung verwirft −127 und nichtfinite Werte korrekt (`TemperatureSensor.cpp:221–234`).
- Deshalb wäre „85 °C wird immer ungeprüft akzeptiert“ falsch. Ein abweichendes CRC-gültiges 85-°C-Muster kann regulär zurückgegeben werden; auch echte 85 °C sind möglich. Eine pauschale Sperre dieses Zahlenwerts wäre keine saubere Diagnose.
- `requestTemperatures()` ignoriert intern den Reset-Rückgabewert und setzt sein Resultat zunächst true (`DallasTemperature.cpp:464–476`). Die Anwendung erhält damit keinen verlässlichen Beweis, dass alle Sensoren Convert-T empfangen haben. Ein anschließend CRC-gültiges altes Scratchpad ist kein Konvertierungsabschlussnachweis.

Die [Releasebeschreibung zu DallasTemperature 4.0.6](https://github.com/milesburton/Arduino-Temperature-Control-Library/releases/tag/v4.0.6) nennt die Power-on-/Unterversorgungserkennung. Für das tatsächliche Rückgabeverhalten ist der oben geprüfte lokale Code maßgeblich.

## Recovery: vorhandene Funktion und Grenzen

Die Konvertierung ist asynchron: Start in einem Update, Ergebnis nach Mindestfrist in einem späteren Update. `setWaitForConversion(false)` bleibt auch nach `refresh()` wirksam; Dallas-`begin()` setzt es nicht zurück. Die Frist beginnt nach dem tatsächlichen Convert-T-Aufruf (`TemperatureSensor.cpp:163–176`). Eine verspätete Hauptschleife bewirkt deshalb allein kein zu frühes Lesen.

Die Recovery prüft außerhalb laufender Konvertierung höchstens jede Sekunde Readiness und führt bei Fehlern höchstens alle fünf Sekunden eine Rediscovery aus (`SensorSessionCoordinator.cpp:73–98`, Konstanten in `include/config/Config.h:82–83`). `refresh()` initialisiert Dallas erneut und fordert danach eine sofortige Messung an (`TemperatureSensor.cpp:468–531`).

Asynchron ist die Konvertierungswartezeit, nicht die gesamte Wiedererkennung: Das installierte Dallas-`begin()` führt bis zu drei Initialisierungsversuche mit jeweils `delay(50)` aus (`DallasTemperature.cpp:86–116`, Header `:59–60`). Jeder Recovery-Scan kostet daher mindestens 50 ms, bei leerem Bus mindestens 150 ms, zuzüglich Such- und Scratchpadzugriffen. `refresh()` initialisiert die Dallas-Erkennung erneut, ruft aber nicht explizit `OneWire::begin(_pin)` auf und schaltet die Sensorversorgung nicht aus/ein. Ein dauerhaft elektrisch gestörter Bus wird dadurch nicht zwangsläufig repariert.

Die Proben `loss-return`, `single-read-error-return` und `absent-at-boot` bestätigen Wiederaufnahme ohne Neustart. Im letzten Szenario fehlen beide bereits zugeordneten Sensoren 30 Sekunden und werden nach Wiederkehr innerhalb weiterer acht Sekunden wieder bereit. Das ist eine Hostbeobachtung, keine garantierte Hardware-Recovery-Zeit. Keine dauerhafte Konvertierungsflagsperre nachgewiesen, solange Zeit und `update()` fortschreiten.

Bei Ausfall nur eines Sensors unterdrückt `valid = ambientReceived && beerReceived` den regulären Versand des Wertepaares (`TemperatureSensor.cpp:262`, Coordinator `:105–106`). Der gesunde Einzelwert wird separat gespeichert. On-Demand soll Teilwerte senden, kollidiert aber mit T4.

## ESP32-S3, Timing und andere Komponenten

Die vorhandene OneWire-Implementierung schützt ESP32-Bitslots durch `portENTER_CRITICAL`/`portEXIT_CRITICAL` und IRAM-Funktionen (`OneWire.cpp:151–156,213–255`). Lesen und wesentliche Schreibphasen sind geschützt. Die 480-µs-Reset-LOW-Phase liegt jedoch außerhalb der kritischen Sektion (`:179–205`) und kann durch Scheduling verlängert werden. Der lokale Mux ist kein globaler Busmutex. Im aktuellen Programm wurde aber kein zweiter OneWire-Task gefunden; daher kein nachgewiesener Multitask-Datenrace.

Die dokumentierte Reset-Verlängerung ist bei Parasite Power besonders relevant: überlange LOW-Phasen können einen Power-on-Reset verursachen. [DS18B20-Datenblatt, S. 3, Note 13](https://www.analog.com/media/en/technical-documentation/data-sheets/ds18b20.pdf) Für den angegebenen dreipoligen Aufbau ist dies keine belegte Ursache. GPIO-/Presence-Pulsbreiten müssen am Gerät gemessen werden.

| Komponente | Aktueller Befund und Bedeutung |
| --- | --- |
| NetworkManager / ScanSession | Native WLAN-Scans asynchron (`src/network/WifiScanSession.cpp:170`), Auswahl höchstens acht Einträge pro Update (`src/network/NetworkManager.cpp:100–109`). Der historische blockierende WLAN-Scan ist nicht mehr vorhanden. |
| Scan-Recovery | Seltene Wiederherstellung verlorener Arduino-Brückenereignisse ruft die Core-Ergebnisübernahme im Hauptloop auf (`WifiScanSession.cpp:182–185`); Allokation/Kopie abhängig von Trefferzahl. Keine OneWire-Zugriffe. |
| GatewayConnectionManager / ServerClient | WebSocket-Aufbau bleibt synchron (`src/network/ServerClient.cpp:415–418`). Installierter ArduinoHttpClient wartet auf Status/Header mit Default-Response-Timeout 30000 ms und Polling-Delay 100 ms (`WebSocketClient.cpp:56,60`, `HttpClient.h:345–350`, `HttpClient.cpp:421,477`). Verlangsamte Recovery ist möglich. |
| RemoteLogger | Hauptloop-IP-Connect ist auf 800 ms bzw. Restbudget begrenzt (`src/network/RemoteLogger.cpp:127–131`), nachfolgend nichtblockierende Socketoperationen. Der historische 800-Sekunden-Fehler ist behoben. DNS verwendet einen bereits bestehenden Task, ohne Temperaturbuszugriffe. |
| Drucksensor | Weiterhin 30-ms-Konvertierungswartezeit (`src/sensors/Lwlp5000Driver.cpp:40–44`); keine GPIO5-Kollision. |
| LEDs / Button | Andere GPIOs; kein belegter direkter Zugriff auf OneWire. |
| Logging | Serielle Hardwareausgabe synchron je Byte (`src/network/SerialLogger.cpp:19–35`); Laufzeit hängt vom Ausgabepuffer ab. |

WLAN kann Last und möglicherweise Versorgungsschwankungen korrelieren; **ein ursächlicher Zusammenhang mit dem isolierten Beer-Ausfall wurde nicht nachgewiesen**. Beide Sensoren teilen denselben GPIO. Ein ausschließlich Beer betreffender Effekt spricht gegen eine pauschale Buspin-/Framework-Erklärung, schließt sensorabhängige Signalreserven und längere Suchpfade aber nicht aus.

Die vorhandene `SLOW_LOOP`-Attribution ist grob: „NetworkManager.update“ enthält RemoteLogger, „TemperatureSensor.update“ umfasst Coordinator/Regelung/Heizdiagnose (`FermentationSensorApplication.cpp:122–132,153–181,197–224`). Mikrosekundenfehler sind damit nicht sichtbar. Keine pauschale Empfehlung für längere Interruptsperren oder einen neuen Sensor-Task.

## Bekannte Bibliotheksprobleme: zutreffend oder nicht?

- [OneWire #164](https://github.com/PaulStoffregen/OneWire/issues/164) beschreibt einen ESP32-S3-/2.3.8-Ausgangsfehler für GPIOs über 33. Die entsprechende lokale Bedingung steht in `util/OneWire_direct_gpio.h:240`. **GPIO5 ist davon nicht betroffen.**
- [OneWire #148](https://github.com/PaulStoffregen/OneWire/issues/148) betrifft Pinremapping. Der aktuelle Build verwendet Hardware-GPIO-Nummern und D2=5; kein Beleg für falsches Mapping dieses Busses.
- [OneWire #133](https://github.com/PaulStoffregen/OneWire/issues/133) passt zu den bekannten `#undef`-Compilerwarnungen. Daraus folgt kein Nachweis sporadischer Laufzeitfehler.
- Andere ESP32-Targets und Core-3.x-Probleme sind kein Beleg für diesen ESP32-S3/Core-2.0.17-Aufbau. Ein Upgrade wäre derzeit keine nachgewiesene Ursachenbehebung.

## Bestehende Tests, Zusatzproben und historische Fixes

Aktuell ausgeführt, ohne neue Abhängigkeiten oder Teständerungen im Repository:

```sh
PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s tests -p 'test_temperature*.py' -v
PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s tests -p 'test_requested_temperature.py' -v
PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s tests -p 'test_initial_session_measurement.py' -v
PYTHONDONTWRITEBYTECODE=1 python3 scripts/check_build_versions.py
```

**69 + 4 + 4 = 77 bestehende Tests erfolgreich**, Versionsprüfung erfolgreich. Keine vollständige Gesamtsuite erneut ausgeführt; die Untersuchung konzentriert sich auf die angefragten Temperaturpfade.

Elf zusätzliche temporäre Proben kompilieren den unveränderten TemperatureSensor zusammen mit Coordinator, Transport, Outbox, TransmissionPolicy und Session. Die Hardware-/Bibliotheksumgebung ist ein erweitertes Double, keine Simulation elektrischer Pulse. Ausführung:

```sh
PYTHONDONTWRITEBYTECODE=1 python3 /tmp/temperature-analysis/qa/probe.py
```

| Probe | Bestätigtes Verhalten |
| --- | --- |
| `early-read` | Auflösungsfehler ergibt Lesen bei 94 ms |
| `status-during-conversion` | Statusgetter sucht auf belegtem Bus |
| `partial-recovery-erasure` | Recovery löscht gültige Teilantwort |
| `loss-return` | Beer-Verlust während Konvertierung und Wiederkehr ohne Neustart |
| `single-read-error-return` | Einzelner Lesefehler, danach erfolgreiche Recovery |
| `transient-search` | Anwesender Sensor wird durch Suchfehler als nicht gefunden gemeldet |
| `absent-at-boot` | Fehlende konfigurierte Sensoren können später zurückkehren |
| `diagnostic-reason` | Fehlergrund bleibt trotz Zustandsdetailwechsel falsch |
| `blank-two` | Zwei unzugeordnete Sensoren werden nicht automatisch gelernt |
| `bad-id` | Falsche gespeicherte Beer-ID bleibt erhalten |
| `duplicate-id` | Gleiche Rollen-ID verhindert Beer-Messung |

Alle elf Proben bestätigen die beschriebenen Assertions. Sie beweisen Codeentscheidungen, nicht die tatsächliche Ursache am Gerät.

Die bisherigen Scheduling-Doubles liefern immer erfolgreiche Adresssuche, 12 Bit und gültige Temperaturen (`tests/test_temperature_scheduling.py:54–76`). Cancellation-Tests verwenden ebenfalls stets zwei erkennbare Geräte (`tests/test_temperature_cancellation.py:28–45`). Künstliche ROMs `{1}`/`{2}` bilden keine realen CRC-/Familienbedingungen ab. `ULONG_MAX` prüft Host-Typbreite statt ausdrücklich 32-Bit-ESP32-Millis. Die Tests sind sinnvoll für Scheduling/Cancellation, aber keine Prüfung elektrischer Recovery.

Die historischen Fehler aus `docs/fix-03-temperature-scheduling.md` und `docs/fix-03-1-temperature-cancellation.md` sind im aktuellen Code behoben: kein freilaufender Sofortmesszyklus, Automatikvorrang und getrennte Session-/Boot-/Recovery-Anforderungen. Die früheren Testergebniszahlen wurden nicht übernommen. Die WLAN-Fixes wurden berücksichtigt; die alte synchrone WLAN-Scanursache wird hier nicht erneut behauptet.

Noch fehlende Regressionen: echte Dallas-Semantik für gecachte Zahl versus ROM-Suche, ROM-/Scratchpad-CRC, POR-/Unterversorgungsmuster, fehlgeschlagener Convert-T mit altem gültigem Scratchpad, Einzelauflösungsfehler bei weiterhin gültigem Ambient-12-Bit-Sensor, HTTP während Konvertierung, Sensorersatz/duplizierte ROMs und Diagnosewechsel. Die elf temporären Proben wären dafür Ausgangspunkte, wurden aber nicht als Repository-Tests installiert.

## Konkrete Hardwarediagnose für etwa 1 m Kabel und ausschließlich Beer-Ausfall

1. **Zuordnung zuerst sichern:** Beide vollständigen ROMs, Rollen, tatsächliche Geräte-Buildidentität und Fehlerzeitpunkte dokumentieren. Gespeicherte IDs zunächst nicht löschen. Prüfen, ob ein angeblich wiederkehrender Bierfühler tatsächlich dieselbe ROM besitzt.
2. **Bierzweig isolieren:** Bei unveränderten Rollen den Bierfühler an einen bekannten guten Anschluss anschließen beziehungsweise Anschlüsse/Kabelzweige gegeneinander tauschen, soweit konstruktiv möglich. Wandert der Fehler mit derselben ROM/Sonde, sind Sonde oder festes Kabel verdächtig; bleibt er an einem Zweig, dessen Versorgung/Kontakte. Ein automatisches Neulernen während des Tests vermeiden.
3. **VDD und GND am Bierfühler prüfen:** Dreipolige Verdrahtung belegt die Absicht separater Versorgung, nicht deren Pegel unter Last. Spannung am Sensor während Convert-T und WLAN-Verkehr messen; kurze Einbrüche mit Oszilloskop erfassen. Ein störungsfrei arbeitender Ambient-Fühler schließt einen lokalen Spannungsabfall am Beer-Strang nicht aus.
4. **Pull-up und Kontakte messen:** README dokumentiert 4,7 kΩ von DQ nach 3,3 V (`README.md:27`); tatsächlicher Wert und vorhandene parallele Pull-ups sind unbekannt. Widerstand und Durchgang spannungslos prüfen. Auf gemeinsame Masse, Stecker, Zugentlastung und mögliche Feuchtigkeit achten. Keine Kabelfarben ungeprüft als Pinbelegung übernehmen.
5. **DQ an Board und Bierstrang aufzeichnen:** Presence-Pulse, Anstiegszeiten, Low-/High-Pegel und Reset-/Suchverkehr vergleichen. Ein Meter allein ist kein Fehlerbeweis; Kabelkapazität, Abzweige, Kontaktqualität und Störquellen sind noch unbekannt. DQ-Pull-up nicht pauschal verkleinern und ESP32-DQ nicht auf 5 V ziehen.
6. **Kontrollierter Einzeltest:** Bierfühler allein mit kurzer, bekannter Verbindung am bestehenden GPIO5 testen; danach zweiten Sensor und ursprünglichen Zweig wieder hinzufügen. ROM-Zuordnung währenddessen beobachten. So gemeinsamer Bus und einzelner Strang unterscheiden.
7. **Statusseite offen/geschlossen vergleichen:** Fünfsekündige ROM-Suchen können das Verhalten beeinflussen. Bei separater Versorgung ist die parasitäre Energieunterbrechung nicht zu erwarten; ein reproduzierbarer Unterschied wäre trotzdem ein konkreter Hinweis auf Bus-/Softwareinteraktion.
8. **Zeitliche Korrelation:** CRC-/Presence-/ROM-Fehler und Versorgung mit WLAN-Scan, Reconnect, Gateway-Handshake und Loop-Latenz vergleichen. Korrelation ist ein Anlass zur Messung, noch kein Kausalnachweis.

Offen sind insbesondere gemessene Sensorversorgung, tatsächlicher Pull-up, Bustopologie/Abzweige, Steckverbinder, Originalität/Zustand der Sonde, tatsächliche Auflösungen und ROMs sowie ein lokales Laufzeitlog. Ohne diese Daten lässt sich zwischen einem elektrischen Beer-Strangproblem und einer durch Software verstärkten transienten Kommunikationsstörung nicht abschließend unterscheiden.

## Empfohlene Reihenfolge späterer Verbesserungen

Zuerst Diagnose pro ROM und einen passiven Status-Snapshot schaffen; damit Fehlersuche nicht selbst zusätzliche Buszugriffe erzeugt. Danach konservative Konvertierungszeit bei unbekannter Auflösung, Lesen bekannter ROMs ohne wiederholte Discovery und unveränderliche Messresultate vor Recovery. Anschließend persistierte Zuordnungen validieren sowie begrenzte Retry-/Recovery-Übergänge und eindeutige Wiederkehrmeldungen ergänzen. Netzwerk-/Logger-Wartebudgets gesondert untersuchen. Keine dieser Empfehlungen wurde implementiert.

## Git-Status zu Untersuchungsbeginn

`A ` bedeutet bereits im Index vorgemerkt, ` M` eine nicht vorgemerkte Änderung. Dieser vorhandene Zustand wurde erhalten.

```text
 M README.md
A  docs/wifi-analysis-2026-12-14.md
A  docs/wifi-fix-2026-12-14.md
A  include/config/BuildInfo.h
 M include/network/NetworkManager.h
A  include/network/SerialLogPrivacy.h
A  include/network/WifiPolicy.h
A  include/network/WifiScanSession.h
 M scripts/firmware_version.py
 M src/app/FermentationSensorApplication.cpp
 M src/network/ConfigHttpServer.cpp
 M src/network/ConfigPage.h
 M src/network/NetworkManager.cpp
 M src/network/SerialLogger.cpp
A  src/network/WifiScanSession.cpp
A  tests/support/wifi_harness.py
A  tests/test_build_diagnostics.py
 M tests/test_network_disconnect_diagnostics.py
 M tests/test_network_recovery.py
 M tests/test_temperature_websocket_diagnostics.py
A  tests/test_wifi_policy.py
 M tests/test_wifi_roaming.py
 M tests/test_wifi_roaming_behavior.py
A  tests/test_wifi_scan_session.py
```
