# Home Assistant

Jeder Knoten ist ein ESPHome-Gerät (Thread, verschlüsselte API). Diese Seite beschreibt, was ein Knoten anbietet
und was er von Home Assistant erwartet – auch als Schnittstelle für die Integration
[HA-Lueftungsknoten](https://github.com/themicro1/HA-Lueftungsknoten). Stand Firmware 2.11.0.

## API-Aktionen

ESPHome stellt sie in Home Assistant als `esphome.<knotenname>_<aktion>` bereit (Knotenname mit `_` statt `-`,
z. B. `esphome.d_4_lueftung_bb3884_aussenluft`).

| Aktion | Felder | an wen | wann |
|---|---|---|---|
| `aussenluft` | `temperatur` (float, °C), `feuchte` (float, % rF) | nur an den **Koordinator** jedes Busses (Busrolle „Koordinator“ oder „Allein (Notbetrieb)“); er verteilt Temperatur und Taupunkt über den Bus | alle 5 min und bei Änderung |
| `raumwerte` | `temperatur` (float, °C), `feuchte` (float, % rF) | an jeden Knoten mit bekannter Quelle, auch mit eigenem SHT45/SCD41 (der hat Vorrang; ab 2.10.2 Ersatz, wenn er ausfällt); beide Werte vom selben Gerät (z. B. Raumthermostat), nie vom Knoten selbst | alle 5 min und bei Änderung |
| `anwesenheit` | `anwesend` (bool) | an Knoten mit Raumlogik | bei Änderung und alle 5 min |
| `diagnose` (ab 2.11.0, nur mit Antwort) | `teil` (string), `ab` (int) | an jeden Knoten | nur bei Bedarf, siehe [Diagnose auf Abruf](#diagnose-auf-abruf) |

- Jeder Wert gilt **30 min**; danach rechnet der Knoten ohne ihn (siehe [steuerung.md](steuerung.md#fehlende-werte)).
- **Unbekannt** senden: einen Wert außerhalb des gültigen Bereichs (z. B. `-999`).
- Der Koordinator kann wechseln (Ausfall, neue Knoten). Wer sendet, prüft vor jedem Senden die Entität „Busrolle“.
- Knoten älterer Firmware haben die Aktionen nicht. Erkennbar daran, dass die Entität „Raumlogik“ fehlt.

### Übergangslösung als Automation

Bis die Integration fertig ist, erledigt das eine Automation. Beispiel (Entitäten anpassen):

```yaml
alias: "Lüftung: Werte an die Lüfterknoten senden"
mode: restart
triggers:
  - trigger: time_pattern
    minutes: "/5"
  - trigger: homeassistant
    event: start
  - trigger: state
    entity_id: [sensor.aussen_temperatur, sensor.aussen_luftfeuchte]
  - trigger: state
    entity_id: [light.bad_decke, light.bad_spiegel]
    to: ["on", "off"]
  - trigger: state
    entity_id: [sensor.d_4_luftung_bb3884_busrolle]
variables:
  knoten:
    - name: d_4_lueftung_bb3884                       # ESPHome-Knotenname mit _
      rolle: sensor.d_4_luftung_bb3884_busrolle
      logik: sensor.d_4_luftung_bb3884_raumlogik
      lichter: [light.bad_decke, light.bad_spiegel]   # Anwesenheit = ein Licht an
    - name: o_1_lueftung_bb4e28
      rolle: sensor.o_1_luftung_bb4e28_busrolle
      logik: sensor.o_1_luftung_bb4e28_raumlogik
      raum_t: sensor.zimmer_thermostat_temperatur     # Knoten ohne eigenen Raumsensor
      raum_rh: sensor.zimmer_thermostat_luftfeuchte
actions:
  - repeat:
      for_each: "{{ knoten }}"
      sequence:
        - if: "{{ has_value(repeat.item.logik) }}"        # nur Knoten ab 2.10.0
          then:
            - if: "{{ states(repeat.item.rolle) in ['Koordinator', 'Allein (Notbetrieb)'] }}"
              then:
                - action: "esphome.{{ repeat.item.name }}_aussenluft"
                  data:
                    temperatur: "{{ states('sensor.aussen_temperatur') | float(-999) }}"
                    feuchte: "{{ states('sensor.aussen_luftfeuchte') | float(-999) }}"
                  continue_on_error: true
            - if: "{{ repeat.item.raum_t is defined }}"
              then:
                - action: "esphome.{{ repeat.item.name }}_raumwerte"
                  data:
                    temperatur: "{{ states(repeat.item.raum_t) | float(-999) }}"
                    feuchte: "{{ states(repeat.item.raum_rh) | float(-999) }}"
                  continue_on_error: true
            - if: "{{ repeat.item.lichter is defined }}"
              then:
                - action: "esphome.{{ repeat.item.name }}_anwesenheit"
                  data:
                    anwesend: "{{ repeat.item.lichter | select('is_state', 'on') | list | count > 0 }}"
                  continue_on_error: true
```

## Entitäten

Namen wie in Home Assistant angezeigt (Entity-ID = Gerätename + Entitätsname). Sensor-Entitäten gibt es nur mit
ihrem Paket; beim Single fehlen alle Entitäten des zweiten Lüfters.

### Bedienung

| Entität | Typ | Funktion |
|---|---|---|
| (Gerätename) | fan | An/Aus, Prozent, Voreinstellung (Automatik / Wechselbetrieb / Nur Zuluft / Nur Abluft / Entfeuchten / Turbo entfeuchten) |
| Betriebsart | select | Automatik / Manuell / Aus / Entfeuchten / Turbo entfeuchten |
| Richtung manuell | select | Wechselbetrieb / Zuluft / Abluft |
| Stärke manuell | number | % |
| Stärke Stockwerk | number | gemeinsamer Sollwert, über den Bus an alle Knoten des Stockwerks |
| Boost | switch | Überlagerung mit mindestens „Boost-Stärke“, endet spätestens nach 8 h |
| Lange Phasen | switch | Wechsel erst nach `max_period`, endet mit dem Boost |
| Mindeststärke | number | 0 = aus |
| Mindeststärke Grund | text | erscheint im „Zustand“, solange die Mindeststärke wirkt |
| Jetzt abtauen | button | einmal abtauen, auch ohne Frost |
| Erkennen | button | 15 s Zuluft mit 80 % (Einbauort finden) |

### Zustand und Messwerte

| Entität | Funktion |
|---|---|
| Zustand | was wirklich läuft (siehe [steuerung.md](steuerung.md#betriebsarten)) |
| Raumlogik | Status der Raumlogik |
| Lüfterstärke aktuell | Sollstärke, die der Knoten fährt (Boost, Mindeststärke, Abtauen eingerechnet) |
| Luftbilanz Stockwerk | Rest-Ungleichgewicht in % eines Single-Geräts, + = mehr Zuluft |
| Lüfter x innen / außen Minimum / Maximum 10 min | NTC-Fühler, kleinster und größter Messwert je 10 min (Langzeitstatistik) |
| Raumtemperatur, Luftfeuchte, CO2, VOC, NOx, PM … | Raumsensoren (Pakete) |
| Taupunkt, Taupunktabstand außen, Fenster Randtemperatur, Fenster Taupunktreserve | Raumlogik (5-min-Mittel) |
| Feuchte hoch, Außenluft trockener, Fenster Beschlaggefahr, Fenster nass, Fenster trocknen | Raumlogik (binär); „Fenster nass“ ab 2.10.1 ohne Geräteklasse, damit es nicht als Wassermelder unter „Sicherheit“ erscheint |
| Frost, Abtauen, Letztes Abtauen, Abtaugrund | Abtauen |
| Phasendauer Mittel 10 min | Richtungswechsel (Langzeitstatistik); unbekannt ohne Wechselbetrieb |
| WRG Lüfter x Mittel 10 min / Tagesmittel | Wärmerückgewinnung (Langzeitstatistik) |

### Konfiguration (Kategorie „Konfiguration“)

| Entität | Werte | Bedeutung |
|---|---|---|
| Adresse | 0–14 | im ganzen Haus eindeutig, 0 = nicht eingerichtet (Knoten bleibt still) |
| Stockwerk | Unten / Oben | Bus-Kennung |
| Lüfter 1/2 Richtung tauschen | aus / ein | aus: DIR1 = Zuluft |
| NTC 1–4 Abgleich | −5 … +5 °C | Korrektur je Fühler |
| Lüfterspannung minimal, Stärke bei Mindestspannung | 5–14 V, 0–90 % | Spannungskennlinie (nur `drehzahl: spannung`) |
| Wechselschwelle | 0,3–5 K | Abfall hinter dem Speicher = 100 % Wechselbedarf |
| Boost-Stärke, Entfeuchten-Stärke, Turbo-Stärke | % | |
| Abtauen bei Frost, Abtauen alle, Abtauen unter, Abtau-Stärke | | festes Abtauen |
| Abtauen nach Luftstrom, Abtauen spätestens alle, Abtauen unter Luftstrom | | Abtauen nach Bedarf |
| Feuchte-Boost, Beschlagschutz | Aus / Nur Automatik / Immer | Raumlogik erlauben |
| Boost ab/bis Feuchte, Boost Nachlauf, Boost Taupunktabstand, Boost-Stärke mit/ohne Anwesenheit, Lange Phasen ab Feuchte | | Feuchte-Boost |
| Fenster Randfaktor, Beschlaggefahr unter Reserve, Fenster nass unter Reserve, Fenster trocknen ab Feuchte, Stärke gegen Beschlag, Stärke bei nassem Fenster, Fenster trocknen höchstens | | Beschlagschutz |

Die Werte stehen im Flash des Knotens und überstehen Neustart, Stromausfall und OTA. Gespeichert wird unter einem
Schlüssel aus dem Entitätsnamen: Wer Namen in den YAML-Dateien ändert, verliert die Werte.

### Diagnose

Gerät, Hostname, Busrolle (Koordinator / Teilnehmer / Allein (Notbetrieb) / Suche / Nicht konfiguriert), Teilnehmer
am Bus, Adresskonflikt, Konfiguration (Version · Gerätetyp · Drehzahl · Auslauf · Richtungswechsel · Abtauen · Netz),
Sensoren (eingebundene Pakete, gefunden/fehlt), Eingänge (Herkunft der Raumlogik-Werte), Lüfterfehler,
Lüfterspannung, Thread Signal/Linkqualität/Partitionswechsel/Anmeldeversuche/Rolle/Kanal, Laufzeit, Freier Speicher,
Schleifenzeit.

## Diagnose auf Abruf

Ab 2.11.0 meldet der Knoten Werte, die nur der Diagnose dienen, nicht mehr laufend. Er hält die letzten 24 h im
Arbeitsspeicher (rund 60 kB), die Aktion `diagnose` liest sie. Nach einem Neustart ist der Puffer leer.

```yaml
action: esphome.d_4_lueftung_bb3884_diagnose
data: {teil: live, ab: 0}
response_variable: antwort
```

Jede Antwort enthält `format` (1), `teil` und `jetzt` (Sekunden seit dem Start). Unbekannte Werte sind `null`.

**`live`**: `luefter_x_innen`, `luefter_x_aussen` (°C), `richtung_x` (Zuluft / Abluft / Aus), `wrg_x` (% der letzten
Zuluftphase), `phase_seit`, `letzte_phase`, `letzter_zyklus` (s), `wechselbedarf` (%), `richtungswechsel` (Text),
`luftstrom` (%), `thread_nachbarn`, `thread_wiederholungen`, `thread_kanal_belegt` (%). Beim Single fehlen die Werte
des zweiten Lüfters.

**`verlauf`, `phasen`, `funk`** liefern Sätze fester Länge als Base64 in `daten` (little-endian), höchstens 3000 Byte
je Antwort, weil ESPHome Antworten über rund 5 kB abschneidet. `ab` ist die Nummer des ersten gewünschten Satzes; die
Antwort nennt `ab` (tatsächlich erster Satz), `naechster` (damit weiterfragen, bis `naechster` = `ende`) und `satz`
(Byte je Satz). Zählt `ende` rückwärts, hat der Knoten neu gestartet. Bei `verlauf` und `funk` folgt die Zeit aus
`takt` (s zwischen zwei Sätzen) und `alter` (s seit dem neuesten Satz, Nummer `ende` − 1).

| Teil | Satz | Felder |
|---|---|---|
| `verlauf` | 12 Byte, alle 30 s, 2880 Sätze | int16 × 4 Lüfter 1 innen, 1 außen, 2 innen, 2 außen (0,01 °C); uint8 Wechselbedarf %, Stärke %, Richtung (Bit 0–1 Lüfter 1, Bit 2–3 Lüfter 2: 0 aus, 1 Zuluft, 2 Abluft), Luftstrom % |
| `phasen` | 16 Byte je Phase, 1440 Sätze | uint32 Ende (s seit dem Start, vergleichbar mit `jetzt`); uint16 Dauer (0,1 s, 0 = unbekannt); int16 WRG (0,1 %), Zuluft, Außenluft, Raum (0,01 °C, Mittel der Phase); uint8 Lüfter (1/2), Richtung (1 Zuluft, 2 Abluft) |
| `funk` | 6 Byte, alle 5 min, 288 Sätze | int8 Signal (dBm, 0 = unbekannt); uint8 Linkqualität, Router-Nachbarn, Sendewiederholungen %, Kanal belegt %, frei |

Unbekannt: −32768 (int16), 255 (uint8). Neue Felder kommen nur hinten dazu und erhöhen `format`; wer liest, geht
mit `satz` weiter und übergeht, was er nicht kennt.

## Meldungsrate und Recorder

Ein Twin-Knoten mit Raumsensor meldet ab 2.11.0 geschätzt 175 Zustandsänderungen je Stunde (bis 2.10.2 gemessen
rund 480). Den größten Teil machen Raumtemperatur, Luftfeuchte, die Raumlogik (5-min-Mittel) und die 10-min-Werte aus.

Nach dem Update von 2.10.x auf 2.11.0 bleiben die entfallenen Entitäten in Home Assistant als „nicht mehr
bereitgestellt“ stehen (Lüfter x innen/außen, Letzte Phase, Letzter Zyklus, Wechselbedarf, Luftstrom, Richtung Lüfter
x, WRG Lüfter x letzte Phase/Zuluft/Abluft/Außenluft, Thread Router-Nachbarn/Sendewiederholungen/Kanal belegt). Ihr
Verlauf bleibt, bis sie gelöscht werden.

## Vorrang eigener Automationen

Eigene Automationen, die über Boost, Mindeststärke oder lange Phasen eingreifen, sollten dieselbe Auswahl
„Aus / Nur Automatik / Immer“ bekommen wie die Raumlogik: „Nur Automatik“ greift nur bei Betriebsart Automatik ein
und nimmt den Eingriff zurück (Boost aus, Mindeststärke 0), sobald jemand umschaltet.
