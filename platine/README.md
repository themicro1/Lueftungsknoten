# Platine

Knotenplatine 100 × 100 mm, 2 Lagen, 112 Bauteile, bei JLCPCB bestückt. Entworfen in Flux; das KiCad-Projekt in
[`rev-gebaut/`](rev-gebaut/) ist aus den Flux-Exportdaten (IPC-2581 + D356-Netzliste) rekonstruiert.

## Baugruppen

| Bauteil | Aufgabe |
|---|---|
| ESP32-C6-WROOM-1-N8 | Steuerung, Thread, BLE |
| U1 TPS1663x | Eingangsschutz 24 V (Strombegrenzung 3 A, Überspannung 29,8 V) |
| U2 LM76003 | Abwärtswandler für die Lüfter, 15,2 V, per FB-Einspeisung auf 7–15,2 V absenkbar |
| AP63203 / AP63205 | 3,3 V / 5 V |
| U6 TPS25921 | Lüfterversorgung: Hauptschalter und Schutz (~1 A), Fehlerausgang FLT |
| Q1–Q4 | Richtungs-MOSFETs (schalten die Masse der Lüfter) |
| U7/U8 SN74LVC02 | Richtungsverriegelung je Lüfter |
| U9 | RS-485-Transceiver |
| STUSB4710 + Umfeld | USB-PD-Ausgang (optional, siehe Variante „kein USB“) |
| J1 | Bus 24 V / BUS− / COM + RS-485 A/B |
| J2/J3, J4–J7 | Lüfter, NTC |
| J8, J11/J12 | SPS30, I²C-Sensoren |
| J9 | USB-Debug / UART |
| J13 | RS-485-Abschluss (Jumper) |

Anschlussbelegung und GPIO: [../docs/verkabelung-einbau.md](../docs/verkabelung-einbau.md).

## Nacharbeiten vor dem ersten Einschalten

Die gebaute Revision hat Fehler, die vor dem ersten Einschalten behoben werden müssen:

1. **D1 um 180° drehen** – im Layout verpolt, schließt sonst die 24 V kurz (wird heiß). Kontrolle per
   Diodenmessung ohne Spannung: rot an 24 V, schwarz an BUS− → „OL“.
2. **SW1 und SW2 entfernen** (oder um 90° gedreht einlöten) – so bestückt halten sie EN und BOOT dauerhaft auf GND.
3. **10 kΩ von GPIO8 nach 3,3 V** – GPIO8 (Modul-Pad 10, rechte Modulseite, 5. Pad von oben) ist unbeschaltet;
   ohne Pull-up klappt der Download-Modus nicht. 3,3 V z. B. am R9-Pad, das nicht an BOOT hängt.
4. **R2 auslöten (ersatzlos)** – zieht SHDN von U1 über 100 kΩ auf 24 V; der Pin verträgt nur wenige Volt. Lief
   eine Platine schon mit R2, ist U1 vermutlich beschädigt (hinter U1 ohne Last deutlich unter 22,5 V, U1 wird
   unter Last heiß) → U1 tauschen (TPS16630PWPR).
5. **RT von U2 freischneiden** – RT (Pin 10) hängt an den AGND-Pins 14/15 („not designed to be shorted to
   ground“). Schnitt auf der Unterseite: kurze Leiterbahn zwischen den beiden Vias rechts neben U2 (senkrecht, ca.
   1,2 mm). Danach schaltet U2 mit 500 kHz. Kontrolle ohne Spannung: kein Durchgang zwischen den beiden Vias.
6. **C3 auslöten (ersatzlos)** – dVdT-Kondensator an U1. Mit C3 schaltet U1 nur halb durch (~10–11 V statt
   ~23 V), U1 wird heiß, der ESP startet mit „Brownout“ neu. Ohne C3 schaltet U1 in ~0,5 ms ein (laut TI zulässig).
