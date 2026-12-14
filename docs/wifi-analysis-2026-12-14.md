# Technischer Analysebericht: WLAN-Auswahl und Roaming

Stand: 14.12.2026. Untersucht: Arbeitsstand `7487d67`, zu Beginn ohne lokale Änderungen. Keine Implementierung, Paketinstallation, Firmware-Übertragung, Commits oder Pushes. Bestehende Quellen und Tests bleiben unverändert. Zusätzlich zu diesem Bericht liegen ausschließlich temporäre Diagnoseproben unter `/tmp/fermentation-wifi-analysis/`.

## Ergebnis und Beweisgrenzen

**Die Firmware garantiert nicht, dauerhaft mit dem stärksten verfügbaren AP verbunden zu sein.** Sie wählt beim erfolgreichen initialen Scan den stärksten erfassten SSID-Treffer. Danach optimiert sie ausschließlich bei einem aktuellen RSSI von höchstens −70 dBm. Ein schwächerer AP mit beispielsweise −65 dBm kann deshalb beliebig lange behalten werden, obwohl ein anderer −35 dBm liefert. Das ist die implementierte Roaming-Policy, kein Fehler im RSSI-Maximumvergleich.

Daneben bestehen echte Robustheitslücken: ein dauerhaft fehlendes Scan-Abschlussereignis sperrt weitere manuelle Scans; die Ziel-BSSID wird nach dem Connect nicht verifiziert; ein dauerhaft nicht nutzbarer stärkster AP kann alle anderen Verbindungsoptionen verdrängen. Im installierten Core gibt es außerdem nicht initialisierte Scanparameter und einen einmaligen internen Reconnect trotz deaktiviertem Auto-Reconnect.

**Welche dieser Ursachen den beobachteten Gerätefall ausgelöst hat, ist ohne dessen Laufzeitlog nicht nachgewiesen.** Es wurden keine APs oder Geräte umkonfiguriert und keine Funkmessungen vorgenommen. „Nachgewiesen“ bezeichnet im Folgenden Quellcodebefunde beziehungsweise deterministische Host-Reproduktionen. Ein Host-Double beweist keine tatsächliche Ereignisreihenfolge des WLAN-Treibers.

| Priorität | Befund | Einordnung |
| --- | --- | --- |
| P1 | F1: Besserer AP oberhalb der −70-dBm-Schwelle dauerhaft ausgeschlossen | Nachgewiesene Policy; unmittelbare Erklärung des Symptoms bei entsprechendem RSSI |
| P1 | F2: Fehlendes Abschlussereignis sperrt manuelle Scans dauerhaft, auch nach kontrolliertem Reconnect | Nachgewiesener Zustandsfehler unter dieser Fehlerbedingung; Auftreten des Eventverlusts am Gerät offen |
| P1 | F3: Keine Verifikation der Ziel-BSSID; veraltetes `CONNECTED` kann einen Wechsel voreilig als erfolgreich abschließen | Fehlende Verifikation nachgewiesen; konkrete Core-Ereignisfolge plausibel |
| P1 | F4: Erfolgreiche Scans mit nicht nutzbarem stärkstem AP führen zu endlosen gezielten Wiederholungen | Nachgewiesene Lücke der Verbindungsstrategie |
| P1 zur Untersuchung | F5: Installierter Arduino-Core übergibt unvollständig initialisierte Scan-Konfiguration | Core-Quellcodefehler nachgewiesen; Treiberauswirkungen und Anteil am Symptom offen |
| P2 | F6: Einmaliger Core-Reconnect trotz `setAutoReconnect(false)` | Nachgewiesenes Core-Verhalten; Scan-Kollision plausibel |
| P2 | F7: Starre 5-s-Deadline verwirft auch bereits fertige Ergebnisse nach verzögertem Loop | Nachgewiesen und bisher ausdrücklich beabsichtigt; Häufigkeit offen |
| P2 | F8: `persistent(false)` erfolgt erst nach WLAN-Initialisierung | Nachgewiesene Reihenfolgelücke; kein Beleg für falsche AP-Auswahl |
| P2/P3 | F9: Fremdscan-Bereinigung und 8-Bit-Ergebnisindizes haben Randfalllücken | Nachgewiesene API-/Zustandsgrenzen; aktuelle Feldrelevanz gering oder offen |

P1 bedeutet hier hohe Bedeutung für AP-Auswahl oder Wiederherstellung; ein belegter Absturz oder unmittelbarer Verlust von Sensordaten liegt nicht vor.

## Versionen und untersuchte Grundlagen

| Bestandteil | Konfiguriert und lokal geprüft |
| --- | --- |
| Ziel | Arduino Nano ESP32 / ESP32-S3, `platformio.ini:1–4` |
| PlatformIO Core | 6.2.0 |
| Plattform | `platformio/espressif32@7.1.2` |
| Framework-Artefakt | `platformio/framework-arduinoespressif32@4.20017.260907+sha.dcc1105b` |
| Arduino-ESP32 | 2.0.17, `cores/esp32/esp_arduino_version.h:22–26` |
| ESP-IDF | 4.4.7, `tools/sdk/esp32s3/include/esp_common/include/esp_idf_version.h:22–26` |
| Xtensa-Toolchain | `8.4.0+2021r2-patch5` |

`python3 scripts/check_build_versions.py` war erfolgreich: installierte Paketmetadaten stimmen einschließlich Framework-Buildsuffix mit `platformio.ini` und `scripts/build-versions.json` überein. Das identifiziert die lokale Buildumgebung, nicht die tatsächlich auf dem betroffenen Gerät geflashte Firmware.

Core-Pfade in diesem Bericht sind relativ zu **`/home/boris/.platformio/packages/framework-arduinoespressif32/`**; `WiFiScan.cpp`, `WiFiSTA.cpp` und `WiFiGeneric.cpp` liegen dort unter `libraries/WiFi/src/`. Projektpfade sind relativ zum Repository.

