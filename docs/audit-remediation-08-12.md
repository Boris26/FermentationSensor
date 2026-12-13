# Audit-Nachbearbeitung: Fixes 08–12

Arbeitsstand: lokale Änderungen auf Basis von `408698b`, einschließlich der bereits
vorhandenen uncommittierten Fixes 05-1, 06 und 07. Kein Commit, Push, Reset, Stash
oder Änderung der Git-Historie. Bestehende IDE-Änderungen werden nicht bearbeitet.
Fix 04 (Pins) und Fix 13 (Netzwerksicherheit) sind ausdrücklich zurückgestellt.

## Ausgangslage und Aufgabenverteilung

- Hosttests vor Änderungen: **250 Tests, 9 Failures, 20 Errors**.
- Letzter geprüfter Firmware-Ausgangsstand: **61892 Byte RAM, 872329 Byte Flash**.
- Agent 1 `controller`: Sequenzprüfung, Verbindungsgeneration und Fail-Safe für
  Fix 08/09; eigene neue Verhaltenstests.
- Agent 2 `json`: vollständiger begrenzter JSON-Parser und Einbindung für Fix 10.
  Zunächst Analyse/Vorbereitung; ServerClient-Änderungen erst nach Übergabe.
- Agent 3 `tests`: vorhandene Tests, Host-Stubs und Sequenzallocator-Hosttrennung
  für Fix 11; abschließende Anpassung der Parser-Testfassaden.
- Agent 4 `build`: genaue Versionen, Manifest, Versionscheck und Anleitung für Fix 12.
- Hauptagent: Dateiverantwortung, fachliche Integration, Diff-/Protokollprüfung und
  abschließende normale/saubere Builds sowie vollständige Hosttests.

Vier spezialisierte Subagents wurden eingesetzt. Die drei verfügbaren
Subagent-Parallelplätze erforderten einen gestaffelten Start: Agent 2 beendete
seine erste Analyse, bevor Agent 3 startete; spätere Parser-Arbeit nutzt wieder
freigewordene Plätze. Keine gleichzeitigen Änderungen am ServerClient.


## Fix 08 – FIXED: Sequenzen der Regelzustände

`TEMPERATURE_CONTROL_STATE` benötigt entsprechend dem geprüften Gateway-Vertrag
`controlEnabled`, `targetTemperature` (Zahl oder null) und eine UInt32-`sequence`.
Innerhalb eines Sockets werden ausschließlich größere Sequenzen übernommen.
Veraltete und doppelte Nachrichten verändern weder Freigabe noch Empfangszeit
und können damit die TTL nicht verlängern. Explizite Sequenz 0 bleibt als UInt32
zulässig; ein fehlendes Feld ist davon verschieden und wird abgelehnt.
Die neue Socket-Generation darf wieder mit kleinen Sequenzen beginnen.

Dateien: `include/control/TemperatureControlState.h`,
`include/control/TemperatureController.h`, `src/control/TemperatureController.cpp`,
`include/network/ServerClient.h`, `src/network/ServerClient.cpp`.
Neue Tests: `tests/test_temperature_control_safety.py`, Sequenz-/Schemaprüfungen in
`tests/test_json_protocol.py`. Geprüft: 10 → 9 → 10 → 11, spätere alte Heizfreigabe,
Duplikat-TTL, fehlende Sequenz, explizite 0 und neuer Socket mit kleiner Sequenz.

Risiko: Sequenzbarriere ist bewusst pro Verbindung und nicht persistent. Der
Gateway muss weiterhin seine dokumentierte wachsende Socket-Sequenz liefern.

## Fix 09 – FIXED: Alte Heizfreigaben verwerfen

Ein interner Generationszähler identifiziert erfolgreiche Socket-Verbindungen;
dieses Feld wird nicht über das Protokoll übertragen. Die Application synchronisiert
Generation und Verbindungs-/Registrierungsstatus **vor** der Zustandsübernahme.
Disconnect, Registrierungsverlust oder Generationswechsel leeren die Freigabe
und setzen die simulierte Heizanforderung AUS. Ein neuer Socket allein reicht
nicht zum Wiedereinschalten; eine neue gültige Freigabe ist erforderlich.

