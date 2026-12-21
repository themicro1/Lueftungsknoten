# Lüfterknoten – externe Beschaffungsliste (nicht über JLCPCB)

Stand: 25.09.2026 · Basis: 15 Platinen / 14 Knoten (12 Einzellüfter, 2 Twin-Geräte)

Alle Bauteile auf der Platine kommen über die JLCPCB-Bestückung (siehe BOM). Diese Liste enthält
nur das, was separat bestellt werden muss: Gegenstecker, Kabel, Fühler und Sensoren.

## 1. Gegenstecker für die Platinen-Steckverbinder

| Für | Teil | Hersteller / MPN | Bezug | je Board | Menge (15 Boards) | Hinweis |
|---|---|---|---|---:|---:|---|
| J2, J3 (Lüfter, 3-pol.) | Schraubstecker 3,5mm, 3-pol. | Cixi Kefa KF2EDGK-3.5-3P | LCSC **C440848** | 2 | 30 (+ Reserve) | passt zum Sockel KF2EDGV-3.5-3P |
| J4–J7 (NTC, 2-pol.) | Schraubstecker 3,5mm, 2-pol. | Cixi Kefa KF2EDGK-3.5-2P | LCSC **C440847** | 4 | 60 (+ Reserve) | passt zum Sockel KF2EDGV-3.5-2P |
| J13 (RS-485-Terminierung) | Jumper-Brücke 2,54mm | generisch | LCSC / TME | 1 | 15 | im Normalfall **offen** (Stern ohne Terminierung) |

Hinweis: Die Stecker direkt bei **LCSC** bestellen. Teile aus der JLCPCB-Teilebibliothek werden nicht separat verschickt.

## 2. Temperaturfühler Wärmetauscher (J4–J7)

| Teil | Hersteller / MPN | Bezug | Menge | Hinweis |
|---|---|---|---:|---|
| NTC 10 kΩ ±1 %, B(0/50 °C) = 3964 K ±1 %, epoxidbeschichtet, 100 mm Kabel, 28 AWG | **Molex 2152743607** (Serie 215274) | Mouser / DigiKey | **32** (+ ca. 4 Reserve) | 2 je Einzellüfter (innen/außen), 4 je Twin-Knoten |
| Verlängerungskabel, 2-adrig (z. B. LiYY 2×0,14–0,25 mm²) | generisch | Elektronikhandel | nach Einbaulänge | Fühlerkabel ist nur 10 cm lang |
| Schrumpfschlauch **mit Innenkleber** | generisch | Elektronikhandel | – | Lötstelle Fühler/Verlängerung abdichten (Kondenswasser außen) |
| Aderendhülsen 0,25–0,5 mm² | generisch | Elektronikhandel | – | für die Schraubstecker |

Firmware: `b_constant: 3964`, `reference_temperature: 25°C`, `reference_resistance: 10kOhm`, Messaufbau `DOWNSTREAM`.
Fühler eines Lüfters paarweise abgleichen (Offset in gleicher Luft ermitteln).

## 3. Feinstaubsensor (J8, optional je Raum)

| Teil | Hersteller / MPN | Bezug | Menge | Hinweis |
|---|---|---|---:|---|
| Feinstaubsensor PM1/2,5/4/10 | **Sensirion SPS30** | Mouser / DigiKey | nach Raumplanung | 5 V, Stecker JST ZH 5-pol. |
| Sensorkabel JST ZH 5-pol., ZHR-5 an **beiden** Enden, **1:1 verdrahtet** | z. B. JST A05ZR05ZR28H102A oder kompatibel | DigiKey / Mouser | 1 je SPS30 | günstige Kabel sind oft gekreuzt: vor dem Einstecken durchmessen |

Betrieb über **I²C** (SEL an GND auf der Platine), I²C-Adresse 0x69, Bustakt max. 100 kHz. Sensor nahe am Knoten montieren (kurzes Kabel, bis ca. 20 cm).

## 4. Luftqualitätssensoren (J11/J12, I²C, optional je Raum)

| Teil | Hersteller / MPN | Bezug | Menge | Hinweis |
|---|---|---|---:|---|
| CO₂ / Temperatur / Feuchte | **Sensirion SCD41** auf Breakout-Modul (3,3 V, I²C) | Mouser / DigiKey / Adafruit / Berrybase | nach Raumplanung | Originalteil kaufen, Fälschungen im Umlauf |
| VOC-/NOx-Index | **Sensirion SGP41** auf Breakout-Modul (3,3 V, I²C) | wie oben | nach Raumplanung | Feuchtekompensation über SCD41 |
| Anschlusskabel 4-adrig | generisch | – | 1 je Modul | 3V3 / GND / SCL / SDA, kurz halten |

## 5. Mechanik

| Teil | Menge | Hinweis |
|---|---:|---|
| Gehäuse je Knoten | 14 | eigenes Gehäuse neben dem Lüfter |
| Schrauben/Abstandsbolzen M3 | 4 je Board | Befestigungslöcher H1–H4, Ø 3,2 mm |

## Nicht mehr extern (inzwischen über JLCPCB)

J1 (KF128), J2/J3 und J4–J7 (KF2EDGV-Sockel), J8 (JST B5B-ZR), J11/J12 (KF205R), J13 (Stiftleiste),
R31/U12 und alle übrigen Bauteile. In der Variante "ohne USB" entfällt der USB-Teil vollständig.
