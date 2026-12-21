# Busprotokoll (RS-485)

Implementierung: `firmware/components/luefterknoten/luefterknoten.cpp`. Stand Firmware 2.10.0.

## Physik

| Punkt | Wert |
|---|---|
| Schnittstelle | RS-485 halbduplex, 1 Adernpaar (A/B), Transceiver U9, DE an GPIO15 |
| Baudrate | 9600, 8N1 |
| Topologie | ein Bus je Stockwerk, sternförmig im Schaltschrank zusammengeführt |
| Abschluss | Jumper J13, an höchstens 1–2 Knoten je Bus (die am weitesten entfernten) |

## Rahmen

```
[0xA5][LEN][STOCKWERK][QUELLE][TYP][NUTZDATEN …][CRC16 lo][CRC16 hi]
```

- `LEN` = Anzahl Bytes von STOCKWERK bis Ende der Nutzdaten (höchstens 80).
- `CRC16` (Modbus) über LEN bis Ende der Nutzdaten.
- `QUELLE` = Adresse des Senders (1–14), `STOCKWERK` = Bus-Kennung; Rahmen eines anderen Stockwerks werden verworfen.
- Ein angefangener Rahmen wird nach 60 ms Pause verworfen. Eigene Rahmen gelten 500 ms lang als Echo.

| TYP | Name | Richtung | Takt |
|---|---|---|---|
| `0x01` | SYNC | Koordinator → alle | jede Sekunde |
| `0x02` | STATUS | Teilnehmer → Koordinator | jede Sekunde im eigenen Zeitschlitz |

## Zeitablauf

```
t = 0 ms      SYNC (Koordinator)
t = 90 ms     Zeitschlitz Adresse 1
t = 150 ms    Zeitschlitz Adresse 2
…             60 ms je Adresse, ein STATUS dauert ~16 ms
t ≈ 890 ms    Ende Zeitschlitz Adresse 14
t = 1000 ms   nächstes SYNC
```

Den Sendezeitpunkt setzt der ESPHome-Scheduler ab Empfang des SYNC, nicht der Takt der Hauptschleife.

## SYNC

```
[Phase][Phasenfolge][Stockwerk-Stärke][Stärke-Folge][Anzahl][Eintragslänge]
[je Teilnehmer: Adresse, Richtungsbits, Stärke, Sekunden seit Wechsel]   (Eintragslänge Bytes je Teilnehmer)
[Luftbilanz: int8, % eines Single-Geräts]
[Außenluft-Block, optional]
```

- **Phase/Phasenfolge:** aktuelle Phase des Busses und ein Zähler, an dem Teilnehmer neue Wechsel erkennen.
- **Stockwerk-Stärke/Stärke-Folge:** gemeinsamer Sollwert; ein Teilnehmer, dessen eigener Wert in HA geändert wurde,
  meldet ihn im STATUS mit neuerer Folge, der Koordinator übernimmt und verteilt ihn.
- **Einträge:** Zuteilung je Teilnehmer (Richtung je Lüfter, Stärke nach Bilanzausgleich, Sekunden seit dem letzten
  Wechsel). Ältere Koordinatoren senden 3 Bytes je Eintrag ohne die Sekunden.
- **Außenluft-Block** (ab 2.10.0, jedes 10. SYNC):

  ```
  [1][gültig: 0x01 Temperatur, 0x02 Taupunkt][T × 10 int16 LE][Tp × 10 int16 LE][Alter T min][Alter Tp min]
  ```

  Alter in ganzen Minuten, aufgerundet; 255 = ungültig. Ein Teilnehmer übernimmt den Wert, wenn er neuer ist als sein
  eigener (z. B. direkt aus HA), und behandelt ihn nach 30 min als veraltet. Ältere Firmware ignoriert Bytes hinter
  der Luftbilanz.

## STATUS

```
[Betriebsart][Lüfterzahl][manuelle Stärke][Flags][Stockwerk-Stärke][Stärke-Folge]
[Richtung manuell][Durchsatz je Lüfter in %][Wechselbedarf Lüfter 1][Wechselbedarf Lüfter 2]
```

| Feld | Werte |
|---|---|
| Betriebsart | 0 Automatik, 1 Manuell, 2 Aus. Boost, Mindeststärke, Entfeuchten und Abtauen erscheinen als Manuell mit der wirksamen Stärke und Richtung |
| Lüfterzahl | 1 Single, 2 Twin |
| Flags | `0x01` Speicher am Ende (für ältere Koordinatoren), `0x02` Wechselbedarf ausgewertet, `0x04` Fehler, `0x08` lange Phasen |
| Richtung manuell | 0 Wechselbetrieb, 1 Zuluft, 2 Abluft |
| Durchsatz je Lüfter | 1–200 % (Single 100, Twin 50) |
| Wechselbedarf | 0–200 %, `0xFF` = keiner (z. B. lange Phasen, ungültig) |

Fehlen hintere Felder (ältere Firmware), setzt der Koordinator Standardwerte (Wechselbetrieb, 100 %, Wechselbedarf
aus dem Flag „Speicher am Ende“).

## Koordination und Fehlerfälle

| Fall | Verhalten |
|---|---|
| Teilnehmer meldet sich 5 s nicht | gilt als weg |
| Knoten 10 s allein | Notbetrieb („Allein (Notbetrieb)“), höchstens `fallback_speed` in Automatik |
| STATUS von niedrigerer Adresse beim Koordinator | Koordinator gibt ab |
| Kein SYNC mehr | nach adressabhängiger Wartezeit übernimmt der Knoten mit der niedrigsten Adresse (Simulation ~7 s), aus der zuletzt gehörten Zuteilung – kein zusätzlicher Richtungswechsel |
| Rahmen mit eigener Adresse von außen, oder 10 SYNC ohne eigenen Eintrag | „Adresskonflikt“ (30 s angezeigt) |
| CRC-Fehler | Rahmen verworfen, Warnung im Log |

## Erweiterbarkeit

Neue Felder werden nur hinten angehängt; Empfänger lesen, was sie kennen, und setzen fehlende Felder auf
Standardwerte. Die Teilnehmerliste im SYNC trägt ihre Eintragslänge mit. So bleiben Knoten mit verschiedenen
Firmwareständen während eines OTA-Durchlaufs verträglich (simuliert mit `firmware/test/mischbetrieb.cpp`).
