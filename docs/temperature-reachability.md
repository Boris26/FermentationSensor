# Erreichbarkeit und Messwertstatus der Temperatursensoren

## Ursache

Die Firmware hielt eine zuvor gefundene ROM-Adresse im Scan-Cache und zeigte
den Sensor bis zum nächsten Scan als vorhanden an. Ein OneWire-Reset meldet
die Presence aller Slaves gemeinsam. Bei zwei Sensoren kann der andere Sensor
die Presence liefern, obwohl die anschließend adressierte ROM fehlt.
Die neue Erreichbarkeitsprüfung folgt im `Search ROM` ausschließlich den 64 Bits
der gespeicherten Adresse. Eine beantwortete Suche muss bis zum letzten Bit
passen. [1-Wire-Suchalgorithmus](https://www.analog.com/en/resources/technical-articles/interfacing-the-ds18x20ds1822-1wire-temperature-sensor-in-a-microcontroller-environment.html)

`CONVERSION_BUSY_NOT_OBSERVED` bedeutet, dass nach `Convert T` im
100-ms-Beobachtungsfenster kein Low-Slot erkannt wurde. Die Firmware prüft
sofort und danach frühestens alle 2 ms, insgesamt bis zu viermal. Ein
fehlender Slave, eine ausgebliebene Antwort auf den Befehl oder ein verpasstes
Busy-Signal können zum selben Fehlercode führen. Das Verhalten wurde sowohl
mit abgezogenem Sensor als auch mit einem reagierenden Sensor ohne Busy-Signal
im Bus-Simulator reproduziert. Die elektrische Ursache am betroffenen
Biersensor ist offen. Der Treiber gibt bei diesem Fehler keinen Messwert frei
und hält den Bus weiterhin für die gesamten 750 ms reserviert. [DS18B20-Datenblatt](https://www.analog.com/media/en/technical-documentation/data-sheets/ds18b20.pdf)

## Verhalten

- **Erreichbarkeit.** Eine gefundene ROM aus der Suche oder ein CRC-gültiges
  Scratchpad aus einer adressierten Lesung bestätigt den Sensor. Nach einem
  Konvertierungs-, Lese- oder CRC-Fehler kann die UI eine frühere Bestätigung
  als gecacht anzeigen. Nach 125 s ohne Bestätigung wechselt
  `CONNECTED` zu `UNKNOWN`. Der letzte vollständige Scan bleibt für die
  Diagnose sichtbar und wird nach 125 s als historisch gekennzeichnet.
- **Gezielte Prüfung.** Nach zwei Messfehlern in Folge prüft der Treiber die
  zugewiesene ROM frühestens alle 5 s. Zwei aufeinanderfolgende erfolglose
  ROM-Prüfungen setzen `DISCONNECTED`. Eine erfolgreiche Bestätigung setzt
  den Prüffehlerzähler zurück. Bei einem getrennten Sensor laufen die Prüfungen
  weiter. Eine Wiederverbindung veranlasst eine neue Messung. Die automatische
  Suche für noch unbelegte Rollen läuft frühestens 60 s nach dem letzten
  vollständigen Scan erneut. Das normale Messintervall bleibt 60 s.
- **Buszugriff.** Ein voller Scan bearbeitet pro Schleifendurchlauf höchstens
  einen Suchschritt. Eine gezielte Prüfung bearbeitet höchstens einen ROM-Pfad
  pro Durchlauf. Beide laufen außerhalb der laufenden Konvertierungsfolge.
  Sie verursachen nur die OneWire-Zeitschlitze der jeweiligen Transaktion.
- **Messwert.** Die Zustände reichen von `UNKNOWN` und `VALID` über
  Konvertierungs-, Lese-, CRC- und Wertefehler bis `STALE`. Zum Messfehler
  bleibt der genaue Fehlercode erhalten. Die API gibt den aktuellen Wert nur
  bei `VALID` aus. Sie führt den letzten gültigen Wert separat mit Zeitstempel
  und Alter. Das Alter verwendet `temperatureMeasurementMaxAgeMs` aus der
  bestehenden Konfiguration. Das gilt auch für Teilresultate eines verspätet
  abgeschlossenen Messzyklus. Die Zähler führen Messfehler und ROM-Prüffehler
  jeweils in Folge und als Gesamtzahl.
- **Web und Logging.** `GET /api/status` liefert die Werte je Rolle in
  `temperature.ambientHealth` und `temperature.beerHealth`.
  `reachabilityEvidence` gibt `CONFIRMED`, `CACHED` oder `NONE` an.
  Zeitpunkte ohne Ereignis sind `null`. Die HTML-Seite nutzt ausschließlich
  diese passiven Snapshots. Die Logkomponente `TemperatureSensor` meldet
  Erkennung, Wiederverbindung und wiederhergestellte Messungen auf INFO.
  Warnungen erscheinen bei Verlust, Veralten oder geändertem Fehlergrund.
  DEBUG zeigt Suchvorgänge und die Anzahl hoher Busy-Slots.
- **Heizregelung.** Die Regelung wertet den Biersensor-Snapshot aus und prüft
  das Alter zusätzlich selbst. `BEER_SENSOR_DISCONNECTED`,
  `BEER_SENSOR_NOT_CONFIGURED`, `BEER_MEASUREMENT_INVALID` und
  `BEER_MEASUREMENT_STALE` unterscheiden die vier Sperrgründe. Die
  Abschaltung hat Vorrang vor Mindestschaltzeiten. Der Außensensor und der
  letzte gültige historische Wert gehen nicht in die Heizanforderung ein.

## Verifikation

Der transaktionsbasierte OneWire-Hosttest prüft zwei gesunde Sensoren,
einzelne und wiederholte Konvertierungsfehler, CRC-Fehler bei erreichbarer
ROM, getrennte Ambient- und Biersensoren, gealterte Caches, Wiedereinstecken,
automatische Wiederaufnahme sowie das Ausbleiben von ROM-Prüfungen während
einer Konvertierung. Weitere Fälle prüfen überalterte Werte innerhalb eines
Messzyklus, die sofortige Heizabschaltung und die vier Sperrgründe.

Ein JavaScript-Test mit simulierten Statusantworten prüft die Felder für
beide Rollen, fehlende aktuelle Werte bei erhaltener Messhistorie,
Zeitstempel bei 0 ms und die Markierung eines alten Bus-Scans.

Der Firmware-Build für `nanoesp32` war erfolgreich. Von 372 Host-Tests
bestanden 371. Der bereits bekannte Test
`test_documented_pin_mapping_and_led_recovery` scheitert an der Abweichung
zwischen dokumentierter und implementierter Belegung von D3/D6. Die
elektrische Messung am realen OneWire-Bus steht aus.