Zusätzliche Datei: `src/app/FermentationSensorApplication.cpp`. Weitere Dateien
wie Fix 08. Dieselben 13 Controller-Verhaltenstests prüfen auch kurze Reconnects
innerhalb der alten TTL, fehlende neue Freigabe, gültige neue Freigabe,
Generationssprung ohne beobachteten Down-Tick, Ablauf und `millis()`-Überlauf.
Der bestehende Serial-Aktor bleibt ausschließlich **Shadow Mode**.

Integrationsentscheidung: Sud-/Session-Reset invalidiert den aktuellen Zustand,
behält aber innerhalb desselben Sockets die Sequenzbarriere. Das verhindert, dass
nach Fix-07-Reset ein altes Paket wieder gültig wird. Erst ein neuer Socket setzt
die Barriere zurück. Die persistente Messungssequenz bleibt unberührt.

## Fix 10 – FIXED: Vollständiges, begrenztes JSON

Gemeinsamer Parser `include/network/BoundedJson.h` und
`src/network/BoundedJson.cpp`; eingebunden in `ServerClient.cpp/.h` und
`ConfigHttpServer.cpp`. Keine neue Bibliothek oder Abhängigkeit.

- Vollständige Dokumentgrammatik und Abschlussprüfung; Feldreihenfolge beliebig.
- Typisierte Zugriffe auf das jeweils richtige Objekt; verschachtelte Schlüssel
  können keine Root-Pflichtfelder ersetzen.
- Doppelte Schlüssel werden in jedem Objekt abgelehnt, auch bei Escape-/Unicode-Aliassen.
- UTF-8, Escapes und Surrogatpaare werden validiert. Numerische Konvertierung ist
  auf endliche Werte begrenzt; UInt32-Felder akzeptieren keine Strings, Booleans,
  negativen Zahlen, Float-/Exponentialschreibweise oder Überläufe.
- HTTP-Konfiguration wird erst nach kompletter Syntax-, Typ- und Domänenprüfung
  übernommen. Auch Gerätenamen nutzen vollständige Dokumentprüfung. Die bestehende
  verschachtelte POST-Struktur und das Trimmen von Gerätenamen bleiben erhalten.
- Fehlgeschlagene Nachrichten verändern keine Zuordnung, ACKs, Control-Sequenz
  oder Empfangszeit. Unbekannte zusätzliche Felder bleiben wie zuvor toleriert.
- HTTP-Ausgaben escapen auch Steuerzeichen, die ein gültiger JSON-String enthalten kann.

Grenzen: 256 Byte WebSocket, 2048 Byte HTTP, 128 Tokens, Container-Tiefe 8.
Der Dokumentpuffer belegt auf ESP32 **1040 Byte**, ein Value-View 8 Byte.
Die Zahlenkonvertierung unterstützt die gesamte Dokumentgröße mit festem
2049-Byte-Scratchpuffer; eine zunächst vorgesehene zusätzliche 64-Zeichen-Grenze
wurde bei der Schlussprüfung als unnötige Kompatibilitätsgrenze entfernt.
Gemessener Compiler-Stackframe für `Value::number`: 2096 Byte. Zahlenkonvertierung
und Parser-Rekursion laufen nacheinander; diese Maxima werden nicht gleichzeitig
addiert. Die Gerätenamen-Decodierung verwendet höchstens 2049 Byte. Das bleibt
bei statischer Aufrufkettenprüfung unter dem 8192-Byte-Loop-Stack; Hardware-High-Water-
Messungen fehlen. Es gibt keine dynamischen JSON-Dokumente oder neuen IO-Wartepfade.

Neue Tests: `tests/test_bounded_json.py` **9/9**,
`tests/test_json_protocol.py` **12/12**. Enthalten sind abgeschnittene Dokumente,
`trueXYZ`, falsche Typen/fehlende Felder, verschachtelte und doppelte Schlüssel,
Unicode-Aliasse, Größen-/Token-/Tiefengrenzen, fehlende NUL-Terminierung,
Reihenfolge, bestehende Nachrichten und Konfigurationsformen sowie lange gültige
Zahlen bis 2048 Byte. Sequenz- und Generationsprüfungen von Fix 08/09 sind integriert.

Risiko: eigener kleiner Parser statt externer Bibliothek; adversariale und erzeugte
Dokumente sind getestet, ein formaler Parser-Beweis und Hardware-Stackprofil fehlen.
Das bestehende ungesicherte HTTP/WebSocket-Netzwerk bleibt Fix 13.