7. **Lüfterspannung einstellbar machen** – die inVENTer-Lüfter regeln die Drehzahl über die Gleichspannung, nicht
   über PWM. Der ESP senkt die 15,2 V von U2 über dessen FB-Eingang ab:

   ```
   GPIO5 (Modul-Pad 5) ── Draht ── 10k ──┬──►|── 22k ── R4, Pad „FB“ (≈ 1,0 V im Betrieb)
                                         1µF  1N4148
                                          │
                                   R4, Pad „GND“ (0 V)
   ```

   Teile direkt an R4 (10 kΩ rechts neben U2), nur der Draht geht zum ESP-Modul (Pad 5 = 5. Pad vom Antennenende).
   Elko mit Plus an den Knoten, 1N4148 mit Kathode Richtung 22 kΩ. **Alles knapp aufbauen** und von L1/U2 weg
   führen – lange Beine an der FB-Seite fangen Schaltflanken ein (Pfeifen, U2 wird warm). GPIO5 aus → 15,2 V,
   voll an → ~7 V.

   Variante ohne Diode: R4 auf 12 kΩ, 47 kΩ statt 22 kΩ, in `firmware/common/steuerung.yaml` `r_bottom: 12kOhm`,
   `r_inject: 57kOhm`, `diode: false`. Ohne den Tausch von R4 auf keinen Fall ohne Diode (bis 19,6 V).

Gemessene Kennlinie nach Nacharbeit 7: 15 % → 8,8 V, 35 % → 10,0 V, 65 % → 12,4 V, 80 % → 13,5 V,
95 % → 14,4 V, 100 % → 15,2 V.

## Für die nächste Platinenversion

- D1: Pins tauschen (Kathode an 24 V); D6: Pins 2/3 tauschen
- R2 und C3 nicht bestücken
- Lüfterspannung einstellbar vorsehen (wie Nacharbeit 7)
- U2: RT (Pin 10) nur an R5, AGND-Pins 14/15 an GND
- GPIO8: 10 kΩ Pull-up nach 3,3 V
- SW1/SW2: Footprint-Ausrichtung korrigieren
- RS485_DE: 10 kΩ Pull-down nach GND (sonst kann ein Knoten während Reset/Boot den Bus kurz stören)
- Elko am 24-V-Eingang (z. B. 220 µF/35 V, 105 °C) gegen „singende“ Keramikkondensatoren und Überschwinger beim
  Anstecken
- Massefläche auf beiden Lagen (U1 und die Wandler können ihre Wärme sonst kaum abgeben)
- USB-PD: STUSB4710 ist schlecht verfügbar → Alternative IP2736U_EF prüfen

## Variante „kein USB“

28 Positionen nicht bestücken: J10, U12, Q5, R31, U13, L4, C29, C30, R30, C37, C27, C28, R26, R27, C25, C26, C38,
R32, C32, R33, C33, R39, R40, C34, R41, R28, R29, C39. Es bleiben D8 und J9 (Debug-USB), U2, Q1–Q4; die BOM
schrumpft von 50 auf 40 Zeilen.

## Dateien

| Datei | Inhalt |
|---|---|
| `rev-gebaut/luefterknoten-steuerung.kicad_pcb` | Layout mit Bauteilpositionen und Routing aus den Flux-Daten |
| `rev-gebaut/luefterknoten-steuerung.kicad_sch` | Schaltplan (generische Symbole, Verbindungen über Netz-Labels, elektrisch geprüft: 92 Netze, keine offenen Pins) |
| `rev-gebaut/jlcpcb-bom.csv`, `centroid-placement.csv` | BOM und Bestückungsdaten für JLCPCB |
| `rev-gebaut/vollstaendige-teileliste.csv` | alle Teile mit Bezugsquelle |
| `rev-gebaut/externe-beschaffungsliste-v2.md` | Teile, die nicht über die Bestückung kommen (Gegenstecker, NTC, Sensoren) |
| `rev-gebaut/drc_report.txt` | DRC-Bericht der Rekonstruktion |

**Einschränkungen der Rekonstruktion:** ~129 kleine Lücken im Routing (DRC „unconnected_items“), funktionale statt
Bibliotheks-Footprints, keine Kupferzonen, Befestigungslöcher fehlen (NPTH Ø 3,2 mm), Nacharbeiten oben nicht
eingearbeitet. Als Referenz und Ausgangspunkt für die nächste Revision gedacht, nicht zum direkten Fertigen.
