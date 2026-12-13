# Fix 05-2 – Asynchroner WLAN-Scan

## Geprüfte API und geänderte Dateien

Geprüft wurde das installierte Arduino-ESP32-Paket
`4.20017.260907+sha.dcc1105b` (Core 2.0.17, ESP-IDF 4.4.7), insbesondere
`WiFiScan.cpp/.h` und die Ereignisverarbeitung in `WiFiGeneric.cpp`.
`scanNetworks(true, true)` startet ohne die bisherige 10-Sekunden-Warteoperation;
`scanComplete()` meldet laufend (-1), fehlgeschlagen (-2) oder die Trefferzahl.
`scanDelete()` löscht ausschließlich Ergebnisse, nicht den laufenden Scan.
Der Core kann bei seinem eigenen Timeout das SCANNING-Bit löschen, obwohl eine
Abschlussmeldung noch nicht verarbeitet ist; ein negativer Status allein genügt
also nicht als Freigabe für einen neuen Scan.

Geändert:

- `include/network/NetworkManager.h`: Scanstatus, Startzeit, atomarer Abschlussstatus
  und Kennung des registrierten Eventhandlers.
- `src/network/NetworkManager.cpp`: asynchroner Start, Polling, Deadline,
  SDK-Abbruch, Bereinigung verspäteter Ergebnisse und Reconnect während Bereinigung.
- `tests/test_wifi_roaming.py`: synchrone Erwartungen durch asynchrone ersetzt.
- `tests/test_wifi_roaming_behavior.py`: bisherige Doubles und alle 20 Szenarien
  aus Fix 05-1 erhalten und um zwölf asynchrone Szenarien erweitert.
- `docs/fix-05-2-asynchronous-wifi-scan.md`: dieser Bericht.

Keine Abhängigkeiten, Sensorlogik, Protokolle oder anderen Fixes verändert.
Vorherige Änderungen und der vorhandene Git-Index bleiben erhalten.

## Zustandsübergänge

| Zustand | Verarbeitung in update() |
| --- | --- |
| Auswahl angefordert | Bestehende 500-ms-Vorlaufzeit abwarten, ohne Schleife oder Trennung einer verbundenen Station. |
| Scan gestartet | Genau ein `scanNetworks(true, true)`; keine Ergebnisverarbeitung im Startaufruf. |
| Scan läuft | Ein nicht wartendes `scanComplete()` pro Update; weitere Scananforderungen starten keinen zweiten Scan. |
| Abschluss bestätigt | Erst nach Core-Abschlussmeldung und fertigem Scanstatus Ergebnisse auswerten, anschließend freigeben. |
| Fehler | Bestehende Retry-/Fallback-Logik; bei verbundener Station Verbindung behalten. |
| Timeout/Abbruch | Scan mit `esp_wifi_scan_stop()` stoppen und Ergebnisse dauerhaft für Auswahl sperren. |
| Bereinigung ausstehend | Keine neue manuelle Scanrunde. Alte Abschlussmeldung abwarten, Ergebnisse ausschließlich verwerfen und freigeben; danach Scans wieder zulassen. |

Der Eventhandler setzt nur einen atomaren Abschlussstatus auf dem **bereits
vorhandenen Core-Eventtask**. Ergebniszugriff, AP-Auswahl, Diagnose und Freigabe
bleiben im Hauptloop. Es wird kein zusätzlicher FreeRTOS-Task erzeugt. Der
Eventhandler wird nur einmal registriert und beim Destruieren abgemeldet.

## Timeout, Ressourcen und verspätete Ergebnisse

Anwendungsdeadline: **5000 ms ab Start**, unsigned-Zeitdifferenzen erhalten das
Verhalten über `millis()`-Überlauf hinweg. Auch ein bereits fertiges Ergebnis wird
verworfen, wenn es erst nach Ablauf der Deadline verarbeitet werden kann.

Nach Timeout oder kontrolliertem Reset wird der SDK-Scan einmal gestoppt. Erst
wenn die alte Core-Abschlussmeldung eingetroffen ist, gibt der Loop die Ergebnisse
mit `scanDelete()` frei und öffnet den Scanplatz wieder. Ein später gemeldeter
stärkerer AP aus diesem abgebrochenen Scan löst keinen Wechsel aus. Damit kann ein
spätes Ereignis nicht versehentlich zur nächsten Scanrunde gehören. Erfolgreiche
und mit Ereignis abgeschlossene fehlgeschlagene Scans werden ebenfalls bereinigt.