## Fix 11 – PARTIAL: Testinfrastruktur repariert, fachliche Fehler bleiben sichtbar

27 der 29 bisherigen Failure-/Error-Fälle wurden durch korrekte Architekturpfade
und Host-Abhängigkeiten behoben. Der Sequenzallocator enthält Arduino/SerialLogger
nur unter `ARDUINO`. Print-/Stream- und SerialLogger-Teststubs sind explizite
Host-Fassaden. Gateway-Auswahl/-Retry und Wartungskonsole führen nun Produktivcode
mit kontrollierter Uhr, Netz- bzw. Speicher-Doubles aus. Keine Tests gelöscht,
pauschal deaktiviert oder mit `expectedFailure` versehen.

Produktion: ausschließlich `src/network/MeasurementSequenceAllocator.cpp`.
Neue Hilfen: `tests/support/gateway_harness.py`,
`tests/support/arduino/Arduino.h`, `tests/support/arduino/SerialLoggerStub.cpp`.
Angepasste vorhandene Tests:
`test_pressure_bubble_detector.py`, `test_fermentation_start.py`,
`test_pressure_diagnostics.py`, `test_network_architecture.py`,
`test_network_disconnect_diagnostics.py`, `test_measurement_stop.py`,
`test_temperature_transmission_policy.py`, `test_measurement_runtime_state.py`,
`test_requested_temperature.py`, `test_assignment_reconnect.py`,
`test_storage_maintenance.py`, `test_sensor_config.py`, `test_nano_esp32_port.py`,
`test_measurement_assignment.py`, `test_measurement_outbox.py` (jeweils unter `tests/`).

Verbleibende, weiterhin aktive Fehler:

1. `test_initial_session_measurement.InitialSessionMeasurementTests.test_stop_cancels_unconsumed_request`:
   Stop löscht den Initialversand-Status, ruft aber nicht die von diesem Test
   geforderte Immediate-Cancellation auf. Der aktuelle Cancel-Aufruf würde auch
   eine unabhängige On-Demand-Konvertierung verwerfen, die laut anderem bestehenden
   Vertrag erhalten bleiben muss. Diese fachliche Scheduler-/Cancellation-Frage
   wird weder durch schwächere Assertions noch durch eine ausschließlich für den
   Test eingefügte Produktivcodeänderung verdeckt. TemperaturSensor/Scheduler aus
   Fix 03 bleiben unverändert; zur vollständigen Behebung ist eine getrennte
   fachliche Cancellation-Lösung nötig.
2. `test_nano_esp32_port.NanoEsp32PortTests.test_documented_pin_mapping_and_led_recovery`:
   zurückgestellter Fix 04. Der gesamte Testmethodeninhalt ist unverändert und
   aktiv. Nur der davon getrennte Plattformtest wurde auf die exakte Version
   angepasst; Pin-Konfiguration und README wurden nicht geändert.

Es gab keine vorhandene CI-Konfiguration. Es wurde kein Sonderlauf eingerichtet,
der diese roten Tests ausblendet. Der vollständige Testbefehl liefert weiterhin
Exitcode 1, jetzt mit zwei fachlichen Failures und **null Ausführungsfehlern**.

## Fix 12 – FIXED: Exakte Build-Umgebung und Clean-Build

`platformio.ini` legt die tatsächlich installierten Versionen exakt fest:
Espressif32 **7.1.2**, Arduino-ESP32-Paket **4.20017.260907+sha.dcc1105b**,
DallasTemperature **4.0.6**, OneWire **2.3.8**, ArduinoHttpClient **0.6.1**.
Frameworkinterne WiFi/Wire/Preferences-Versionen folgen diesem Framework-Artefakt.
Auch Xtensa/RISC-V-Toolchains und die vorhandenen Upload-/Filesystem-/Debugtools
sind exakt festgelegt. Die direkte OneWire-Festlegung begrenzt DallasTemperatures
transitive Anforderung. Keine allgemeinen Updates durchgeführt.

