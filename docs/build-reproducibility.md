# Reproduzierbare nanoesp32-Builds (Fix 12)

Die Versionen entsprechen dem vorhandenen, geprüften Arbeitsstand. Es wurden keine
Pakete aktualisiert und keine JSON-Bibliothek hinzugefügt; Fix 10 verwendet einen
begrenzten Parser im Repository.

| Komponente | Exakte Version |
| --- | --- |
| PlatformIO Core | 6.2.0 |
| Plattform `platformio/espressif32` | 7.1.2 |
| Arduino-ESP32-Paket | 4.20017.260907+sha.dcc1105b (Core 2.0.17) |
| DallasTemperature | 4.0.6 |
| OneWire | 2.3.8 |
| ArduinoHttpClient | 0.6.1 |
| Xtensa-ESP32S3- und RISC-V-Toolchain | 8.4.0+2021r2-patch5 |
| esptoolpy | 2.41100.260830 |
| dfuutil-arduino | 1.11.0 |
| mkfatfs / mklittlefs / mkspiffs | 2.0.1 / 1.203.210628 / 2.230.0 |
| openocd-esp32 | 2.1100.20220706 |
| SCons-Paket des PlatformIO Core | 4.41101.0 |

`platformio.ini` legt Plattform, Framework, Toolchains, Tools und Bibliotheken
explizit fest. Die direkte OneWire-Festlegung begrenzt auch DallasTemperatures
transitive Anforderung `^2.3.5`. Interne WiFi-, Wire- und Preferences-Bibliotheken
werden mit dem exakt festgelegten Framework ausgeliefert.
`requirements-build.txt` enthält die vorhandene Linux-/Python-3.12-Umgebung des
PlatformIO Core einschließlich ihrer transitiven Python-Abhängigkeiten. Verwendet
wurde Python 3.12.3. Das maschinenlesbare Manifest ist
`scripts/build-versions.json`.

Für einen kontrollierten Linux-Build in einer eigenen Python-3.12-Umgebung:

```sh
python -m pip install -r requirements-build.txt
pio pkg install -g -t "platformio/tool-scons@4.41101.0"
pio pkg install -e nanoesp32
python scripts/check_build_versions.py
pio run -e nanoesp32
pio run -e nanoesp32 -t clean
pio run -e nanoesp32
```

SCons ist ein Core-Paket und wird nicht über `platform_packages` ausgewählt. Seine
separate exakte Installation und der Versionscheck verhindern auch dort ein
unbemerktes Weiterlaufen mit einer neueren kompatiblen Version. Der Check vergleicht
neben den INI-Festlegungen die tatsächlich installierten `.piopm`-Metadaten,
einschließlich des vollständigen Framework-Build-Metadaten-Suffixes. Nur `2.0.17`
oder `4.20017.0` wären für das tatsächlich geprüfte Framework-Artefakt ungenau.

`scripts/enforce_build_versions.py` führt denselben Check automatisch vor jedem
Firmware-Build nach Auflösung der Abhängigkeiten aus. Dabei wird die laufende
PlatformIO-Version direkt verwendet; kein weiterer PlatformIO-Prozess wird
gestartet. Abweichende SCons-/Framework-/Bibliotheks-Metadaten brechen den Build
vor der Kompilierung ab. Reine Clean-Targets bleiben ohne passende installierte
Pakete nutzbar und überspringen deshalb die Prüfung.

Validierung der Festlegung: `pio pkg list -e nanoesp32` löst sämtliche festgelegten
Pakete mit genau den oben genannten Versionsstrings auf;
`python scripts/check_build_versions.py` ist erfolgreich. Es wurden dabei keine
Upgrades angefordert. Normale und saubere Firmware-Builds sowie der RAM-/Flash-
Vergleich werden nach Integration aller Agents im gemeinsamen Abschlussbericht
festgehalten. Ausgangswert vor Fixes 08–12: 61892 Byte RAM, 872329 Byte Flash.

Ein sauberer Objektdatei-Build mit denselben lokalen Paketen ist keine unabhängige
Neuinstallation und kein Nachweis plattformübergreifend identischer Binärdateien.
Die Versions-Pins setzen weiterhin Verfügbarkeit der Registry-Artefakte voraus.
Absolute Pfade, Buildumgebung und die Git-basierte Firmware-Versionszeichenfolge
können Binärdateien beeinflussen; für einen Bytevergleich müssen diese gleich sein.
Weder Firmware-Upload noch Requests an reale Geräte sind Teil der Buildprüfung.

Abschließende Integration: normaler und sauberer Build sind erfolgreich und liefern
unter gleichem Projektpfad/Git-Arbeitsstand mit
`SOURCE_DATE_EPOCH=1797033600 pio run -e nanoesp32` bytegleiche `.bin`- und
`.elf`-Dateien. Dazwischen wurde `pio run -e nanoesp32 -t clean` ausgeführt.
Ergebnis: 61924 Byte statischer RAM und 874697 Byte Flash. Einzelheiten,
Prüfstatus und SHA256-Nachweise stehen im
[Gesamtbericht](audit-remediation-08-12.md#gesamtvalidierung-und-ressourcen).