Dieses Vorgehen folgt dem [ESP-IDF-4.4.7-Vertrag für Scan-Abschlussereignisse](https://docs.espressif.com/projects/esp-idf/en/v4.4.7/esp32/api-guides/wifi.html#wifi-event-scan-done):
Auch ein gestoppter Scan erzeugt eine Abschlussmeldung; interne Scans beim
Verbindungsaufbau erzeugen diese dagegen nicht. Der Arduino-Core übernimmt in
seinem Abschlusshandler bereits die SDK-Ergebnisabholung; der Anwendungshandler
wird danach aufgerufen.

Bei tatsächlich fehlender Verbindung darf die bestehende automatische
Verbindungsauswahl nach der Retry-Frist von 1500 ms weiterlaufen, auch wenn die
alte Abschlussmeldung noch aussteht. Weitere manuelle Scans bleiben dabei
gesperrt. Nach erneutem Verbindungsfehler bleibt der bestehende
10-Sekunden-Verbindungs-Backoff erhalten.

Alle bisherigen Diagnosekategorien bleiben erhalten, insbesondere
`WIFI_AP_SELECTION_STARTED`, `WIFI_AP_SCAN_WAIT/STARTED/RESULT/COMPLETE`,
`WIFI_AP_CANDIDATE`, Auswahl-/Keep-Current-, Retry-/Give-Up- und Connect-Meldungen.
Der Modus wird als `asynchronous` ausgegeben; neu sind Timeout-, Stop-, Busy- und
Discard-Diagnosen. Die Result-Diagnose behält Ergebnis und Dauer auch bei Fehlern.

## Fix 05-1 bleibt erhalten

Unverändert: -70-dBm-Schwelle, 60-s-Suchintervall, mindestens 10 dB Verbesserung,
300-s-Wechsel-Cooldown, verbundene Suche, erneuter Live-RSSI-Vergleich nach Abschluss,
Filterung nach SSID und anderer BSSID, gezielte BSSID/Kanal-Verbindung sowie
Wiederherstellung des vorherigen APs nach fehlgeschlagenem Wechsel. Echter
Verbindungsverlust während des Scans führt nach dessen Abschluss zur normalen
Reconnect-Auswahl statt zu einer Roaming-Entscheidung über eine funktionierende
Verbindung.

## Validierung und Ressourcen

- `python3 -m unittest discover -s tests -p 'test_wifi_roaming*.py' -v`:
  **40/40 erfolgreich** (acht Architekturprüfungen, 20 bisherige und zwölf neue
  Verhaltensszenarien). Die neuen Fälle prüfen 1000 fortlaufende Updates ohne
  Uhrfortschritt innerhalb des Aufrufs, Wiederholungsanforderungen, Ergebnis vor
  Callback, Abschlussfehler, asynchrone Retry-Folge, Timeout/Überlauf, verspätete
  attraktive Treffer, Ablauf gleichzeitig mit Abschluss, fehlendes Ereignis mit
  Reconnect-Fallback, Verlust während laufendem Scan, Reset-Abbruch und bereits
  belegten Scanplatz. Ressourcen werden vor/nach der alten Abschlussmeldung geprüft.
- `python3 -m unittest discover -s tests -p test_network_recovery.py -v`:
  **8/8 erfolgreich**.
- Gesamtsuite: vorher **286 Tests, 2 Failures, 0 Errors**; nachher
  **298 Tests, dieselben 2 Failures, 0 Errors**. Fehlgeschlagene Testnamen exakt
  verglichen: bekannte Pinbelegung und Stop-/Temperature-Cancellation unverändert.
- `pio run -e nanoesp32`: **SUCCESS**.
- RAM: **61924 → 61940 Byte**, +16 Byte statisch, 18,9 %.
- Flash: **874697 → 876733 Byte**, +2036 Byte, 27,9 %.
- `git diff --check`: erfolgreich. Kein Commit, Push oder Git-Historieneingriff.

Die Registrierung im vorhandenen Core-Callback-Verzeichnis und dessen dynamische
AP-Ergebnisablage sind im statischen RAM-Wert nicht vollständig enthalten; die
bisherige Core-Ergebnisallokation bleibt bestehen. Alle Anwendungs-Scanflags sind
fest begrenzt. Keine Warteschleifen, delay()-Aufrufe oder zusätzlichen Tasks ergänzt.

## Verbleibende Risiken

Funk-Scans können den Datendurchsatz trotz erhaltener Assoziation verringern.
SDK-Aufrufe und serielle Diagnose sind kurze synchrone Operationen ohne harte
Echtzeitgarantie. Ergebnisfilterung und Ausgabe der Kandidaten erfolgen weiterhin
in einem Update und können bei vielen Treffern dessen Laufzeit erhöhen.

Falls der Core entgegen seinem Ereignisvertrag eine Abschlussmeldung dauerhaft
verliert, bleibt der manuelle Scanplatz vorsichtshalber gesperrt. Der Loop und der
normale Verbindungs-Fallback bleiben nutzbar; es wird kein neuer Scan gestartet,
der später alte Ergebnisse übernehmen könnte. Der tatsächliche maximale Aufwand
von SDK-Abbruch/Result-Verarbeitung, Heapbedarf und Loop-Latenzen wurden nicht auf
Hardware gemessen. Keine Uploads oder Tests mit realen APs durchgeführt.
