# Verkabelung und Einbau

## Busanschluss J1

| Anschluss | Pin | Belegung |
|---|---|---|
| J1B (KF128-5.0-3P) | oben | +24 V |
| | Mitte | BUS− (Masse) |
| | unten | COM – über R34 (100 Ω) an BUS− (RS-485-Bezug), frei lassen |
| J1A (KF128-5.0-2P) | 1 | RS-485 A |
| | 2 | RS-485 B |

Beispiel-Belegung einer vorhandenen 5-adrigen Leitung: Schwarz +24 V, Blau BUS−, Braun A, Grau B, Grüngelb frei
(beidseitig isoliert, nie für etwas anderes). Leitung als „24 V DC / RS-485“ kennzeichnen.

## Erdung und Netzteil

- Den mittleren J1-Anschluss **nicht am Knoten erden**. Das Minus der Netzteile an genau einer Stelle (am Netzteil
  im Verteiler) mit PE verbinden (SELV → PELV, DIN VDE 0100-410). Schirm nur einseitig. Plus verschiedener
  Netzteile nie verbinden. **Ausführung durch eine Elektrofachkraft.**
- Ein Hutschienennetzteil (24 V) kann bei Kleinstlast (20–40 mA je Platine) in einen Pausenbetrieb gehen und summen
  (~1 V Spitzen). Für die Platinen harmlos (Schutzdiode ab ~33 V, Überspannungsabschaltung von U1 bei 29,8 V).
  Abhilfe: Elko 1000–2200 µF/35 V Low-ESR am Netzteilausgang bzw. 220–470 µF/35 V an der Platine.

## Busabschluss J13

Je Stockwerk an höchstens 1–2 Knoten (die am weitesten entfernten), nie an allen. Normal offen.

## Lüfter und Fühler

| Anschluss | Belegung |
|---|---|
| J2 / J3 (KF2EDGV-3.5-3P) | Lüfter 1 / Lüfter 2 |
| J4–J7 (KF2EDGV-3.5-2P) | NTC-Fühler (NTC 1/2 gehören zu Lüfter 1, NTC 3/4 zu Lüfter 2; innen/außen in HA am Messwert prüfen) |

Fühler: NTC 10 kΩ, B = 3964 K (z. B. Molex 2152743607), 2 je Single, 4 je Twin. Lötstelle zur Verlängerung mit
Kleber-Schrumpfschlauch abdichten (Kondenswasser).

## Sensoren

| Anschluss | Belegung |
|---|---|
| J11 / J12 (I²C, 4-pol.) | 1 3,3 V · 2 GND · 3 SCL · 4 SDA – SHT45 (0x44), SCD41 (0x62), SGP41 (0x59) |
| J8 (JST ZH 5-pol.) | 1 5V_SENS · 2 SDA · 3 SCL · 4 BUS− (SEL) · 5 BUS− – SPS30 (0x69) im I²C-Betrieb |

I²C höchstens 100 kHz (SPS30), Kabel ≤ 20 cm. R6/R10 (4,7 kΩ) sind die einzigen Pull-ups und müssen bestückt sein.
SPS30-Kabel 1:1 (günstige Kabel sind oft gekreuzt – vor dem Einstecken durchmessen). Raumsensoren nicht über den
Spannungsreglern montieren (Eigenerwärmung).

## Debug-Stiftleiste J9 (1×8, 2,54 mm)

| Pin | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 |
|---|---|---|---|---|---|---|---|---|
| Signal | 3V3 | GND | BOOT | EN | RX | TX | USB D− | USB D+ |

Alternativ USB-UART (3,3 V): TX → J9-5, RX → J9-6, GND → J9-2.

## GPIO-Belegung (ESP32-C6)

| GPIO | Funktion |
|---|---|
| 0, 1, 2, 3 | NTC 1–4 (ADC) |
| 4 | VBUS-Messung (nur USB-Variante) |
| 5 | Lüfterspannung (Einspeisung in FB von U2, Nacharbeit 7) |
| 6 / 7 | I²C SDA / SCL |
| 8 | Strapping (Pull-up nötig, Nacharbeit 3) |
| 10 / 11 | U6 Lüfterversorgung EN / FLT |
| 12 / 13 | USB-Debug |
| 15 / 22 / 23 | RS-485 DE / TX / RX |
| 16 / 17 | UART0 (J9) |
| 18 / 19 | Lüfter 1 DIR1 / DIR2 |
| 20 / 21 | Lüfter 2 DIR1 / DIR2 |

## Einbau im Lüfter (inVENTer)

- Herstellervorgabe: Keramikspeicher zuerst ganz nach außen bis zum Anschlagband schieben, dann das Lüftermodul
  (Typenschild zur Keramik) leicht anliegend einschieben, nicht drücken. Beim Twin sitzt der Filter am Lüftermodul,
  der Schalldämmeinsatz wird angeschraubt.
- **NTC-Fühler:** je Halbscheibe etwa im Flächenschwerpunkt, ~4 cm von der Fuge zwischen den Hälften, im oberen
  Drittel (unten sammelt sich Tauwasser), 3–5 mm frei vor der Stirnfläche, mit Kabelbinder durch die Zellen. Kabel
  flach über den Schaumstoffrand führen (sonst Luftspalt an der Keramik vorbei), Abstand zu Lüfterflügeln und Gitter.
- Keramik nach dem Spülen gut austrocknen lassen (ausklopfen, nicht auf die Heizung wegen der Schaumstoffdichtung) –
  Restwasser friert bei Frost am äußeren Ende fest.
- Knotengehäuse neben dem Lüfter, nicht im Luftstrom ([../gehaeuse/README.md](../gehaeuse/README.md)).