Gelesen wurden insbesondere beide NetworkManager-Dateien, sämtliche WLAN-Tests, Netzwerk-Recovery-/Diagnose-/Architekturtests, relevante Aufrufer und Logger, die installierten Core-Quellen und SDK-Header sowie:

- `docs/fix-05-1-wifi-roaming.md`: beseitigte unnötige Trennungen, Hysterese, Cooldown, Wiederherstellung.
- `docs/fix-05-2-asynchronous-wifi-scan.md`: asynchroner Scan, Eventbarriere und Timeout; die dauerhafte Sperre bei verlorenem Event ist dort bereits unter Zeilen 119–124 als Restrisiko dokumentiert.
- `docs/audit-2026-12-12/bericht.md:73–81`, `docs/network-disconnect-diagnosis.md` und `docs/build-reproducibility.md`.

`README.md:43` ist überholt: Dort wird weiterhin behauptet, es gebe keine Scan- oder Roaming-Sonderlogik. Auch Aussagen alter Diagnoseberichte über frühere blockierende Komponenten sind historische Befunde und kein Beweis ihres heutigen Verhaltens.

## Initiale Auswahl: was funktioniert und was nicht garantiert ist

1. `begin()` aktiviert STA, deaktiviert reguläres Auto-Reconnect, registriert den Scan-Callback und plant die Auswahl (`src/network/NetworkManager.cpp:76–108`).
2. Der getrennte Auswahlpfad beendet einen eventuellen Verbindungsversuch und wartet kooperativ 500 ms (`:216–254`). Es gibt keine Warteschleife.
3. `WiFi.scanNetworks(true, true)` startet den Scan (`:307–335`). Im installierten Core bedeutet das: asynchron, verborgene Netze anzeigen, aktiv, maximal 300 ms je Kanal, Kanal 0, kein SSID-/BSSID-Filter (`WiFiScan.h:34`, `WiFiScan.cpp:57–99`).
4. Nach bestätigtem Abschluss werden alle über die verwendeten Arduino-Zugriffsfunktionen erreichbaren Ergebnisse nach exakt gleicher SSID und vorhandener BSSID gefiltert. Der höchste numerische RSSI gewinnt; Gleichstand behält den ersten Treffer (`NetworkManager.cpp:373–401`). Eine eigene Begrenzung auf eine kleine Trefferzahl existiert nicht; die 8-Bit-API-Grenze steht unter F9.
5. BSSID, Kanal und RSSI werden vor `scanDelete()` kopiert. Ein gewöhnlicher Zeiger auf bereits freigegebene Scan-Daten wird dadurch vermieden (`:396–417`).
6. `WiFi.begin(ssid, password, channel, bssid, true)` erhält die ausgewählte BSSID (`:494–519`). Der Core kopiert sie in die STA-Konfiguration und setzt `bssid_set=1` (`WiFiSTA.cpp:86–108,241–268`). Der Kanal ist ein bevorzugter Startkanal der Verbindungssuche, keine absolute Kanalsperre. Die BSSID ist dagegen ein Auswahlfilter. Das entspricht dem [IDF-4.4.7-Vertrag zur STA-Konfiguration](https://docs.espressif.com/projects/esp-idf/en/v4.4.7/esp32/api-guides/wifi.html#station-basic-configuration).
7. Bei `WL_CONNECTED` wird lediglich Erfolg angenommen und der aktuelle AP ausgegeben (`NetworkManager.cpp:150–157`). Ein Vergleich mit der Ziel-BSSID fehlt.

„Alle verfügbaren APs“ kann ein einzelner erfolgreicher Funk-Scan nicht garantieren. Kanal-/Länderkonfiguration, verlorene Probe-Antworten, Funkstörungen, kurzzeitig nicht sendende APs und verborgene SSIDs begrenzen die Momentaufnahme. `show_hidden=true` garantiert insbesondere keinen aufgelösten Namen; ein Treffer mit leerer SSID wird durch den exakten Vergleich ausgeschlossen. Die IDF-Dokumentation beschreibt außerdem Grenzen verborgener Netze auf passiv gescannten Kanälen. [IDF: Länderkonfiguration und Scans](https://docs.espressif.com/projects/esp-idf/en/v4.4.7/esp32/api-guides/wifi.html#wi-fi-country-code)

## Einzelbefunde und reproduzierbare Szenarien

### F1 – Die Schwelle verhindert eine allgemeine Best-AP-Optimierung

Fundstellen: `src/network/NetworkManager.cpp:164–172,391–394`, Konstanten `:13–20`.

- **−70 dBm:** inklusive. Bei −70 wird gesucht, bei −69 nicht.
- **10 dB:** inklusive. Bei aktuellem −75 reicht ein Kandidat mit −65; −66 reicht nicht.
- **60 Sekunden:** Mindestabstand, kein unabhängiger periodischer Timer. Nach Verbindungsbestätigung beziehungsweise Behalten des AP wird die Basiszeit neu gesetzt (`:157,448`). Dazu kommen 500 ms Vorlauf, Scandauer und Loop-Verzögerungen.
- **300 Sekunden:** beginnt beim Wechselversuch, auch bei späterem Fehlschlag (`:432–438`). Währenddessen werden auch Scans unterdrückt. Echter Verbindungsverlust umgeht diese Roaming-Bedingung.
- Nach dem Scan wird die Schwelle mit neu gelesenem Live-RSSI nochmals geprüft. Eine Erholung auf −68 verhindert deshalb den Wechsel trotz starkem Kandidaten.

**Reproduktion:** AP A verbindet mit −65; anschließend erscheint B derselben SSID mit −35. Eine Stunde lang Updates ausführen: kein Scan, kein Wechsel. Die temporäre Probe `threshold` bestätigt das. Derselbe Effekt gilt nach erfolgreichem automatischem Fallback auf A. Auch zehn Minuten oder fünf Minuten Cooldown-Ablauf ändern daran nichts.

**Vorschlag:** Die gewünschte Policy ausdrücklich festlegen. Soll „stärkster AP“ auch bei brauchbarer aktueller Verbindung gelten, zusätzlich eine seltene Optimierungsprüfung unabhängig von −70 zulassen; nach Fallback eine begrenzte Nachprüfung planen. Hysterese, Cooldown und mehrere bestätigende Messungen können unnötige Wechsel vermeiden. Wird −70 als zwingende Wechselbedingung beibehalten, bleibt dieses Verhalten korrekt und muss als Einschränkung akzeptiert werden.

**Auswirkung:** Mehr Hintergrundscans kosten Funkzeit; nur ein tatsächlich bestätigter Wechsel soll die Verbindung trennen. Keine zusätzlichen Tasks oder blockierenden Wartephasen sind erforderlich.

### F2 – Ein fehlendes Abschlussereignis sperrt den Scanplatz unbefristet

Fundstellen: `NetworkManager.cpp:124–133,202–214,223–228,258–267,339–345,537–548`; Flags in `include/network/NetworkManager.h:58–69`.

Bei Timeout setzt `abortAccessPointScan()` `_apScanDiscardPending=true`, ruft `esp_wifi_scan_stop()` und lässt `_apScanActive=true`. Freigegeben wird ausschließlich, wenn der Callback später `_apScanCompletion >= 0` veröffentlicht. Für diese Bereinigungsphase gibt es keine Deadline. Der Stop-Rückgabewert wird ausgegeben, aber nicht ausgewertet.

**Reproduktion:** Verbundene Station A bei −75; Scan starten; Abschlussereignis unterdrücken; nach 5000 ms Timeout; B mit −35 anbieten. Auch eine Stunde später entsteht kein weiterer manueller Scan. `requestReconnect()` übernimmt den gesperrten Anwendungszustand: nach dem 1000-ms-Reset-Vorlauf folgt `scan_cleanup_pending` als automatischer Fallback. Ein vollständiger MCU-Neustart würde die Objektflags zurücksetzen; der vorhandene kontrollierte WLAN-Reset tut das nicht. Probe: `missing-event`.

Die Station kann verbunden bleiben und Sensorupdates laufen weiter. Bei echter Trennung erlaubt der Code nach 1500 ms automatisches Verbinden, danach weitere Versuche im 10-s-Abstand. **Der Fallback repariert die Scan-Sperre nicht.**

Der IDF-Vertrag sieht für einen gestoppten expliziten Scan ein Abschlussereignis vor; interne Verbindungsscans erzeugen keines. Deshalb darf man nicht darauf hoffen, dass ein Fallback das fehlende explizite Ereignis ersetzt. [IDF: WIFI_EVENT_SCAN_DONE](https://docs.espressif.com/projects/esp-idf/en/v4.4.7/esp32/api-guides/wifi.html#wifi-event-scan-done)

Ein Verlust zwischen IDF und Anwendung ist im installierten Core konkret möglich: `WiFiGeneric.cpp:315–328` allokiert für jedes weitergereichte Arduino-Ereignis Heap-Speicher. Bei fehlgeschlagenem `malloc()` wird `ESP_FAIL` zurückgegeben; der Aufrufer unter `:549–550` ignoriert das Ergebnis. Damit kann ein vom IDF korrekt erzeugtes Scan-Event den Arduino-Abschlusshandler und den NetworkManager nie erreichen. Dass dieser Speichermangel auf dem betroffenen Gerät vorlag, ist nicht nachgewiesen. Die Core-Meldung `Arduino Event Malloc Failed!` wäre dafür ein relevantes Indiz.

**Vorschlag:** Einen expliziten, zeitlich überwachten Zustand für gestörte Scan-Bereinigung mit sichtbarem Fehlergrund vorsehen. Sichere Freigabe benötigt eine bestätigte Treiber-/Core-Grenze und darf nicht nur Flags nach Zeitablauf löschen. Beim ohnehin notwendigen Reconnect muss eine verifizierte Neuinitialisierung auch den alten Scan-Lifecycle abschließen können. Wiederherstellung ohne Trennung einer gesunden Verbindung muss gegen den konkreten Core geprüft werden; der aktuelle Wrapper bietet dafür keine nachgewiesene Eventbarriere.

**Auswirkung:** Begrenzter Zustand und Diagnose sind billig. Ein vorschneller Neustart des Scans könnte dagegen verspätete Ergebnisse vermischen oder freigegebenen Speicher erneut beschreiben. Ein WLAN-Reset ausschließlich zur Bereinigung würde die Vorgabe gegen unnötige Trennungen verletzen.

### F3 – Ziel-BSSID und neues Verbindungsergebnis werden nicht bestätigt

Fundstellen: `NetworkManager.cpp:113,150–157,176–185,438–440,510–519,532–534`; `NetworkManager.h:45–56`.

Die Ziel-BSSID bleibt nach dem Connect-Aufruf nicht als Erwartung erhalten. Jeder beobachtete Status `WL_CONNECTED` setzt `_connectionStarted` und `_roamConnectionPending` zurück. Weder Ziel-BSSID noch ein neues Verbindungs-/IP-Ereignis werden verlangt. Die Rückgaben von `WiFi.begin()` und `WiFi.disconnect()` bleiben unbeachtet.

**Reproduktion A:** B wird gewählt, das Test-Backend meldet anschließend `CONNECTED` zu A. Die Firmware akzeptiert A; bei −65 startet danach keine Korrektur. Probe: `wrong-bssid`. Das beweist die fehlende Prüfung, nicht, dass der Treiber normalerweise eine gesetzte BSSID missachtet.

**Reproduktion B:** Beim Wechsel A→B bleiben Disconnect-/Connect-Statusereignisse zunächst aus; ein weiteres Update sieht noch A als `CONNECTED`. Es löscht den Zustand „Roaming-Verbindung ausstehend“. Meldet der Core danach den tatsächlichen Verlust, greift nach Ablauf des Budgets die normale Auswahl statt der vorgesehenen einmaligen Wiederherstellung von A. Probe: `stale-connected-status`.

Diese Reihenfolge ist plausibel: `WiFiSTA.cpp:345–363` setzt den Arduino-Status nicht direkt; `WiFiGeneric.cpp:1043–1106` aktualisiert ihn auf dem Eventtask. Die Häufigkeit am Gerät ist offen. Der reguläre gezielte Begin-Aufruf setzt die BSSID korrekt.

**Vorschlag:** Erwartete BSSID/Kanal und Versuchsgeneration speichern; Erfolg erst nach neu bestätigter Verbindung und tatsächlichem AP-Datensatz bewerten. `esp_wifi_sta_get_ap_info()` liefert BSSID, Kanal und RSSI konsistent in einem Datensatz. Bei Fallback die tatsächlich gewählte BSSID dokumentieren und gegebenenfalls Nachprüfung planen. API-Fehler separat behandeln, ohne bei jedem vorübergehenden Mismatch sofort zu trennen.

**Auswirkung:** Wenige feste Zustandsfelder und ein AP-Info-Aufruf. Eine Ereignisübergabe über begrenzte atomare Daten reicht; kein neuer Task erforderlich.

### F4 – Der stärkste, aber nicht nutzbare AP verdrängt nutzbare Alternativen

Fundstellen: `NetworkManager.cpp:176–194,373–401,452–491`.

Der Kandidatenfilter prüft SSID, BSSID und RSSI, aber weder Authentifizierungsmodus noch bisherige Verbindungsfehler. Nach zehn Sekunden gescheitertem gezieltem Connect wird neu gescannt und derselbe stärkste Kandidat erneut gewählt. Automatischer Fallback folgt nur auf Scan-/Auswahlfehler, nicht auf wiederholte gezielte Verbindungsfehler bei erfolgreichen Scans.

**Reproduktion:** A (−75) ist nutzbar; B (−35) hat dieselbe SSID, lehnt den Sensor aber ab. Nach Verbindungsverlust zehn Auswahlzyklen durchführen: zehn Versuche zu B, kein Versuch zu A, kein automatischer Fallback. Probe: `unusable-strongest`. Ursachen der Ablehnung können beispielsweise abweichendes Passwort, inkompatibler Sicherheitsmodus oder AP-Zugangsbeschränkung sein.

Bei einem Roaming-Wechsel gibt es einmalig die Wiederherstellung von A. Nach erfolgreicher Wiederherstellung wird der ungeeignete B ohne Fehlerspeicher spätestens nach dem Cooldown wieder versucht, solange A schwach bleibt. Das erzeugt wiederkehrende Ausfälle.

**Vorschlag:** Einen kleinen, zeitlich begrenzten Fehlerspeicher pro BSSID führen; nach gezieltem Verbindungsfehler einen anderen zulässigen Kandidaten versuchen. Fehlergrund und Authentifizierungsfähigkeit berücksichtigen. Keine dauerhafte Sperre aufgrund eines einzelnen Funkfehlers; knappe feste Kapazität statt unbeschränkter Liste.

**Auswirkung:** Bessere Verfügbarkeit und weniger wiederholte Trennungen; vorübergehend kann bewusst ein schwächerer, funktionierender AP gewählt werden. RSSI allein beweist weder Nutzbarkeit noch Gateway-Erreichbarkeit.

### F5 – Unvollständig initialisierte Scanparameter im installierten Core

Fundstellen im Framework: `WiFiScan.cpp:70–83`; SDK `tools/sdk/esp32s3/include/esp_wifi/include/esp_wifi_types.h:146–162`.

`wifi_scan_config_t config;` wird ohne Nullinitialisierung angelegt. Im aktiven Zweig werden `scan_time.active.min/max`, aber nicht `scan_time.passive` gesetzt. `scan_time` ist hier eine Struktur, keine Union. Das ebenfalls vorhandene Feld `home_chan_dwell_time` wird in keinem Zweig gesetzt. Damit gelangen unbestimmte Werte an `esp_wifi_scan_start()`.

**Nachgewiesen:** Die Initialisierung ist unvollständig. **Offen:** Welche dieser Werte der konkrete Binärtreiber im jeweiligen Scanmodus verwendet, ersetzt, begrenzt oder ablehnt. Zufällige Home-Channel-Verweilzeiten, ungewöhnliche Scandauer oder Fehler sind plausible Folgen; ein bestimmter Rückgabecode ist nicht belegt. Die offizielle [IDF-API beschreibt beide Scanzeitfelder und `home_chan_dwell_time`](https://docs.espressif.com/projects/esp-idf/en/v4.4.7/esp32s3/api-reference/network/esp_wifi.html#_CPPv418wifi_scan_config_t).

**Reproduzierbare Untersuchung:** Bei einer späteren freigegebenen Diagnose den Parameterblock unmittelbar vor `esp_wifi_scan_start()` sowie dessen nativen Rückgabecode erfassen; aktive Scans mit/ohne bestehende Verbindung und mit wechselnder Stack-Vorbelegung vergleichen. Der Arduino-Wrapper reduziert Startfehler derzeit auf `WIFI_SCAN_FAILED`.

**Vorschlag unter den vorgegebenen Grenzen:** Im NetworkManager einen gekapselten nativen Scanpfad mit vollständig initialisiertem Parameterblock erwägen. Dabei muss die bestehende Arduino-Ergebnisübernahme ausdrücklich berücksichtigt werden: Der Core verarbeitet weiterhin Scan-Events. Ein bloßer Austausch des Startaufrufs ohne Anpassung von Besitz, Abschluss und Bereinigung wäre unvollständig. Keine lokale Änderung am installierten Framework und kein Paketupgrade als versteckter Teil eines Anwendungsfixes.

**Auswirkung:** Deterministische Parameter verbessern Vorhersagbarkeit. Ein solcher Eingriff verlangt gezielte Integrationstests am vorhandenen Core; er ist umfangreicher als eine Änderung der RSSI-Schwelle.

### F6 – Deaktiviertes Auto-Reconnect verhindert nicht jeden Core-Reconnect

Fundstellen: `NetworkManager.cpp:80,140`; Framework `WiFiGeneric.cpp:1036,1076–1094`; `tests/test_wifi_roaming.py:49–50`.

Der Core hat ein statisches `first_connect`. Beim ersten nicht freiwilligen Disconnect wird einmal `WiFi.disconnect(); WiFi.begin();` ausgeführt, bevor `getAutoReconnect()` überhaupt relevant wird. `ASSOC_LEAVE` ist ausdrücklich ausgenommen. Im untersuchten Handler wird `first_connect` erst beim Verbrauch dieses Retry-Zweigs gelöscht, nicht bei `GOT_IP`; daher kann auch der erste spätere Verbindungsverlust betroffen sein.

Der parameterlose `begin()` verwendet die bestehende STA-Konfiguration einschließlich einer zuvor gesetzten BSSID (`WiFiSTA.cpp:295–320`). Das ist ein anderer Pfad als der explizite automatische Fallback des NetworkManager.

**Reproduktion am Core:** Ersten nicht freiwilligen Disconnect nach Start auslösen; trotz Auto-Reconnect=false einen zusätzlichen parameterlosen Begin-Aufruf beobachten. Ein später eintreffender interner Verbindungsversuch kann mit der manuellen Scanvorbereitung kollidieren. Ob die vorhandenen 500 ms das im konkreten Fall abfangen, hängt von der Ereignisreihenfolge ab. Ein Scan während Verbindungsaufbau darf laut installiertem SDK `ESP_ERR_WIFI_STATE` melden (`esp_wifi.h:407–431`).

**Vorschlag:** Diese Core-Semantik im Testadapter abbilden und einen Verbindungsabbruch ereignisbasiert bestätigen, bevor ein eigener Scan beginnt. Interne Wiederholungen dürfen nicht als erfolgreiche eigene Zielverbindung verbucht werden. Keine zusätzliche Reset-Schleife einführen.

### F7 – Scan-Deadline und Loop-Verzögerung werden gleichgesetzt

Fundstellen: `NetworkManager.cpp:269–286`; Framework `WiFiScan.cpp:63,142–157`.

Die Anwendung verwirft nach mindestens 5000 ms auch dann Ergebnisse, wenn der Callback bereits Erfolg gemeldet hat. Der Core setzt bei den verwendeten 300 ms je Kanal seinen eigenen Timeout auf 6000 ms. Der frühere Anwendungstimeout ist kein Beweis, dass ein Scan unvollständig war.

**Reproduktion:** Scan starten; nach beispielsweise 4000 ms erfolgreich abschließen; das nächste NetworkManager-Update erst bei 5100 ms ausführen. Die Ergebnisse werden verworfen. Der bestehende Test `timeout-at-completion` deckt die Priorität der Deadline ab, aber keine reale Verzögerung durch andere Loop-Arbeit.

**Vorschlag:** Abschlusszeit im Eventhandler neben dem Status veröffentlichen; Scan-Laufzeit und Zeit bis zur Verarbeitung getrennt bewerten. Vor der Deadline fertiggestellte Ergebnisse dürfen innerhalb einer ausdrücklich begrenzten Altersgrenze ausgewertet werden. Timeout an gemessene Scandauer und definierte Scanparameter koppeln, ohne blockierend zu warten. Ein Zeitstempel im Arduino-Callback misst allerdings erst dessen Zustellung; Verzögerungen auf dem Eventtask bleiben davon zu unterscheiden.

**Auswirkung:** Weniger unnötige Abbrüche; keine unbegrenzte Nutzung alter RSSI-Werte. Netzwerk-/Logger-Arbeit vor der nächsten Sensorerfassung kann weiterhin Loop-Latenz erzeugen; das ist separat zu messen.

### F8 – Persistenz wird zu spät abgeschaltet

Fundstellen: `NetworkManager.cpp:79–81`; Framework `WiFiGeneric.cpp:763,693–695,1229–1232,1249–1257`.

`WiFi.mode(WIFI_STA)` initialisiert WLAN mit dem zunächst wahren `_persistent`. Erst danach setzt `WiFi.persistent(false)` lediglich die Variable für eine künftige Initialisierung. Dieser Aufruf stellt eine bereits initialisierte Instanz nicht auf `WIFI_STORAGE_RAM` um.

**Folge:** Beim normalen ersten Start kann STA-Konfiguration weiterhin im Flash gespeichert werden. Das macht eine alte BSSID beim regulären Fallback nicht automatisch wirksam: dessen erfolgreiche Konfigurationsübernahme ersetzt sie. Zusätzliche Flash-Schreibvorgänge und ein von der Absicht abweichender Persistenzzustand sind jedoch möglich.

**Vorschlag:** Persistenz vor dem ersten `mode()` festlegen und Initialisierungsfehler prüfen. Lokal auf den NetworkManager begrenzbar, ohne neue Abhängigkeiten.

### F9 – Weitere Grenzen bei Fremdscans und sehr vielen Ergebnissen

**Fertig vorgefundener Fremdscan:** `NetworkManager.cpp:318–323` behandelt sowohl laufende als auch bereits fertige fremde Ergebnisse als belegten Scanplatz und wartet nach Stop auf ein Ereignis. Liegen fertige Ergebnisse vor, deren Event vor Registrierung des NetworkManager-Callbacks verarbeitet wurde, kommt kein dazugehöriger Callback mehr. Probe `finished-foreign-scan` bestätigt die anschließende Sperre. Im aktuellen Anwendungs- und Bibliothekscode wurde kein zweiter expliziter Scan-Aufrufer gefunden; daher latenter Integrationsfehler. Bereits abgeschlossene fremde Ergebnisse und einen tatsächlich noch laufenden Scan getrennt behandeln.

**Ergebnisindex:** Der Loop verwendet `int16_t i`, die installierten Funktionen `SSID(i)`, `RSSI(i)`, `BSSID(i)` und `channel(i)` nehmen aber `uint8_t` entgegen (`NetworkManager.cpp:373–381`, `WiFiScan.h:40–48`). Ab Index 256 werden frühere Einträge erneut gelesen; spätere APs bleiben unzugänglich. Ob der lokale Treiber überhaupt so viele Ergebnisse liefert, wurde nicht geprüft. Das Double verwendet `int` und verdeckt diese Grenze. Ein passender nativer Zugriff oder der Core-Zugriff mit breitem Index müsste bei Bedarf konsistent verwendet werden. Keine hohe Priorität für ein gewöhnliches Heimnetz.

## Scan-Lifecycle und Nebenläufigkeit im Zusammenhang

| Zustand | Verhalten | Beurteilung |
| --- | --- | --- |
| Vorlauf | 500 ms über Zeitdifferenz, verbundene Station bleibt bestehen | Kooperativ |
| Start | Freien Core-Scanplatz prüfen, Ergebnisablage löschen, Completion zurücksetzen, asynchron starten | Einzelner Eigentümer erforderlich |
| Laufend | Pro Update einmal `scanComplete()`; kein Ergebniszugriff ohne Callback | Keine blockierende Polling-Schleife |
| Erfolgreich | Callbackstatus 0 und fertiger Scanstatus; kopieren, auswerten, löschen | Im normalen eigenen Scan schlüssig |
| Fehlgeschlagen | Verbunden: behalten; getrennt: nach 1500 ms zweiter Versuch, danach automatisch verbinden | Verbindungsfehler nach erfolgreichem Scan fehlen in dieser Fallback-Strategie |
| Timeout/Abbruch | SDK-Stop; Ergebnisse für Auswahl sperren | Sinnvoller Schutz vor verspäteten Ergebnissen |
| Bereinigung | Ausschließlich auf Callback warten, danach verwerfen | Unbegrenzte Sperre F2 |

Der Callback schreibt nur den atomaren Status mit Release; der Loop liest ihn mit Acquire. Der tatsächliche Core führt `_scanDone()` vor den Nutzer-Callbacks aus (`WiFiGeneric.cpp:1041–1042,1161–1170`). Für einen einzelnen eigenen Scan ist damit die Annahme aus `NetworkManager.h:62–63` richtig: Ergebnisveröffentlichung liegt vor dem übernommenen Abschlussstatus. Ein gewöhnlicher verspäteter Timeout-Treffer wird nicht zur Auswahl verwendet. Die vorhandenen Tests bestätigen diesen Schutz.

Die atomare Variable ersetzt aber keinen gesamten Scan-Lifecycle: Sie enthält weder Besitzer noch Generation. Andere/duplizierte Scan-Events lassen sich damit nicht zuordnen. Auch Core-interne Scanflags und `_scanStarted` werden separat verändert; eine weitergehende Thread-Sicherheitsgarantie des gesamten Wrappers ist aus der einzelnen Anwendungs-Atomic nicht ableitbar. **Eine tatsächliche Auswahl alter oder teilweise aufgebauter Ergebnisse im normalen, exklusiven Scanpfad wurde nicht nachgewiesen.**

Eine zusätzliche synthetische Probe liefert beim Polling künstlich `FAILED` und stellt vor dem anschließenden Completion-Lesen Erfolg zu. Die Anwendung verwirft dann die Ergebnisse. Das illustriert getrennte Beobachtungen, ist aber keine belegte normale Interleaving-Folge: Der reguläre Core-Timeout liegt bereits hinter der Anwendungsdeadline. Daraus wird hier kein weiterer Feldfehler abgeleitet.

## Reconnect, Fallback und andere Komponenten

Der reguläre automatische Fallback setzt `WIFI_ALL_CHANNEL_SCAN` und `WIFI_CONNECT_AP_BY_SIGNAL` und ruft `WiFi.begin(ssid,password)` auf (`NetworkManager.cpp:36–42,522–534`). Der installierte Core erzeugt eine neue, genullte Konfiguration; ohne BSSID setzt er `bssid_set=0`, BSSID-Bytes=0 und Kanal=0 (`WiFiSTA.cpp:86–108,241–268`, `WiFiSTA.h:51`). **Eine unabsichtlich erhaltene BSSID ist bei erfolgreicher Konfigurationsübernahme dieses Pfads nicht belegt.** Bei einem API-Fehler vor Übernahme kann die alte Konfiguration bleiben; der NetworkManager prüft die Rückgabe nicht.

Der Fallback versucht stärkere zulässige APs zuerst, kann nach deren Fehlschlag aber einen schwächeren verwenden. Das ist zulässiges Treiberverhalten. [IDF: AP-Sortierung](https://docs.espressif.com/projects/esp-idf/en/v4.4.7/esp32/api-guides/wifi.html#station-basic-configuration) Anschließend gibt es keinen speziellen Optimierungslauf: nur die normale −70-dBm-Logik, den vorhandenen Cooldown und gegebenenfalls die weiterhin gesperrte Scanablage.

Andere Komponenten setzen keine Kandidaten-BSSID, können den Verlauf aber beeinflussen:

- `src/app/GatewayConnectionManager.cpp:132–139` fordert nach wiederholten TCP-Fehlern einen WLAN-Reset an; Schwelle 9 in `include/config/Config.h:106`. Das kann einen laufenden Scan abbrechen. Der Roaming-Schutz `:53–60` gilt nur vor dem ersten Gateway-Aufbau; eine bestehende Gateway-Verbindung kann während späterer Scans weiterarbeiten und Fehler sammeln.
- `include/network/NetworkManager.h:16`: `isRoaming()` bedeutet nur „AP-Auswahl aktiv“. Es umfasst weder den anschließenden Verbindungsversuch noch jede ausstehende Bereinigung. Andere Komponenten bekommen somit keinen vollständigen WLAN-Übergangszustand.
- `src/network/WifiSetupPortal.cpp:15` wechselt zu AP-Modus, wird aber im regulären Start nur ohne gespeicherte Credentials aktiviert (`src/app/FermentationSensorApplication.cpp:92–101`). Kein belegter paralleler Eingriff in die normale STA-Auswahl.
- Sensoren, HTTP-Konfiguration und RemoteLogger wählen keine BSSID. Sie teilen jedoch den Hauptloop mit dem NetworkManager. Netzwerk-/Gateway-/Logger-Arbeit kann dessen nächsten Aufruf und Sensorabfragen verzögern (`FermentationSensorApplication.cpp:106–147`).

## Tests: Ergebnisse, Aussagekraft und fehlende Fälle

Ausgeführt, ohne Bytecode-Dateien im Repository anzulegen:

```sh
PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s tests -p 'test_wifi*.py' -v
PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s tests -p 'test_network*.py' -v
PYTHONDONTWRITEBYTECODE=1 python3 scripts/check_build_versions.py
```

**43 WLAN-Tests und 38 Netzwerk-Tests erfolgreich, insgesamt 81.** Darin: 32 echte NetworkManager-Verhaltensszenarien mit Host-WiFi-Double, acht statische WLAN-Checks und drei Setup-Checks. Kein Firmware-Neubuild und kein Hardwaretest; für die unveränderten Quellen wurde kein zusätzlicher Build mit möglicher Paketauflösung benötigt.

Die vorhandenen Verhaltenstests sind nützlich für RSSI-Filter, Hysterese, Cooldown, Erhalt der Verbindung, Wiederherstellung, Retry und verspätete Scan-Ergebnisse. Sie bilden den Core aber nur teilweise ab (`tests/test_wifi_roaming_behavior.py`):

- `:86–90,131–141`: Disconnect und gezielter Connect ändern den Status sofort; automatische Verbindung scheitert immer. Assoziation, DHCP, Eventtask und erfolgreicher Fallback fehlen.
- `:68–72`: Modus, Scanmethode und Sortierung sind wirkungslos; kein STA-Konfigurationsspeicher, keine Prüfung von `bssid_set` und keine Persistenz.
- `:112–129`: Scan-Abschluss und Stop sind manuell gesteuert; Stop kann nie fehlschlagen. Keine native Ergebnisabholung, Speicherknappheit oder realen Scanparameter.
- `:75–82`: Ergebnisindizes sind `int` statt `uint8_t`.
- `:206,409`: Zeitüberlauf nutzt Host-`unsigned long`. Der Test läuft über die Host-Typgrenze; er ist kein ausdrücklich auf 32-Bit-ESP32-Millis fixierter Test.
- `tests/test_wifi_roaming.py:49–50` beweist lediglich das Vorhandensein von `setAutoReconnect(false)`, obwohl sein Name Race-Freiheit behauptet.
- Die Gateway-Hosttests ersetzen den NetworkManager durch ein einfaches Double (`tests/support/gateway_harness.py:20–28`). Das Zusammenspiel beider realer Zustandsmaschinen wird nicht getestet.

Temporäre Zusatzproben verwenden den unveränderten Produktions-NetworkManager und erweiterte Kopien der bestehenden Doubles. Ausführung: `PYTHONDONTWRITEBYTECODE=1 python3 /tmp/fermentation-wifi-analysis/probe.py`. Alle sieben Assertions-Szenarien reproduzierten das jeweils beschriebene Verhalten; die künstliche Polling-/Callback-Kombination ist ausdrücklich nur eine synthetische Robustheitsprobe. Die Dateien unter `/tmp` sind Diagnoseartefakte, keine neuen Repository-Tests.

Priorisierte Ergänzungen für eine spätere Implementierung:

| Priorität | Fehlendes Szenario / erwartete Prüfung |
| --- | --- |
| P1 | Initialer Mehr-AP-Scan mit unsortierten Ergebnissen; Ziel-BSSID bis zur späteren Assoziation/DHCP-Bestätigung verfolgen |
| P1 | Erfolgreicher Fallback auf schwächeren AP; alte BSSID wird gelöscht; spätere Optimierung je nach festgelegter Policy |
| P1 | Permanenter Eventverlust bei verbundener und getrennter Station, einschließlich kontrolliertem Reset und Fehler von `scan_stop()` |
| P1 | Verzögerter Disconnect, altes `CONNECTED`, falsche Ist-BSSID und fehlgeschlagene Zielassoziation; Wiederherstellung bleibt korrekt |
| P1 | Stärkster AP dauerhaft nicht nutzbar, schwächerer AP nutzbar; begrenzte Wiederholungen und Kandidatenfortschritt |
| P1 | Reale Core-Konfigurationsübergabe: vollständig initialisierte Scanparameter, `bssid_set`, Kanal und native Fehlercodes |
| P2 | Interner erster Core-Reconnect trotz Auto-Reconnect=false; Scan während Verbindungsaufbau |
| P2 | Abschluss vor Deadline, Loop erst danach; tatsächliche Abschlusszeit und Ergebnisalter unterscheiden |
| P2 | Verborgene SSID, unterschiedliche Authentifizierung, Kanalwechsel, 12/13 und Länderinformation |
| P2 | Reale NetworkManager-/Gateway-Zustandsmaschinen gemeinsam, Reset während Roaming/Scan |
| P2 | Echte parallele Eventverarbeitung; doppelte/fremde Events, fertiger Fremdscan und Ressourcenfehler |
| P3 | Expliziter 32-Bit-Millis-Überlauf und mehr als 255 Scan-Ergebnisse |

## Logging und Diagnose am betroffenen Gerät

Vorhanden sind Zeitstempel und Auswahlgrund, Scanversuch, Dauer, Fehler/Timeout/Stop/Discard, passende Kandidaten mit BSSID/Kanal/RSSI, Auswahlentscheidung, Fallback-Grund und Verbindungsdaten. RSSI wird alle 30 Sekunden ausgegeben. Das reicht im lokalen seriellen Log bereits für folgende Einordnung:

| Beobachtung | Wahrscheinlicher Pfad |
| --- | --- |
| Kein Scan, RSSI dauerhaft −69 oder besser | F1 / aktuelle Policy |
| `SCAN_TIMEOUT` oder Abbruch, danach nie `SCAN_DISCARDED`, keine weiteren Starts | F2; fehlendes/nie verarbeitetes Event untersuchen |
| Wiederholtes `SCAN_RESULT result=-2` | Start-/Corefehler; nativer Fehlercode fehlt, F5/F6 prüfen |
| Immer dieselbe Ziel-BSSID, alle zehn Sekunden Verbindungsfehler | F4 |
| Gewählte und nachfolgend tatsächlich verbundene BSSID verschieden | F3, Fallback oder anderer dazwischenliegender Verbindungsversuch; vollständige Reihenfolge prüfen |
| `WIFI_CONNECT_FALLBACK` und danach guter, aber nicht bester RSSI | Zulässiger Fallback plus F1; gegebenenfalls F2 |

**Remote-Logs verlieren gerade die AP-Identität:** `src/network/SerialLogger.cpp:48–52` redigiert jede Zeile mit `ssid`; auch `bssid` enthält diese Zeichenfolge. Kandidaten-, Auswahl-, Connect- und vollständige Verbindungsdiagnosen werden dadurch remote durch einen Platzhalter ersetzt. Die lokale Hardwareausgabe erfolgt davor (`:18–23`) und bleibt vollständig. Erweiterter Debugmodus hebt diese Redigierung nicht auf.

Weitere Lücken: kein Soll-/Ist-Vergleich, keine Verbindungsversuchsgeneration, keine Callback-Zeit/Scan-Kennung, kein genauer Disconnect-Reason in Anwendungslogs, keine native Startfehlernummer und keine Dauer der Bereinigungssperre. `KEEP_CURRENT no_better_ap` unterscheidet gleiche BSSID, zu kleinen Gewinn und erholten Live-RSSI nicht. `WiFiGeneric.cpp:1062` besitzt zwar einen nativen Reason-Log auf Warnstufe, die lokale SDK-Voreinstellung steht aber auf Error (`tools/sdk/esp32s3/qio_qspi/include/sdkconfig.h:98–99`; kein höherer `CORE_DEBUG_LEVEL` in `platformio.ini`).

Vorhandene `SLOW_LOOP`-Messung verwenden, aber deren Attribution beachten: `NetworkManager.update` umfasst in der Anwendung auch `RemoteLogger.update()` bis zur Messung von `wifiMs` (`FermentationSensorApplication.cpp:115–126`). Ein dort hoher Wert beweist allein keine langsame WLAN-Scan-API.

Für eine spätere Diagnose innerhalb des NetworkManager bieten sich begrenzte Ereignisdatensätze an: Scan-/Verbindungsnummer, Start-/Abschluss-/Verarbeitungszeit, nativer Rückgabecode, aktueller AP-Datensatz, Soll-/Ist-BSSID sowie Restzeit von Intervall und Cooldown. Keine Logausgabe oder Ergebnisarbeit im Eventhandler. Die bestehende Remote-Redigierung bleibt zu respektieren; für vollständige BSSID-Diagnose zunächst seriell erfassen.

## Offene Hardwarefragen und Abnahme einer späteren Lösung

Noch zu klären sind: tatsächlich geflashte Firmware/Core-Version; RSSI am Sensor statt am Telefon; BSSIDs, Kanäle und 2,4-GHz-Erreichbarkeit aller betreffenden APs; versteckte SSID; identische Sicherheits-/Zugangseinstellungen; Länderinformation; AP-Steering oder Ablehnungen; Zeitpunkt und Existenz der Scan-Events; tatsächliche native Fehlercodes sowie minimale/funktionierende Scan-Zeitbudgets. Der stärkste Funkpegel muss nicht den besten Netzwerkpfad liefern.

Eine aussagekräftige Hardwareabnahme verwendet zwei kontrollierte APs derselben SSID: zunächst beide vor dem Boot verfügbar, anschließend den stärkeren erst später verfügbar machen; RSSI ober- und unterhalb von −70 sowie Gewinne von 9/10/20 dB vergleichen. Getrennt prüfen: unzugänglicher stärkster AP, natürlicher Verbindungsverlust, fehlgeschlagener Wechsel und Wiederherstellung. Gleichzeitig lokale Scan-/BSSID-Logs und vorhandene Sensor-/Loop-Zeiten erfassen. Diese Versuche wurden hier nicht durchgeführt.

Die spätere Lösung sollte auf NetworkManager und seine Tests beschränkt bleiben. Keine zusätzlichen Tasks, keine Warteschleifen und keine regelmäßigen Disconnects zur AP-Suche. Vorrang haben bestätigte Verbindungsergebnisse, Fortschritt nach Fehlern und deterministische Scanparameter. Regelmäßige Scans verursachen weiterhin Funkunterbrechungen ohne zwingenden Assoziationsverlust; große Ergebnislisten, serielle Ausgabe und native API-Aufrufe haben keine harte Laufzeitgarantie. Statische RAM-/Flash- und reale Sensorlatenzänderungen lassen sich erst an einer konkreten Implementierung messen; aus dieser Analyse werden keine unbelegten Performancewerte abgeleitet.
