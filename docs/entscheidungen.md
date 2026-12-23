# Designentscheidungen

Was gilt und warum. Jede Zeile beschreibt den aktuellen Stand; überholte Varianten stehen nur dort, wo sie die
Begründung verständlich machen.

## System und Kommunikation

| # | Entscheidung | Begründung |
|---|---|---|
| E1 | **RS-485 statt CAN** zwischen den Knoten | Die Leitungen liegen sternförmig (Stiche bis 50 m). CAN verlangt eine Linie mit kurzen Stichen; RS-485 halbduplex mit niedriger Baudrate verträgt die Sterntopologie. |
| E2 | **9600 Baud**, ein Bus je Stockwerk | Robust über lange Stiche ohne Abschluss an jedem Ende; reicht für 1 SYNC + 14 STATUS je Sekunde. Je Schaltschrank ein Bus, kein Hub. |
| E3 | **Kein fester Master** – Koordinator ist der Knoten mit der niedrigsten Adresse | Kein einzelner Ausfallpunkt; bei Ausfall übernimmt der nächste automatisch. |
| E4 | **Zeitschlitze statt Arbitrierung**: STATUS im festen Slot je Adresse nach dem SYNC | Deterministisch, keine Kollisionen im Normalbetrieb; doppelte Adressen werden erkannt („Adresskonflikt“). |
| E5 | **Protokoll nur hinten erweitern**, Teilnehmereinträge mit Längenangabe | Während eines OTA-Durchlaufs laufen alte und neue Firmware gemischt am Bus. |
| E6 | **ESP32-C6-WROOM-1** (PCB-Antenne) | Thread und BLE in einem Modul, günstig, von ESPHome unterstützt. |
| E7 | **Thread** zu Home Assistant, kein WLAN | ESPHome erlaubt Thread und WLAN nicht gleichzeitig; Thread bildet mit den Knoten ein Mesh. Ein WLAN-Notfall wäre eine eigene Firmware. |
| E8 | **Steuerung läuft ohne Home Assistant** | Lüftung ist Grundfunktion des Hauses; HA ist Bedienung, Anzeige und Zulieferer von Werten. |

## Lüfteransteuerung

| # | Entscheidung | Begründung |
|---|---|---|
| E9 | **Vorhandene 24 V bleiben**, die Platine erzeugt die Lüfterspannung selbst (7,5–15,2 V, Abwärtswandler U2) | Keine Umstellung der Netzteile auf 16 V; Spannungsabfall auf langen Leitungen unkritisch. |
| E10 | **Drehzahl über die Gleichspannung statt PWM** | Die inVENTer-Lüfter haben einen Eingangskondensator, der sich auf den Spitzenwert lädt; PWM wirkt kaum (100 Hz über U6: Anlauf erst ab 95 %; 40 kHz über die MOSFETs: fast immer volle Drehzahl). Der ESP verschiebt den FB-Punkt von U2. |
| E11 | **Richtungsverriegelung in Hardware** (NOR-Gatter je Lüfter) | Beide Richtungs-MOSFETs eines Lüfters können auch bei einem Firmwarefehler nicht gleichzeitig leiten. |
| E12 | **Auslauf vor dem Richtungswechsel, abhängig von der Stärke** (2 s bis 30 %, 4 s bei 100 %) | Der Lüfter soll stehen, bevor er umgepolt wird; bei kleiner Stärke reicht kürzer. |

## Richtungswechsel und Luftbilanz

| # | Entscheidung | Begründung |
|---|---|---|
| E13 | **Wechsel nach Speicherzustand**: Abfall der Temperatur hinter dem Speicher seit dem besten Wert der Phase („Wechselbedarf“), nicht gegen die Raumtemperatur und nicht im festen Takt | Gegen die Raumtemperatur liegt die Zuluft im Winter schon zu Beginn 2–3 K darunter, die Schwelle wäre sofort erreicht. Der feste Takt (Originalsteuerung 70 s) nutzt den Speicher nicht aus. |
| E14 | **Grenzen 45–120 s** je Phase, fester Takt 70 s ohne verwertbare Temperaturen | Untergrenze schützt Lüfter und Bus, Obergrenze begrenzt die Bilanzabweichung; ohne Fühler verhält sich der Knoten wie die Originalsteuerung. |
| E15 | **Luftbilanz in „% eines Single-Geräts“**, ein Twin-Lüfter zählt 50 % | Einheitliche Rechnung über alle Gerätetypen; beide Twin-Lüfter zusammen ≈ ein Single. |
| E16 | **Twin entscheidet allein**, Single-Geräte wechseln paarweise (Paare bilden sich bei jedem Wechsel neu) | Ein Twin ist in sich ausgeglichen (gegenläufig). Single-Geräte halten die Bilanz nur gemeinsam. Alternativ feste Paare oder alle gemeinsam (`richtungswechsel`). |
| E17 | **Feste Richtung zählt voll in der Bilanz**, die anderen gleichen über die Stärke aus | Ein Knoten auf „nur Abluft“ (z. B. Küche) soll das Haus nicht in Unterdruck bringen. |

## Betriebsarten und Raumlogik

