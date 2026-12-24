# Changelog Firmware

## 2.12.1
- Behoben: Endet ein Feuchte-Boost nach der Höchstdauer (8 h) und startet wegen hoher Feuchte sofort neu, ist das
  Fenstertrocknen wieder für „Fenster trocknen höchstens“ (3 h) frei, und laufende lange Phasen laufen weiter. Bisher
  blieb das Trocknen gesperrt, und lange Phasen gingen beim Neustart verloren.
- Entitäten, Einstellungen und Busprotokoll unverändert.

## 2.12.0
- **Eine ESPHome-Datei für alle Knoten** (`lueftungsknoten.yaml`, Name mit MAC-Anhang). Was die Knoten unterscheidet,
  richtet die Integration ab 0.7.0 ein (nur Administratoren), gespeichert im Knoten: Name, Zone mit freiem Namen,
  Adresse, Gerätetyp, Sensoren, NTC-Abgleich, Drehrichtung, Abtauen ein/aus, Raumlogik.
- **Zone** heißt jetzt, was am selben Bus hängt; Anzahl (Kennung 0–255) und Namen sind frei. Das Stockwerk kommt aus
  Home Assistant. „Stärke Stockwerk“ und „Luftbilanz Stockwerk“ behalten ihre Namen, damit der Verlauf bleibt.
- Der Knoten schlägt Single oder Twin nach den Fühlern 3/4 vor. Bis zur Bestätigung bleiben die Lüfter aus.
- SHT45, SCD41, SGP41 und SPS30 sind immer enthalten und je Knoten ein- und ausschaltbar. Ausgeschaltete erzeugen
  keine Fehlermeldungen und keine Entitäten; „Automatisch“ sucht den Sensor beim Start.
- Neue Aktionen `konfiguration`, `einstellen`, `kommando`; neue Diagnose „Einstellungen“.
- Entfällt als Entität: alle Einstellungen, „Erkennen“ und „Neustart“ (jetzt über die Integration). Statt der
  Auswahl „Stockwerk“ gibt es den Textsensor „Zone“. Nur noch in der ESPHome-Datei, für alle Knoten gleich: Wechselschwelle,
  Mindestspannung mit Stärke, Schwellen und Zeiten des Abtauens.
