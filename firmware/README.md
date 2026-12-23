# Firmware (ESPHome)

ESPHome-Projekt für alle Knoten, Single und Twin, mit eigener Komponente `luefterknoten` (C++). Geprüft mit
ESPHome 2026.11.2 (ESP-IDF). Funktionsweise: [../docs/steuerung.md](../docs/steuerung.md), Bedienung in Home
Assistant: [../docs/home-assistant.md](../docs/home-assistant.md), Inbetriebnahme:
[../docs/inbetriebnahme.md](../docs/inbetriebnahme.md).

## Aufbau

```
lueftung.yaml                Projekt – von jeder Gerätedatei eingebunden; alle Optionen als Kommentar
lueftung-single.yaml         allgemeine Gerätedatei Single (erstes Flashen, Name mit MAC-Anhang)
lueftung-twin.yaml           allgemeine Gerätedatei Twin
d-4-…, o-1-…, o-4-…, o-5-…   Beispiel-Gerätedateien
secrets.example.yaml         -> nach secrets.yaml kopieren und ausfüllen (nie einchecken)
common/basis.yaml            Board, Thread, API (inkl. Aktionen), OTA, UART, I²C, PWM, DIR-Ausgänge, NTC 1–4
common/steuerung.yaml        Lüftersteuerung, Gerätekonfiguration und Bedienung in Home Assistant
common/raumlogik.yaml        Raumlogik: Feuchte-Boost, lange Phasen, Beschlagschutz (immer eingebunden, ab Werk aus)
common/diagnose.yaml         Diagnose auf Abruf: Aktion "diagnose" (immer eingebunden)
common/sensor-sht45.yaml     Temperatur/Feuchte               ┐
common/sensor-scd41.yaml     CO2/Temperatur/Feuchte           │ Zusatzpakete: nur in der Gerätedatei der
common/sensor-sgp41.yaml     VOC-/NOx-Index                   │ Knoten einbinden, die den Sensor haben
common/sensor-sps30.yaml     Feinstaub (I²C)                  │
common/ble-praesenz.yaml     BLE-Scanner                      ┘
common/thread_diag.h         Thread-Diagnose (OpenThread-API)
components/luefterknoten/    Komponente: Busprotokoll, Koordinator, Luftbilanz, Richtungswechsel, Abtauen,
                             Wärmerückgewinnung, Lüfter-Entität; raumlogik.h/.cpp und
                             diagnose.h (Diagnosepuffer) ohne ESPHome-Abhängigkeit
test/                        Simulation am PC (nicht Teil der Firmware)
```

## Gerätedatei

Je Knoten eine kleine Datei; sie legt fest, was zur Hardware gehört. Was zum Einbauort gehört (Adresse, Stockwerk,
Richtung, NTC-Abgleich), wird in Home Assistant eingestellt und im Knoten gespeichert.

```yaml
substitutions:
  name: d-4-lueftung-bb3884
  friendly_name: D 4 Lüftung bb3884
  mac_suffix: "false"
  geraetetyp: twin              # Pflicht: twin | single
  # optional (Vorgaben in common/basis.yaml, alle Optionen in lueftung.yaml):
  # drehzahl: pwm               # statt "spannung": MOSFETs takten (nur für Lüfter, die PWM vertragen)
  # pwm_frequenz: 40kHz
  # pwm_spannung: "12"          # feste Lüfterspannung beim Takten (braucht Platinen-Nacharbeit 7)
  # auslauf_max: 4s             # Auslauf vor dem Richtungswechsel bei 100 %
  # ntc1_abgleich: "0.2"        # Startwert für eine Ersatzplatine
  # wechselschwelle: "1.2"      # Startwert (K)
packages:
  projekt: !include lueftung.yaml
  sht45: !include common/sensor-sht45.yaml     # nur wenn gesteckt
```

- Fehlt `geraetetyp`, bricht die Prüfung ab; `lueftung.yaml` allein lässt sich nicht bauen.
- SHT45 und SCD41 zusammen: Namen eines der beiden ändern (`scd41_temperatur_name`, `scd41_feuchte_name`). Der
  SGP41 kompensiert mit `sgp41_kompensation: sht45` (Vorgabe) oder `scd41`.
- Ohne Paket gibt es keine Sensor-Entitäten und keine I²C-Fehler. Die Diagnose „Sensoren“ zeigt, was eingebunden
  ist und ob es beim Start gefunden wurde.
- `richtungswechsel` (`frei` / `paare` / `gemeinsam`) gilt vom Koordinator und gehört für alle Knoten eines
  Stockwerks gleich in `common/basis.yaml`.
- Gespeicherte Einstellungen hängen am Entitätsnamen: Namen in den YAML-Dateien nicht ändern.

## Bauen und Prüfen

```bash
cp secrets.example.yaml secrets.yaml
esphome config d-4-lueftung-bb3884.yaml        # Konfiguration prüfen
esphome compile d-4-lueftung-bb3884.yaml       # bauen
esphome run d-4-lueftung-bb3884.yaml --device d-4-lueftung-bb3884.local   # OTA
```

Vor jeder neuen Version:

1. `esphome config` für alle Gerätedateien (auch `lueftung-single.yaml`, `lueftung-twin.yaml`).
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
