# Steuerung – Funktionsweise

Stand Firmware 2.12.0. Parameter in `code`-Schrift stehen in `firmware/common/basis.yaml` oder `steuerung.yaml` und
gelten für alle Knoten. Namen in „Anführungszeichen“ sind Entitäten in Home Assistant oder Einstellungen, die die
Integration je Knoten setzt ([home-assistant.md](home-assistant.md)).

## Koordinator und Teilnehmer

Der Knoten mit der niedrigsten Adresse eines Busses ist **Koordinator**: Er sendet jede Sekunde ein SYNC mit Phase,
Zuteilung der Richtungen und gemeinsamer Zonenstärke. Die übrigen Knoten (**Teilnehmer**) antworten mit
STATUS in ihrem Zeitschlitz. Fällt der Koordinator aus, übernimmt nach einer adressabhängigen Wartezeit der
nächste. Ohne andere Knoten läuft ein Knoten im Notbetrieb („Allein (Notbetrieb)“, höchstens `fallback_speed`
= 30 % in Automatik). Einzelheiten: [bus-protokoll.md](bus-protokoll.md).

**Sicherer Start:** Lüfter laufen erst mit Adresse, bestätigtem Gerätetyp und bekannter Phase (SYNC empfangen oder selbst Koordinator).
Ausnahme: „Erkennen“ (15 s Zuluft mit 80 %).

## Lüfteransteuerung

- **`drehzahl: spannung`** (Vorgabe): Die Stärke wird zur Lüfterspannung. Bis `staerke_min` (20 %)
  gilt `spannung_min` (7,5 V), darüber linear bis 15,2 V bei 100 %. Die Richtungs-MOSFETs schalten die
  Masse des Lüfters und sind im Lauf voll an; U6 ist Hauptschalter und Schutz (Strombegrenzung ~1 A). Die
  Flussspannung der Einspeisediode wird stromabhängig gerechnet (Restfehler ≤ 0,2 V).
- **`drehzahl: pwm`**: Die MOSFETs takten mit `pwm_frequenz` bei fester `pwm_spannung` – nur für Lüfter, die PWM
  vertragen (die inVENTer-Lüfter nicht).
- **Wechsel:** Lüfter stromlos → Auslauf (`auslauf_min` 2 s bis 30 %, bis `auslauf_max` 4 s bei 100 %) → beide
  Richtungen aus → Totzeit `dead_time` → neue Richtung → Hochlauf mit `ramp_rate`.
- **Fehler:** Meldet U6 im Lauf länger als 1 s durchgehend FLT, gehen die Lüfter aus; neuer Versuch nach
  `fault_retry`. Defekte NTC (offen/kurz) werden ungültig, dann gilt der feste Takt.

## Richtungswechsel

**Wechselbedarf je Lüfter.** Jeder Lüfter beobachtet den Fühler, an dem die Luft den Speicher verlässt: bei Zuluft
den inneren (die Zuluft wird kälter, sobald der Speicher leer ist), bei Abluft den äußeren (die Fortluft wird
wärmer, sobald der Speicher voll ist); im Sommer umgekehrt. Nach 20 s Einschwingzeit merkt er sich den besten Wert
dieser Richtung. Der Abfall seitdem, geteilt durch die `wechselschwelle` (1,5 K), ist der Wechselbedarf:
100 % = kann wechseln, 200 % = muss.

**Wer mit wem wechselt:**

- **Twin:** entscheidet für sich, wenn das Mittel seiner beiden Lüfter 100 % erreicht (die Lüfter laufen
  gegenläufig, die Bilanz bleibt gleich).
- **Single-Geräte** (`richtungswechsel`, für alle Knoten einer Zone gleich):
  - `frei` (Vorgabe): Ein Single darf allein wechseln, wenn die Luftbilanz dabei höchstens um ein Single daneben
    liegt. Sonst wechselt es mit dem Gerät der Gegenrichtung, das den höchsten Bedarf hat, sobald das Mittel
    beider 100 % erreicht – „kann + kann“, oder ein „muss“ nimmt einen Partner mit. Paare bilden sich jedes Mal neu.
  - `paare`: feste Paare nach Adressreihenfolge (1.+2., 3.+4. …), ein Paar entscheidet wie ein Twin.
  - `gemeinsam`: alle Single-Geräte gleichzeitig, abwechselnd nach Adresse.