- Umstieg: Die alten Gerätedateien gelten weiter, gespeicherte Werte werden übernommen. Achtung: am Gerät geänderte
  Werte für Wechselschwelle, Mindestspannung und Abtau-Parameter werden **nicht** übernommen
  ([docs/inbetriebnahme.md](docs/inbetriebnahme.md#umstieg-von-211x)).
- Behoben: Nach einem Neustart während eines Feuchte-Boosts lief der Boost bei einer Feuchte unter „Boost ab Feuchte“
  weiter, bis die Höchstdauer (8 h) um war. Jetzt endet er wie sonst unter „Boost bis Feuchte“ nach dem Nachlauf.
- Busprotokoll unverändert. `common/ble-praesenz.yaml` ist nicht Teil der gemeinsamen Datei.

## 2.11.0
- Diagnose auf Abruf: Livewerte und die letzten 24 h (Fühler, Wechselbedarf, Richtung, Luftstrom, Phasen mit
  Wärmerückgewinnung, Thread-Funkstrecke) stehen im Arbeitsspeicher und werden mit der neuen Aktion `diagnose` gelesen.
- Neu für die Langzeitstatistik, je 10 min: „WRG Lüfter x Mittel 10 min“, „Phasendauer Mittel 10 min“, „Lüfter x
  innen/außen Minimum/Maximum 10 min“.
- Entfällt als Entität (über `diagnose` lesbar): Lüfter x innen/außen, Letzte Phase, Letzter Zyklus, Wechselbedarf,
  Luftstrom, Richtung Lüfter x, WRG Lüfter x letzte Phase/Zuluft/Abluft/Außenluft, Thread Router-Nachbarn/
  Sendewiederholungen/Kanal belegt. Meldungen an HA geschätzt ~175/h statt ~480/h je Twin-Knoten.
- Neustart ohne Home Assistant erst nach 30 min (bisher 15 min).
- Einstellungen, Bedienung und Busprotokoll unverändert.

## 2.10.2
- Fällt der eigene Raumsensor (SHT45/SCD41) im Betrieb aus, rechnet der Knoten nach 5 min ohne Messung mit den
  Raumwerten aus Home Assistant (Aktion `raumwerte`), Temperatur und Feuchte immer vom selben Gerät. Fehlen auch die,
  gelten die Raumwerte als unbekannt. Bisher blieb der letzte Messwert unbegrenzt stehen. Misst der Sensor wieder,
  gilt sofort er. „Eingänge“ zeigt „Raum HA (eigener Sensor ausgefallen)“.

## 2.10.1
- „Fenster nass“ ohne Geräteklasse „Feuchtigkeit“ (`moisture`): Home Assistant zeigte es wie einen Wassermelder unter
  „Sicherheit“. Name und Entity-ID bleiben, die Anzeige wechselt von „Nass/Trocken“ zu „An/Aus“.

## 2.10.0
- Raumlogik auf dem Knoten: Feuchte-Boost (3-min-Höchstwert, Taupunktabstand zur Außenluft, Nachlauf, Stärke nach
  Anwesenheit), lange Phasen, Beschlagschutz eines Fensters (Randtemperatur, Taupunktreserve, Fenster trocknen
  höchstens 3 h). Auswahl „Feuchte-Boost“ / „Beschlagschutz“ (Aus / Nur Automatik / Immer, Vorgabe Aus) und alle
  Schwellwerte als Konfigurations-Entitäten (`common/raumlogik.yaml`).
- API-Aktionen `aussenluft`, `raumwerte`, `anwesenheit`; jeder Wert gilt 30 min. Diagnose „Eingänge“.
- Außenluft (Temperatur, Taupunkt) über den Bus: Außenluft-Block in jedem 10. SYNC.
- Taupunkt aus Temperatur und Feuchte desselben Raumsensors (`room_humidity` in den Sensorpaketen).
- Entfällt: homeassistant-Sensor für die Außentemperatur (`aussentemperatur`), `common/raumtemperatur-ha.yaml`.

## 2.9.3
- Meldungen an HA weiter reduziert (~420/h je Twin-Knoten): NTC als 5-min-Mittel, „Lüfterstärke aktuell“ als
  Sollstärke, WRG Zuluft/Außenluft/Abluft als 5-min-Mittel, „Richtung Lüfter 1/2“ standardmäßig deaktiviert.
- Tagesmittel der Wärmerückgewinnung nach Phasendauer gewichtet, nur eingeschwungene Phasen.
- WRG „Abluft“ = Bezugstemperatur Raum.

## 2.9.2
- Wärmebereitstellungsgrad je Zuluftphase, 5-min-Mittel und Tagesmittel (Bezug Raumtemperatur).
- Rohwerte gedrosselt; „Phasendauer“ und „Richtungswechsel“ nur noch intern.
- Allgemeine Gerätedateien `lueftung-single.yaml` / `lueftung-twin.yaml`.

## 2.9.1
- Gerätetyp `single` statt `einzel`.

## 2.9.0
- Gerätedatei je Knoten mit Pflichtfeld `geraetetyp`, Sensoren als Zusatzpakete (neu: SHT45), Diagnosen
  „Konfiguration“ und „Sensoren“, PWM-Takt nur in der YAML, Auslauf nach Stärke (2–4 s), Single ohne Entitäten des
  zweiten Lüfters.

## 2.8.0
- Betriebsarten Entfeuchten / Turbo entfeuchten; in fester Richtung kein automatisches Abtauen.

## 2.7.0 – 2.7.1
- Abtauen nach Luftstrom, „Abtaugrund“; Bezug mit Übertrag bei Stärkewechsel, Wartezeit nach dem Abtauen.
- „Mindeststärke Grund“.

## 2.6.0 – 2.6.2
- Abtauen der Außenhaube bei Frost; „Zustand“ (Ist-Zustand nach Vorrang).

## 2.5.0
- „Letzte Phase“ / „Letzter Zyklus“.

## 2.4.0
- Lüfter-Entität für „Raumklima“.

## 2.3
- Mindeststärke.

## 2.2
- Boost, lange Phasen, Thread-Diagnose und Selbst-Neuanmeldung bei eigener Partition.

## 2.1
- Wechselbedarf je Lüfter (Abfall hinter dem Speicher), Richtungswechsel `frei` / `paare` / `gemeinsam`.

## bis 2.0
- Busprotokoll, Koordinator, Luftbilanz, Gerätekonfiguration aus Home Assistant.
