# Systemübersicht

```
                 Home Assistant  ── Thread Border Router
                        │  Thread (ESPHome-API, OTA)
     ┌──────────────────┼───────────────────────┐
     │                  │                       │
 ┌───┴────┐        ┌────┴───┐              ┌────┴───┐
 │ Knoten │        │ Knoten │     …        │ Knoten │   je Lüfter ein Knoten (ESP32-C6)
 └───┬────┘        └────┬───┘              └────┬───┘
     │ RS-485 + 24 V    │                       │      5-adrige Sternleitung zum Schaltschrank
 ════╧══════════════════╧═══════════════════════╧════  ein Bus je Stockwerk (9600 Baud)
```

## Bestandteile

| Teil | Aufgabe |
|---|---|
| **Knoten** | eine Platine je Lüftungsgerät (Single: 1 Lüfter, 2 NTC; Twin: 2 Lüfter, 4 NTC). Erzeugt die Lüfterspannung aus 24 V, schaltet die Richtung, misst die Temperaturen vor und hinter dem Keramikspeicher, optional Raumsensoren (SHT45, SCD41, SGP41, SPS30) |
| **RS-485-Bus** | je Stockwerk ein Bus. Die Knoten stimmen Richtung, Takt und Stärke ab und halten die Luftbilanz (Zuluft = Abluft) |
| **Koordinator** | der Knoten mit der niedrigsten Adresse am Bus. Er sendet jede Sekunde ein SYNC mit Phase, Zuteilung und Stockwerk-Stärke. Fällt er aus, übernimmt der nächste |
| **Thread** | Anbindung an Home Assistant (ESPHome-API, OTA). Ohne Thread läuft der Bus unverändert weiter |
| **Home Assistant** | Bedienung, Anzeige, Konfiguration. Liefert Werte, die ein Knoten nicht selbst misst (Außenluft, Raumwerte ohne eigenen Sensor oder als Ersatz, Anwesenheit) |

## Was wo entschieden wird

| Aufgabe | Ort |
|---|---|
| Richtungswechsel je Lüfter (nach Speicherzustand) | Knoten |
| Wer mit wem wechselt, Luftbilanz, Notbetrieb | Koordinator am Bus |
| Abtauen der Außenhaube bei Frost | Knoten |
| Feuchte-Boost, lange Phasen, Beschlagschutz eines Fensters (Raumlogik) | Knoten (ab 2.10.0) |
| Außentemperatur/-feuchte | Home Assistant → Koordinator → Bus → alle Knoten |
| Raumtemperatur/-feuchte | eigener Sensor am Knoten; ohne ihn oder bei Ausfall Home Assistant |
| Anwesenheit im Raum | Home Assistant (z. B. Licht an) |
| Name, Stockwerk, Adresse, Gerätetyp, Sensoren, Richtungstausch, NTC-Abgleich, Raumlogik | einmal über die Integration eingestellt, im Flash des Knotens gespeichert |
| Drehzahl-Art, Wechselschwelle, Mindestspannung, Abtau-Parameter | ESPHome-Datei, für alle Knoten gleich (Firmware-Build) |

## Ausfallverhalten

- **Home Assistant/Thread weg:** Der Bus läuft weiter. Werte aus HA gelten 30 min, danach rechnet der Knoten ohne
  sie (Abtauen über den Fühler außen, Boost nur nach eigener Feuchte, kein Beschlagschutz).
- **Koordinator weg:** Nach einer adressabhängigen Wartezeit übernimmt der nächste Knoten (Simulation: ca. 7 s),
  ohne zusätzlichen Richtungswechsel.
- **Knoten allein am Bus:** Notbetrieb mit höchstens `fallback_speed` (30 %) in Automatik.
- **Lüfterfehler (U6 meldet FLT):** Lüfter aus, neuer Versuch nach `fault_retry`.
- **NTC defekt:** Richtungswechsel nach festem Takt (70 s).

## Mengengerüst

| Größe | Wert |
|---|---|
| Adressen | 1–14, im ganzen Haus eindeutig (Vorschlag: 1–6 unten, 7–14 oben) |
| SYNC | 1 je Sekunde |
| STATUS | 1 je Teilnehmer und Sekunde, Zeitschlitz 60 ms |
| Phasen | 45–120 s je Richtung (Vorgaben `min_period`/`max_period`) |
| Lüfterspannung | 7,5–15,2 V (Drehzahl über die Spannung) |
| Meldungen an HA | etwa 450–500 Zustandsänderungen je Stunde und Twin-Knoten mit Raumsensor |
