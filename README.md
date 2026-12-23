# Lüftungsknoten

Eigene Steuerung für dezentrale **inVENTer**-Lüftungsgeräte mit Wärmerückgewinnung (Pendellüfter, Single und
Twin): je Lüfter ein Knoten mit **ESP32-C6**, untereinander über **RS-485** abgestimmt, an **Home Assistant** über
**Thread** (ESPHome). Die Knoten regeln Richtungswechsel, Luftbilanz, Abtauen und Raumlogik selbst und laufen auch
ohne Home Assistant weiter.

Ausgelegt für ein Haus mit 14 Geräten (12 Single, 2 Twin) in zwei Zonen (je Zone ein Bus), sternverkabelt mit der vorhandenen
5-adrigen Leitung und einem 24-V-Netzteil je Schaltschrank.

| Ordner | Inhalt |
|---|---|
| [`docs/`](docs/) | Dokumentation: Systemübersicht, Designentscheidungen, Steuerung, Busprotokoll, Home Assistant, Inbetriebnahme, Verkabelung und Einbau |
| [`firmware/`](firmware/) | ESPHome-Projekt mit eigener Komponente `luefterknoten` (C++), Gerätedateien, Simulation am PC |
| [`platine/`](platine/) | Knotenplatine (100 × 100 mm, ESP32-C6): KiCad-Projekt, BOM, Bestückungsdaten, Nacharbeiten, Hinweise für die nächste Version |
| [`gehaeuse/`](gehaeuse/) | 3D-Druck-Gehäuse (OpenSCAD, STL) |

Die Home-Assistant-Integration für die Knoten entsteht in einem eigenen Repository:
[themicro1/HA-Lueftungsknoten](https://github.com/themicro1/HA-Lueftungsknoten).

## Stand

| Teil | Stand |
|---|---|
| Firmware | **2.12.0** – eine Datei für alle Knoten, Einrichtung über die Home-Assistant-Integration, Diagnose auf Abruf, Raumlogik auf dem Knoten ([CHANGELOG](CHANGELOG.md)) |
| Platine | Prototypen in Betrieb; die gebaute Revision braucht 7 Nacharbeiten vor dem ersten Einschalten ([platine/README.md](platine/README.md)) |
| Gehäuse | v2 für die 100 × 100-mm-Platine |
| Betrieb | erster Twin-Knoten im Dauerbetrieb, weitere Knoten in Inbetriebnahme |

## Schnellstart Firmware

```bash
cd firmware
cp secrets.example.yaml secrets.yaml        # Thread-Datensatz (TLV) und API-Schlüssel eintragen
esphome run lueftungsknoten.yaml            # Single und Twin; erstes Flashen per USB (J9), Knoten meldet sich als "Lüftung xxxxxx"
```

Danach Zone, Adresse und Gerätetyp über die Integration einrichten – Ablauf in [docs/inbetriebnahme.md](docs/inbetriebnahme.md).

## Sicherheit

- `secrets.yaml` (Thread-Netzwerkschlüssel, API-Schlüssel) gehört nicht ins Repository; ein ESPHome-Bundle mit echten
  Secrets ebenfalls nicht (`.gitignore`).
- Die Knoten hängen an 24 V SELV/PELV. Arbeiten am Netzteil und an der Erdung im Verteiler gehören in die Hand einer
  Elektrofachkraft ([docs/verkabelung-einbau.md](docs/verkabelung-einbau.md)).
- Die Platine ist ein Eigenbau ohne Zulassung. Nachbau auf eigene Verantwortung.

## Lizenz

| Teil | Lizenz |
|---|---|
| `firmware/` | [GPL-3.0](firmware/LICENSE) (wie der C++-Kern von ESPHome, der in jeder Firmware steckt) |
| `platine/`, `gehaeuse/`, `docs/` und die übrigen Dateien | [CC BY-NC-SA 4.0](docs/LICENSE) – Namensnennung, nicht kommerziell, Weitergabe unter gleichen Bedingungen |

Platinen und Gehäuse dürfen zusätzlich **zum Selbstkostenpreis** (ohne Gewinn, z. B. Sammelbestellung) hergestellt
und weitergegeben werden. Weitergehende kommerzielle Nutzung nur nach Absprache. Einzelheiten: [LICENSE](LICENSE).