| # | Entscheidung | Begründung |
|---|---|---|
| E18 | **Boost, Mindeststärke und Abtauen überlagern**, ohne Betriebsart, Richtung oder Stärke zu ändern | Wer eingreift, muss sich nichts merken und nichts zurückstellen; nach dem Eingriff gilt wieder die Einstellung. |
| E19 | **Lange Phasen zum Entfeuchten** (Wechsel erst nach 120 s) | Bei kurzen Phasen kondensiert die feuchte Abluft im kalten Speicher und kommt mit der Zuluft zurück. Lange Phasen wärmen den Speicher durch, die Abluft trägt etwa doppelt so viel Wasser hinaus (bei geringerer Wärmerückgewinnung). Unter etwa 50 % relativer Feuchte bringt das nichts. |
| E20 | **Abtauen nach Luftstrom** statt nach festem Abstand | Ein fester Abstand taut meist umsonst ab. Der Knoten misst in jeder Abluftphase, wie schnell der Fühler außen warm wird, und taut erst ab, wenn das merklich nachlässt (spätestens nach 120 min Frostbetrieb). |
| E21 | **Raumlogik auf dem Knoten** (ab 2.10.0): Feuchte-Boost, lange Phasen, Beschlagschutz eines Fensters | Läuft ohne Home Assistant weiter, keine Automationen mit Schwellwert-Helfern je Raum. HA liefert nur fehlende Werte. |
| E22 | **Gemeinsame Werte nur an den Koordinator**, der sie im SYNC verteilt | Außenluft ist für alle gleich; ein Aufruf je Bus statt je Knoten, und die Teilnehmer haben den Wert auch, wenn ihre Thread-Verbindung hakt. |
| E23 | **Sicher bei fehlenden Werten** | Taupunkt außen fehlt → Boost nur nach eigener Feuchte; Außentemperatur fehlt → kein Beschlagschutz; Anwesenheit unbekannt → „jemand da“ (leiser Boost, keine langen Phasen). Lieber zu wenig eingreifen als dauerhaft laut oder kalt. |
| E24 | **Taupunkt aus Temperatur und Feuchte desselben Sensors** | Temperatur und Feuchte von verschiedenen Orten ergeben einen falschen Taupunkt. |
| E25 | **Vorrang je Eingriff: Aus / Nur Automatik / Immer** (Vorgabe Aus) | „Nur Automatik“ greift nur ein, solange niemand von Hand bedient, und nimmt den Eingriff sonst zurück. |

## Firmware und Konfiguration

| # | Entscheidung | Begründung |
|---|---|---|
| E26 | **Einstellungen je Knoten über die Integration** (ab 2.12.0), gespeichert im Flash des Knotens | Home Assistant muss sie im Alltag nicht beeinflussen können; im Options-Dialog sind sie Administratoren vorbehalten, und der Knoten läuft ohne Home Assistant damit weiter. |
| E27 | **Eine ESPHome-Datei für alle Knoten** (ab 2.12.0), Name mit MAC-Anhang | Einmal bauen, überall einspielen. Den Gerätetyp schlägt der Knoten nur vor: Ein Twin mit zwei defekten Fühlern sieht aus wie ein Single, deshalb bleiben die Lüfter bis zur Bestätigung aus. |
| E28 | **Alle Sensoren immer enthalten, je Knoten ein- und ausschaltbar** | Ausgeschaltete werden nicht angesprochen: keine leeren Entitäten, keine I²C-Fehler im Log. Eingeschaltete, die fehlen, meldet die Diagnose „Sensoren“. |
| E29 | **Meldungen an Home Assistant drosseln**: 5- und 10-min-Werte, nur bei Änderung, Diagnose nur auf Abruf aus dem Arbeitsspeicher | Ein Knoten erzeugte anfangs mehrere tausend Zustandsänderungen je Stunde; Ziel < 500/h je Knoten für Recorder und Datenbank. Was keinen Neustart überleben muss, braucht den Recorder nicht. |
| E30 | **Wärmebereitstellungsgrad gegen die Raumtemperatur** statt gegen den Fühler innen in der Abluft | Der Fühler sitzt am Speicher und erreicht die Raumluft in einer Phase nicht; mit ihm käme fast 100 % heraus. |
| E31 | **Kernlogik als reines C++ ohne ESPHome-Abhängigkeit** testbar (`test/sim.cpp`) | Busablauf, Wärmemodell der Speicher, Abtauen und Raumlogik lassen sich am PC mit dem unveränderten Komponenten-Code simulieren. |

## Hardware

| # | Entscheidung | Begründung |
|---|---|---|
| E32 | **Alle Anschlüsse steckbar**, nur der 5-polige Buseingang am Platinenrand | Tausch einer Platine ohne Abklemmen im Lüfter. |
| E33 | **Fertig bestückt bestellen** (JLCPCB), keine SMD-Handbestückung | Stückzahl 14 + Reserve. |
| E34 | **NTC am ADC**, nicht über I²C | Die Fühler sind für die Steuerung unverzichtbar; ein I²C-Fehler soll sie nicht mitnehmen. |
| E35 | **Busabschluss per Jumper (J13)** an höchstens 1–2 Knoten je Stockwerk | Sterntopologie hat keine zwei Enden; Abschluss an jedem Knoten würde den Bus überlasten. |
| E36 | **Minus der Netzteile an genau einer Stelle mit PE** verbunden (SELV → PELV), Schirm einseitig | Definierter Bezug ohne Erdschleifen. Ausführung durch eine Elektrofachkraft. |
| E37 | **Eigenes Gehäuse neben dem Lüfter**, nur Fühler- und Motorleitungen gehen in den Kanal | Keine Elektronik im feuchten Luftstrom. |
