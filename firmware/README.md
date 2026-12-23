# Firmware (ESPHome)

ESPHome-Projekt für alle Knoten, Single und Twin, mit eigener Komponente `luefterknoten` (C++). Geprüft mit
ESPHome 2026.11.2 (ESP-IDF). Funktionsweise: [../docs/steuerung.md](../docs/steuerung.md), Bedienung in Home
Assistant: [../docs/home-assistant.md](../docs/home-assistant.md), Inbetriebnahme:
[../docs/inbetriebnahme.md](../docs/inbetriebnahme.md).

## Aufbau

```
lueftungsknoten.yaml         die eine Datei für alle Knoten (ab 2.12.0): bauen, flashen, aktualisieren
lueftung.yaml                Projekt – bindet die Teile unter common/ ein
lueftung-single/-twin.yaml   Gerätedateien bis 2.11.x (Übergang)
d-4-…, o-1-…, o-4-…, o-5-…   Gerätedateien je Knoten bis 2.11.x (Übergang)
secrets.example.yaml         -> nach secrets.yaml kopieren und ausfüllen (nie einchecken)
common/basis.yaml            Board, Thread, API (inkl. Aktionen), OTA, UART, I²C, PWM, DIR-Ausgänge, NTC 1–4
common/steuerung.yaml        Lüftersteuerung und Bedienung in Home Assistant
common/einstellungen.yaml    Einstellungen je Knoten (intern) und die Aktionen für die Integration
common/sensoren.yaml         SHT45, SCD41, SGP41, SPS30: immer enthalten, je Knoten ein- und ausschaltbar
common/raumlogik.yaml        Raumlogik: Feuchte-Boost, lange Phasen, Beschlagschutz (immer eingebunden, ab Werk aus)
common/diagnose.yaml         Diagnose auf Abruf: Aktion "diagnose" (immer eingebunden)
common/sensor-*.yaml         leer, nur damit alte Gerätedateien gültig bleiben
common/ble-praesenz.yaml     BLE-Scanner (nicht in der gemeinsamen Datei)
common/thread_diag.h         Thread-Diagnose (OpenThread-API)
components/luefterknoten/    Komponente: Busprotokoll, Koordinator, Luftbilanz, Richtungswechsel, Abtauen,
                             Wärmerückgewinnung, Lüfter-Entität; raumlogik.h/.cpp und
                             diagnose.h (Diagnosepuffer) ohne ESPHome-Abhängigkeit
test/                        Simulation am PC (nicht Teil der Firmware)
```

## Eine Datei für alle Knoten

`lueftungsknoten.yaml` passt für jeden Knoten, Single und Twin. Jeder meldet sich mit eigenem Namen
(`lueftung-xxxxxx`, letzte 6 Stellen der MAC). Was die Knoten unterscheidet, richtet die Integration ein; es liegt im
Flash des Knotens ([../docs/home-assistant.md](../docs/home-assistant.md#einrichtung-über-die-integration)).

Vorgaben für alle Knoten lassen sich in der Datei überschreiben:

```yaml
substitutions:
  name: lueftung
  friendly_name: Lüftung
  mac_suffix: "true"
  # drehzahl: pwm               # statt "spannung": MOSFETs takten (nur für Lüfter, die PWM vertragen)
  # auslauf_max: 4s             # Auslauf vor dem Richtungswechsel bei 100 %
  # wechselschwelle: "1.2"      # K
  # spannung_min: "7.5"         # V bis staerke_min (%)
  # abtau_abstand: "30"         # min; weitere: abtau_grenze, abtau_staerke, abtau_spaetestens, abtau_luftstrom
  # hoehe: "638m"               # für den SCD41
packages:
  projekt: !include lueftung.yaml
```

- Alle Vorgaben mit Erklärung: `common/basis.yaml` und `common/sensoren.yaml`.
- `richtungswechsel` (`frei` / `paare` / `gemeinsam`) gilt vom Koordinator und muss für ein Stockwerk gleich sein.
- Raumtemperatur und Luftfeuchte kommen vom SHT45, sonst vom SCD41, immer beide vom selben Sensor.
- Gespeicherte Einstellungen hängen am Entitätsnamen, auch bei internen Entitäten: Namen nicht ändern.
- Eine neue Einstellung: interne Entität in `common/einstellungen.yaml`, dort unter `luefterknoten: settings:`
  mit Schlüssel eintragen und in der Tabelle der Doku ergänzen.

## Bauen und Prüfen

```bash
cp secrets.example.yaml secrets.yaml
esphome config lueftungsknoten.yaml            # Konfiguration prüfen
esphome compile lueftungsknoten.yaml           # bauen, einmal für alle Knoten
esphome upload lueftungsknoten.yaml --device lueftung-xxxxxx.local   # OTA je Knoten
```

Vor jeder neuen Version:

1. `esphome config` für `lueftungsknoten.yaml` und die Gerätedateien des Übergangs.
2. Komponente am PC ohne Warnung übersetzen (siehe unten) und die Simulation laufen lassen.
3. Sichtbare Entitäten mit der Vorversion vergleichen – Schlüssel dürfen sich nicht ändern (sonst neue Entitäten in
   HA und verlorene Einstellungen).
4. Version in `common/basis.yaml` (`project: version`) und [../CHANGELOG.md](../CHANGELOG.md) nachziehen.

## Test am PC

```bash
g++ -std=gnu++20 -O1 -I test/fake -I components/luefterknoten \
    test/sim.cpp components/luefterknoten/luefterknoten.cpp components/luefterknoten/raumlogik.cpp -o sim
./sim                 # alle Fälle
./sim 0 raum          # nur Raumlogik; weitere: wechsel boost min zyklus abtauen zustand luftstrom entfeuchten wrg diagnose
python3 test/bilanz.py   # Ausgleichsrechnung des Koordinators zum Durchspielen
```

`test/fake/` enthält minimale Ersatz-Header für ESPHome. Die Simulation modelliert 9600 Baud, Kollisionen
(beide Rahmen kaputt), eine Hauptschleife alle 16 ms, den Keramikspeicher je Lüfter und die Vereisung der Haube.
`test/mischbetrieb.cpp` prüft alte und neue Firmware gemischt am Bus (braucht die alte Komponente als
`luefterknoten_alt`).

## Hinweise

- ESPHome erlaubt Thread und WLAN nicht gleichzeitig; ein WLAN-Notfall wäre eine eigene Firmware.
- Bundles (`.esphomebundle.tar.gz`) enthalten die `secrets.yaml` – nicht einchecken ([.gitignore](../.gitignore)).
