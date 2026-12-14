# FermentationSensor – Arduino Nano ESP32

Firmware für den **Arduino Nano ESP32** (ESP32-S3 / u-blox NORA-W106) mit Arduino Framework und PlatformIO. Dieses Branch-Target ist ausschließlich der Nano ESP32; weitere Boards werden nicht unterstützt.

## Build, Upload und Monitor

Die offizielle PlatformIO-Board-ID ist `arduino_nano_esp32`; das einzige Environment heißt `nanoesp32`.

```bash
pio run
pio run -e nanoesp32
pio run -e nanoesp32 -t upload
pio device monitor -b 115200
```

`ARDUINO_USB_MODE=1` und `ARDUINO_USB_CDC_ON_BOOT=1` aktivieren die native USB-CDC-Konsole. Upload und Monitor verwenden den USB-C-Anschluss des Boards.

## Pinbelegung

Die Belegung verwendet die standardmäßige **Arduino-Pinnummerierung** des Nano
ESP32. Die an `pinMode()` und `digitalWrite()` übergebenen Werte sind daher die
D-Pinnummern, nicht die rohen ESP32-GPIO-Nummern. In der ESP32-S3-Zuordnung des
Nano ESP32 sind dies:

| Funktion | Nano-Pin | ESP32-S3 GPIO | Hinweise |
|---|---:|---:|---|
| DS18B20 OneWire | D2 | GPIO5 | externer 4,7-kΩ Pull-up nach 3,3 V |
| Measurement/Pause Button | D3 | GPIO6 | Eingang mit internem Pull-up, Taster nach GND |
| Status LED | D4 | GPIO7 | externer Vorwiderstand |
| Sensor Error LED | D5 | GPIO8 | externer Vorwiderstand |
| Session LED | D6 | GPIO9 | externer Vorwiderstand |
| LWLP5000 SDA | A4/SDA | GPIO11 | Standard-`Wire`-Bus, 3,3 V |
| LWLP5000 SCL | A5/SCL | GPIO12 | Standard-`Wire`-Bus, 3,3 V |

Die Belegung meidet die nativen USB-Leitungen GPIO19/GPIO20 sowie die Strapping-Pins GPIO0/GPIO45/GPIO46. D2–D6 sind nicht mit den I2C-Pins A4/A5 belegt. Alle Signale sind ausschließlich 3,3-V-tolerant.

## Sensoren und Bedienung

Zwei DS18B20 werden asynchron ausgelesen und anhand ihrer persistenten IDs den Rollen `Ambient` und `Beer` zugeordnet. Der LWLP5000 läuft am Standard-I2C-Bus; Kalibrierung, Baseline, Rauschfilter, Bubble-Erkennung und Messfenster bleiben unverändert. Der Taster wechselt `RUNNING -> PAUSED -> RUNNING`. Der `StatusController` bleibt der zentrale Writer für die fachlichen LED-Zustände und stellt nach einem temporären Sensorfehler den vorherigen Zustand wieder her.

Bekannte DS18B20 werden direkt über ihre validierte ROM-Adresse angesprochen. `TemperatureSensor` besitzt den OneWire-Bus exklusiv; HTTP liest ausschließlich gespeicherte Diagnosen. Jede Rolle erhält eine eigene asynchrone Konvertierung mit mindestens 750 ms Wartezeit (beide zusammen etwa 1,5 s). Der Treiber verlangt separate Versorgung und prüft Konvertierungsstart/-abschluss sowie Scratchpad-CRC. Parasitäre Versorgung wird als Fehler gemeldet. Messwerte, Zeitstempel und Fehlerhistorie werden pro Rolle geführt; ein ungültiger oder veralteter Bierwert sperrt die Heizungsregelung. Discovery erfolgt begrenzt und getrennt von Messungen; ungültige oder doppelte persistierte Zuordnungen werden angezeigt und nicht automatisch ersetzt. Details und Hardwaregrenzen stehen im [Temperatur-Abschlussbericht](docs/temperature-fix-2026-12-14.md).

## WLAN und Gateway

Die Firmware nutzt den ESP32-Stack und verbindet eine gespeicherte SSID. `NetworkManager` koordiniert asynchrone AP-Auswahl, gezielte BSSID-Verbindungen und Recovery. Eine bestehende Verbindung bleibt während der Suche erhalten. Die WLAN-Überarbeitung und ihre Validierungsgrenzen sind im [aktuellen WLAN-Bericht](docs/wifi-fix-2026-12-14.md) dokumentiert; ältere Analyseberichte beschreiben jeweils ihren damaligen Stand.

Ohne gespeicherte Zugangsdaten startet `FERM-01-Setup` als SoftAP mit dem bestehenden HTTP-Setup-Portal. Die Gateway-Erkennung verwendet DNS-SD über Multicast-UDP. Das WebSocket-Protokoll läuft über `ArduinoHttpClient` mit dem ESP32-`WiFiClient`.

### Temperaturmessung auf Anforderung

Nach Registrierung und Veröffentlichung des Laufzeitstatus sendet die Firmware
`TEMPERATURE_REQUEST_SUPPORTED`. Während `RUNNING` kann das Gateway für den zugeordneten Sud
`REQUEST_TEMPERATURE_MEASUREMENT` mit `beerId` und `requestId` senden.