Zusätzliche Dateien: `requirements-build.txt` (PlatformIO Core **6.2.0** und
vorhandene Python-3.12-Abhängigkeiten), `scripts/build-versions.json`,
`scripts/check_build_versions.py`, `scripts/enforce_build_versions.py`,
`docs/build-reproducibility.md`. Das vollständige Versionsverzeichnis und die
Neuinstallationsschritte stehen im Build-Bericht. SCons **4.41101.0** ist als
Core-Paket separat festgelegt. Die automatische Vorprüfung bricht Builds bei
abweichenden installierten Metadaten ab, einschließlich Framework-Build-Suffix;
Clean bleibt auch mit falschen/fehlenden Paketen möglich.

## Gesamtvalidierung und Ressourcen

- Vollständige Hostsuite: **286 Tests, 2 Failures, 0 Errors**. Gegenüber dem
  Ausgangsstand wurden keine fachlichen Tests ausgeblendet. Alle neuen Controller-
  und JSON-Prüfungen sowie die Verhaltensregressionen der Fixes 01–07 bestehen;
  die bereits zuvor rote Cancellation-Assertion bleibt wie oben offengelegt.
- Normale und saubere `nanoesp32`-Firmware-Builds: erfolgreich. Beide Läufe verwendeten
  `SOURCE_DATE_EPOCH=1797033600` unter gleichem Pfad/Git-Arbeitsstand. `.bin` und
  `.elf` sind bytegleich; dies belegt lokale Wiederholbarkeit, keinen unabhängigen
  oder plattformübergreifenden hermetischen Build.
- Statischer RAM: **61892 → 61924 Byte**, **+32 Byte**, 18,9 %.
- Flash: **872329 → 874697 Byte**, **+2368 Byte**, 27,8 %.
- Stack-/Heapbedarf ist in diesen statischen RAM-Zahlen nicht enthalten; Parser-
  Arbeitspeicher siehe Fix 10. Offene Hardware-Messung der Reserven bleibt nötig.
- Versionsprüfung und `git diff --check`: erfolgreich.
- Bestehende Framework-GPIO- und OneWire-`#undef`-Warnungen bleiben unverändert;
  keine Anpassung von Fix 04 oder von Bibliotheksquellen.

Aufgelöste Integrationspunkte: serieller ServerClient-Handoff von Agent 1 an
Agent 2; Schutz der Monotonie/Generation bei Parserersatz; Erhalt der Sequenzbarriere
bei Sudwechsel; neue Parser-Linkabhängigkeit und passende Methoden-Fassaden in
bestehenden Tests; exakter Plattformname statt veralteter Textassertion; keine
neue JSON-Abhängigkeit, daher keine konkurrierende Bibliotheksauswahl.

Geprüfte frühere Kernkomponenten (RemoteLogger, TemperatureSensor, Aggregator-
Implementierung, NetworkManager, PressureSensor, SessionCoordinator, Transport,
Outbox und Pin-Konfiguration) sind gegenüber Taskbeginn unverändert. Änderungen
an gemeinsam genutzten Client-/HTTP-Pfaden wurden mit Zuordnungs-, Druck- und
Nachrichtenregressionen geprüft. Versionierte IDE-Dateien und alte Fix-/Audit-
Berichte sind unverändert; eine IDE-verwaltete ignorierte Workspace-Datei wurde
von den Agents weder bearbeitet noch zurückgesetzt.

Zusätzliche blockierende IO-Operationen wurden nicht eingeführt. JSON-Aufwand ist
nach Dokumentgröße, Tokenzahl und Tiefe begrenzt. Bereits bekannte synchrone
Operationen aus früheren Fixes (z.B. WLAN-Scan, kurzer TCP-Connect und Drucktreiber-
Wartezeit) sind davon nicht behoben; Scan-Asynchronisierung bleibt separat.

Nicht verifiziert: reale Hardware-/Aktor-Latenzen, Loop-Stack-High-Water und Heap
unter Last, Funk-/Reconnect-Verhalten am Nano ESP32 sowie unabhängige Neuinstallation
des vollständigen Toolchainsatzes. Es gab keinen Firmware-Upload und keine Requests
an reale Geräte, keinen BeerDataStore-Eingriff und keine Git-Historienänderung.

Schluss-Hashes (normaler und sauberer Build identisch):

- `firmware.bin`: `3e0b3958848b41b26cb2a367fd6bf00a1f6f8a8307eea4b674c35502943d2b7d`
- `firmware.elf`: `417cc5074441e5980e1d0265fc6f68657093df032496e8e0031a0ea356bfe9d2`