- **Grenzen:** frühestens `min_period` (45 s), spätestens `max_period` (120 s). Findet ein „muss“ keinen Partner,
  wechselt es allein, solange die Bilanz höchstens zwei Single-Geräte daneben liegt; spätestens nach
  `max_period` + `min_period` (165 s) wechselt es in jedem Fall (Warnung im Log).
- **Ohne verwertbare Temperaturen** (innen/außen < `min_delta` = 3 K, Fühler fehlt/defekt, `adaptive: false`):
  Wechselbedarf nach Zeit, 100 % bei `fixed_period` (70 s).
- Knoten mit fester Richtung, „Aus“ oder Fehler wechseln nicht mit, zählen aber in der Bilanz.

**Phasendauer** zählt von Beginn zu Beginn, samt Umschaltpause. Feste Richtung, Abtauen und „Erkennen“ zählen nicht;
der erste Lauf danach auch nicht, damit keine Phase eine Unterbrechung enthält. An Home Assistant geht „Phasendauer
Mittel 10 min“ (Langzeitstatistik); die einzelnen Phasen stehen im Diagnosepuffer
([home-assistant.md](home-assistant.md#diagnose-auf-abruf)).

## Luftbilanz

Der Koordinator rechnet alle Luftmengen in „% eines Single-Geräts“: Stärke × Durchsatz (`twin_fan_flow` = 50 % je
Twin-Lüfter). Fehlt Zu- oder Abluft, hebt er Single-Geräte in Automatik auf der schwächeren Seite an (bis
`compensation_max`) und senkt notfalls die stärkere – aber nur, wenn auf der Gegenseite etwas läuft. Ein Twin
gleicht nicht aus.

Knoten mit **fester Richtung** (Manuell Zuluft/Abluft) zählen voll auf ihrer Seite, „Aus“ und Fehler mit null.
Der Ausgleich läuft auch bei „Stärke Stockwerk“ 0 %. Was übrig bleibt, zeigt „Luftbilanz Stockwerk“ (+ = mehr
Zuluft). Die Bilanz gilt je Bus, also je Zone („Stockwerk“ in
den beiden Entitätsnamen meint die Zone; umbenannt würden sie ihren Verlauf verlieren).

## Betriebsarten

| Betriebsart | Verhalten |
|---|---|
| Automatik | Wechselbetrieb mit der Zonenstärke, Ausgleich durch den Koordinator |
| Manuell | „Richtung manuell“ (Wechselbetrieb / Zuluft / Abluft) mit „Stärke manuell“ |
| Aus | Lüfter aus, zählt mit null in der Bilanz |
| Entfeuchten | Wechselbetrieb mit langen Phasen und „Entfeuchten-Stärke“ (70 %), bis jemand umschaltet |
| Turbo entfeuchten | wie Entfeuchten mit „Turbo-Stärke“ (100 %) |

Die **Lüfter-Entität** bündelt das für „Raumklima“: An/Aus (Betriebsart Aus bzw. zurück), Prozent (setzt „Stärke
manuell“ und Manuell, Richtung bleibt), Voreinstellungen Automatik / Wechselbetrieb / Nur Zuluft / Nur Abluft /
Entfeuchten / Turbo entfeuchten. Sie speichert selbst nichts.

**„Zustand“** zeigt, was wirklich läuft, nach Vorrang: Aus · Lüfterfehler · Erkennen · Abtauen · Zuluft · Abluft ·
Entfeuchten · Boost · Mindeststärke (bzw. deren Grund) · Automatik · Wechselbetrieb.

## Überlagerungen

Diese Eingriffe ändern weder Betriebsart noch Richtung noch Stärke; danach gilt wieder die Einstellung.

**Boost:** Wechselbetrieb mit mindestens der „Boost-Stärke“ (75 %); eine höhere eigene Stärke bleibt, „Aus“ bleibt
aus. Übersteht einen Neustart und endet spätestens nach `boost_max_duration` (8 h). Am Bus erscheint der Knoten als
„Manuell, Wechselbetrieb“.

**Lange Phasen:** Der Knoten meldet keinen Wechselbedarf, gewechselt wird erst nach `max_period`. Gehört zum Boost
und endet mit ihm. Hintergrund: Mit kurzen Phasen kühlt der Speicher die feuchte Abluft unter ihren Taupunkt, das
Wasser bleibt in der Keramik und kommt mit der Zuluft zurück. Mit 2-Minuten-Phasen wärmt die Abluft den Speicher
durch und trägt etwa doppelt so viel Feuchte hinaus; die Wärmerückgewinnung sinkt dabei deutlich. Gedacht für
Twins; bei Single-Geräten schwankt die Bilanz stärker.

**Mindeststärke:** hebt die Stärke in Manuell und Automatik an (0 = aus). Liegt sie in Automatik über der
Automatik-Stärke, läuft der Knoten wie „Manuell, Wechselbetrieb“. Der Notbetrieb begrenzt sie nicht. „Mindeststärke
Grund“ (Text) erscheint dann im „Zustand“.

Bei mehreren Eingriffen gilt der höchste Wert aus Boost-Stärke, eigener Stärke und Mindeststärke.

## Abtauen der Außenhaube

Bei Frost kondensiert feuchte Abluft an der kalten Außenhaube und friert fest; mit der Zeit geht kaum noch Luft
durch, und die Zuluft saugt die eigene Abluft wieder an. Das Abtauen bläst rechtzeitig warme Raumluft durch die
Haube.

- **Frost:** Außentemperatur unter `abtau_grenze` (+1 °C), vorbei 1 K darüber. Die Außentemperatur kommt aus Home
  Assistant über den Koordinator ([Raumlogik → Eingänge](#eingänge)); fehlt sie oder ist sie älter als 30 min, gilt
  der kälteste Wert am Fühler außen in der letzten Zuluftphase.
- **Abtauen:** mit „Abtauen bei Frost“ (je Gerät, Vorgabe aus) nach `abtau_abstand` (30 min) Frostbetrieb: alle
  Lüfter Abluft mit mindestens `abtau_staerke` (60 %). Am Bus wie „Manuell, Abluft“, die anderen gleichen aus.
- **Ende:** alle Fühler außen 1 min über 12 °C, frühestens nach 2, spätestens nach 10 min (ohne Fühler außen 5 min).
  Endet es erst nach 10 min, kommt die Wärme nicht durch („Letztes Abtauen“ 600 s, Warnung im Log).
- **Vorrang:** „Aus“, Lüfterfehler und „Erkennen“ verhindern bzw. brechen ab. „Jetzt abtauen“ geht auch ohne Frost.
  In fester Richtung ruht die Frostzeit (Zuluft bringt keine Feuchte an die Haube, Abluft hält sie warm).
- **Kosten:** grob 30–50 W je Gerät bei Frost – nur dort einschalten, wo feuchte Abluft die Haube vereisen kann
  (Bad, Küche).

### Abtauen nach Luftstrom

Statt nach festem Abstand misst der Knoten in jeder Abluftphase, wie schnell der Fühler außen warm wird:

```
k = (außen nach 40 s − außen nach 10 s) / (innen − außen nach 10 s)
```

Bei freier Haube wird der Fühler schnell warm (k um 0,4 bei 40 %), bei vereister kaum (k nahe 0). k hängt auch von
Stärke und Phasenart ab, deshalb zählt nur der Vergleich mit einem **Bezug** bei gleicher Stärke (±3 Punkte) und
Phasenart: Median aus 3 Abluftphasen je Lüfter, gemessen frühestens 8 min und 2 Phasen nach einem Abtauen, ohne
Frost, oder nach einem Stärkewechsel (dann so gesetzt, dass der Luftstrom beim alten Wert weitermacht).

- **„Luftstrom“** = Median der letzten 3 Abluftphasen in % des Bezugs, der kleinere Wert beider Lüfter.
- **Abtauen**, sobald der Luftstrom unter `abtau_luftstrom` (70 %) fällt (frühestens 10 min nach dem
  letzten), spätestens nach `abtau_spaetestens` (120 min) Frostbetrieb, und nach `abtau_abstand`, solange kein
  aktueller Wert da ist. Den Anlass zeigt „Abtaugrund“.
- Bekannte Grenze: Sonne auf der Haube erhöht k tagsüber; bei Sonnenuntergang kann deshalb einmal ein unnötiges
  Abtauen kommen.

## Raumlogik (ab 2.10.0)

Feuchte-Boost, lange Phasen und Beschlagschutz eines Fensters rechnet der Knoten selbst
(`components/luefterknoten/raumlogik.cpp`, Einstellungen in `common/einstellungen.yaml`). Ab Werk ist beides aus.

### Eingänge

Was der Knoten nicht misst, sendet Home Assistant per API-Aktion; jeder Wert gilt 30 min
([home-assistant.md](home-assistant.md#api-aktionen)):

| Wert | Quelle |
|---|---|
| Raumtemperatur, Raumfeuchte | eigener SHT45/SCD41 (Temperatur und Feuchte vom selben Sensor); ohne ihn oder nach 5 min ohne Messung (ab 2.10.2) Aktion `raumwerte` |
| Außentemperatur, Außenfeuchte | Aktion `aussenluft` an den Koordinator; er rechnet den Taupunkt und verteilt beides alle 10 s im SYNC. Ein eigener, neuerer Wert eines Teilnehmers hat Vorrang |
| Anwesenheit | Aktion `anwesenheit` (z. B. Licht im Raum an) |

Die Diagnose „Eingänge“ zeigt die Herkunft (eigener Sensor / HA / Bus) und was fehlt oder zu alt ist.

### Feuchte-Boost

Auswahl „Feuchte-Boost“: Aus / Nur Automatik / Immer.

- **Start:** Höchstwert der Raumfeuchte der letzten 3 min über „Boost ab Feuchte“ (70 %) **und** Taupunkt innen
  mindestens „Boost Taupunktabstand“ (3 K, aus bei 2 K) über dem außen – nur dann trocknet Außenluft den Raum.
- **Stärke:** „Boost-Stärke mit Anwesenheit“ (75 %) bzw. „… ohne Anwesenheit“ (100 %).
- **Ende:** unter „Boost bis Feuchte“ (55 %) noch „Boost Nachlauf“ (15 min). Der Nachlauf beendet auch einen Boost
  von Hand, der in die feuchte Phase fällt. Läuft beim Neustart ein Boost, übernimmt ihn die Raumlogik: Er endet nach
  denselben Regeln.
- **Lange Phasen:** ohne Anwesenheit und über „Lange Phasen ab Feuchte“ (75 %, aus 5 Punkte darunter).
- **Entzug:** Wird die Raumlogik nicht mehr erlaubt (Betriebsart, Auswahl), nimmt sie nur ihren eigenen Boost
  zurück. Endet der Boost nach 8 h und ist es noch feucht, startet sie ihn neu;
  lange Phasen laufen dann weiter, und das Fenstertrocknen ist wieder frei (ab 2.12.1).

### Beschlagschutz eines Fensters

Auswahl „Beschlagschutz“: Aus / Nur Automatik / Immer. Modell für den kältesten Rand eines Fensters (z. B.
Dachfenster):

```
Randtemperatur = außen + Randfaktor × (innen − außen)        Randfaktor 0,3–0,8, Vorgabe 0,5
Reserve        = Randtemperatur − Taupunkt innen
```

- **Beschlaggefahr:** Reserve 5 min unter „Beschlaggefahr unter Reserve“ (1,0 K), vorbei 15 min über 2,0 K →
  Mindeststärke „Stärke gegen Beschlag“ (40 %).
- **Fenster nass:** Reserve unter „Fenster nass unter Reserve“ (−1,5 K, vorbei über −0,5 K).
- **Fenster trocknen:** Gefahr, nass, Feuchte über „Fenster trocknen ab Feuchte“ (58 %) und niemand da →
  „Stärke bei nassem Fenster“ (70 %) mit langen Phasen, höchstens „Fenster trocknen höchstens“ (3 h) je nassem
  Fenster; nach jedem Boost-Ende oder trockenem Fenster wieder frei.

### Fehlende Werte

| fehlt | Folge |
|---|---|
| Taupunkt außen | Boost nur nach der Raumfeuchte; das Wegfallen allein startet keinen Boost |
| Außentemperatur | keine Randtemperatur; nach 30 min kein Beschlagschutz |
| Raumwerte | kein neuer Boost, kein Beschlagschutz |
| Anwesenheit | gilt als „jemand da“: leiser Boost, keine langen Phasen, kein Fenster-Trocknen |

**Anzeigen:** „Raumlogik“ (aus · bereit · Boost (Feuchte hoch) · Boost, Nachlauf · Beschlagschutz · Fenster
trocknen · Feuchte hoch, Außenluft zu feucht · keine Raumfeuchte · nicht erlaubt (Betriebsart) · Lüfter aus),
„Taupunkt“, „Taupunktabstand außen“, „Fenster Randtemperatur“, „Fenster Taupunktreserve“ (5-min-Mittel), „Feuchte
hoch“, „Außenluft trockener“, „Fenster Beschlaggefahr“, „Fenster nass“, „Fenster trocknen“.

## Wärmerückgewinnung je Phase

Je Lüfter wird jede volle Zuluftphase im Wechselbetrieb ausgewertet (Abtauen, feste Richtung, Erkennen und der
erste Lauf danach zählen nicht), im Sekundentakt über die ganze Phase:

```
Wärmebereitstellungsgrad = (Zuluft − Außenluft) / (Raum − Außenluft)
```

**Raum** ist die Raumtemperatur des Knotens (eigener Sensor oder Aktion `raumwerte`), gemittelt über die Zuluftphase
und die Abluftphase davor. Nicht der Fühler innen in der Abluft: Er sitzt am Speicher und erreicht die Raumluft in
einer Phase nicht – mit ihm käme fast 100 % heraus. Ohne Raumtemperatur, bei weniger als 3 K zwischen Raum und
Außenluft oder außerhalb 0–105 % bleibt der Grad unbekannt.

| Sensor | Wert |
|---|---|
| WRG Lüfter x Mittel 10 min | nach Phasendauer gewichtet über die in den 10 min ausgewerteten Zuluftphasen; unbekannt ohne ausgewertete Phase |
| WRG Lüfter x Tagesmittel | gleitend über 24 h (96 × 15 min), nach Phasendauer gewichtet, nur eingeschwungene Phasen (ab 20 min nach Start, Abtauen, fester Richtung oder Aus), gültig ab 30 min solcher Phasen |

Grad, Zuluft, Außenluft und Raum jeder einzelnen Phase der letzten 24 h stehen im Diagnosepuffer.

Eingeschwungen, weil nach dem Abtauen der Speicher warm ist und die folgenden Zuluftphasen deutlich zu viel zeigen.
Bei wenig Luft (≤ 30 %) erreicht der Fühler außen die Außenluft nicht ganz; der Grad liegt dann zu hoch.

## Thread-Verbindung

Diagnose im Minutentakt (auch im USB-Log): Signal, Linkqualität, Partitionswechsel, Anmeldeversuche; Router-Nachbarn,
Sendewiederholungen und Kanal belegt nur auf Abruf. Ein Router, der den Border Router eine Weile nicht hört, wird Leader einer
eigenen Partition und findet bei schwacher Strecke nicht von selbst zurück. Der Knoten meldet sich deshalb nach
3 min allein in eigener Partition selbst neu an (zuerst als Child beim Border Router), ohne Neustart. Als letzte
Stufe startet ESPHome nach 30 min ohne Home Assistant neu (`api: reboot_timeout`, bis 2.10.2 15 min); der Diagnosepuffer ist danach leer.

Erfahrung: Ein Border Router, dessen Funkchip über das Netzwerk (TCP) angebunden ist, verliert unter Last den
Funkchip („RCP failure“); die OTBR-Dokumentation rät davon ab. Ein eigenständiger Border Router ist stabiler.

## Simulation

`firmware/test/sim.cpp` simuliert Busablauf, Wärmemodell der Speicher, Vereisung der Haube und Raumlogik mit dem
unveränderten Komponenten-Code (5–14 Knoten), `test/mischbetrieb.cpp` gemischte Firmwarestände. Befehle stehen in
den Dateien und in [../firmware/README.md](../firmware/README.md#test-am-pc).