Die Firmware startet nach dem Auftrag eine frische asynchrone DS18B20-Konvertierung auf demselben
Bus wie die Automatik. Laufende automatische Konvertierungen dürfen fertig werden, und unmittelbar
fällige automatische Konvertierungen haben Vorrang. Die Sondermessung verwendet den gemeinsamen
Sequenzzähler, ihren eigenen Auftrag und den aktuellen Socket. Bei Erfolg liefert
`TEMPERATURE_MEASUREMENT` zusätzlich die `requestId`, bei Fehler
`TEMPERATURE_MEASUREMENT_FAILED` einen Fehlercode. Beim Trennen des Sockets, beim Stoppen der
Session oder nach fünf Sekunden verwirft die Firmware den offenen Auftrag. Druckmessung,
Blasenerkennung und der Zeitplan der Automatik laufen parallel zur Wartezeit der Konvertierung.
Die Firmware reicht die Antwort als vollständigen WebSocket-Frame mit einem nicht blockierenden
TCP-Schreibvorgang ein. Kann der Socket den Frame wegen Rückstau nicht aufnehmen, beendet der
Gateway-Timeout den Auftrag.

### Eigenständige Temperaturanforderung

Nach erfolgreicher Gateway-Registrierung akzeptiert der Sensor:

```json
{"type":"REQUEST_TEMPERATURE_MEASUREMENT","requestId":"<UUID>"}
```

Eine `beerId` und eine aktive Bierzuordnung sind nicht erforderlich. Die Anforderung funktioniert unabhängig vom Messzustand `IDLE`, `RUNNING` oder `PAUSED`; sie ändert keine MeasurementSession, Druckmessung, Blasenerkennung, automatische Messintervalle oder Sensorzuordnungen. Während einer laufenden Anforderung wird jede weitere Anforderung mit `SENSOR_BUSY` abgewiesen.

Bei mindestens einem gültigen Temperaturfühler antwortet der Sensor mit dem bestehenden Format und zusätzlicher `requestId`-Korrelation:

```json
{"type":"TEMPERATURE_MEASUREMENT","deviceId":"<UUID>","requestId":"<UUID>","sequence":123,"beerTemperature":18.2,"ambientTemperature":21.1}
```

Ist nur ein Sensor gültig, enthält der andere Sensorwert `null`. Sind beide Sensorwerte ungültig oder nicht verfügbar, antwortet der Sensor:

```json
{"type":"TEMPERATURE_MEASUREMENT_FAILED","deviceId":"<UUID>","requestId":"<UUID>","error":"TEMPERATURE_READ_FAILED"}
```

Weitere mögliche Fehlercodes sind `SENSOR_BUSY`, `MEASUREMENT_UNAVAILABLE` und der bestehende Timeout-/Verbindungsabbruchpfad ohne nachträgliche Antwort. Das Gateway muss daher `requestId` korrelieren und `null` als nicht verfügbaren Temperaturwert behandeln. Eine `beerId` darf in der Anforderung nicht mehr vorausgesetzt werden.

## Persistenz

`FlashStorage` verwendet `Preferences` und damit den nativen ESP32-NVS-Namespace `fermsensor`. Kurze fachliche Schlüssel bleiben lesbar; die drei zu langen Schlüssel werden explizit und kollisionsfrei auf dokumentierte NVS-Schlüssel abgebildet. Factory Reset löscht ausschließlich diesen Namespace. Es gibt keine Migration von früheren Geräten.

Die beim ersten Boot erzeugte UUID v4 wird im `device_config`-Record gespeichert und danach wieder geladen; die MAC-Adresse ist nicht die Geräte-ID. Der Measurement-Sequence-Allocator reserviert weiterhin einen kompletten Block dauerhaft **vor** dessen erster Verwendung. Dadurch überspringt ein Neustart den zuletzt reservierten Bereich und gibt keine möglicherweise bereits verwendete Sequence erneut aus.

Weitere Details: [Konfiguration](docs/configuration.md), [NVS-Speicher](docs/storage.md), [Netzwerkdiagnose](docs/network-disconnect-diagnosis.md).

## Hardwaretests

Ohne echte Hardware lassen sich Build und Hosttests prüfen. Auf einem Nano ESP32 müssen zusätzlich USB-Upload/CDC, SoftAP und Station-Verbindung, DNS-SD/WebSocket gegen das reale Gateway, RSSI/BSSID/Kanal, NVS über Power-Cycles, beide DS18B20, LWLP5000-I2C, Button sowie alle drei externen LEDs geprüft werden.

## Zentrales VictoriaLogs-Logging

Remote Logging sendet `ERROR`, `WARNING`, `CRITICAL`, Verbindungs- und Neustartmeldungen direkt an VictoriaLogs. Das erweiterte Logging kann über die Konfigurationsoberfläche aktiviert werden; dann werden vollständige Serial-Zeilen zusätzlich als `DEBUG` übertragen. Serielle Ausgaben bleiben unverändert auf der Konsole erhalten. Passwort-, Passphrase-, WLAN-SSID-, Credential-, Token-, PSK- und Secret-Zeilen werden remote redigiert. BSSID-Diagnosen bleiben erhalten; BSSID wird nicht mehr irrtümlich als SSID erkannt. Strukturierte WLAN-Diagnosen enthalten keine Zugangsdaten. Fehler werden nicht dedupliziert oder künstlich begrenzt.

Die Firmware zeigt beim Start (`BUILD_INFO`) und auf der bestehenden Statusseite den vollständigen Git-Commit, den Build-Dirty-Status sowie Arduino-, ESP-IDF- und Framework-Paketversion. Der Dirty-Status berücksichtigt auch nicht ignorierte unversionierte Dateien. Diese Werte beschreiben den Buildzeitpunkt; Änderungen nach dem Flashen verändern sie nicht. Ohne verfügbare Git-Metadaten wird `unknown` angezeigt.
