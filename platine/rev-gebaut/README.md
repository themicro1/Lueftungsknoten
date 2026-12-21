# Lüfterknoten-Steuerung – aus Flux-Daten rekonstruiertes KiCad-Projekt

Dieses Board wurde direkt aus euren echten Flux-Exportdaten (IPC-2581 + D356-Netzliste)
rekonstruiert – nicht neu erfunden. Alle Positionen, Footprint-Maße, Netzverbindungen und
das **komplette Routing** stammen aus der tatsächlichen, bereits optimierten Flux-Platine.

## Was übernommen wurde (verifiziert)

- **112 Bauteile** an ihren echten Positionen und Drehwinkeln
- **524 Pads**, jedes einzeln per Koordinatenabgleich (< 0,1mm Abweichung) dem korrekten
  Netz aus der D356-Datei zugeordnet
- **87 Netze**
- **Echte Pad-Maße und -Formen** aus den originalen Padstack-Definitionen
- **1546 Leiterbahnsegmente + 269 Vias** – das komplette reale Routing aus der IPC-2581-Datei
  extrahiert (F.Cu und B.Cu, mit realen Leiterbahnbreiten je Leistungspfad)
- **Board-Umriss**: 100×100mm an der realen Position aus dem IPC-2581-Profil

## Was noch zu tun ist

- **129 kleine Lücken im Routing** (DRC: "unconnected_items") – meist Sub-mm- bis wenige-mm-
  Abstände zwischen zwei Segmenten desselben Netzes, keine komplett fehlenden Verbindungen.
  Teils echte offene Punkte aus dem Original (z.B. der in Flux' eigenen Reparatur-Dokumenten
  dokumentierte USB_PD_REG_OUT-Airwire), teils Stoßstellen, die bei der Segment-Extraktion
  nicht exakt zusammengefunden haben. Im KiCad-Rastnest sofort sichtbar und schnell zu
  schließen.
- **Footprints sind funktional, nicht hübsch** – nummerierte Pads an den richtigen
  Positionen, keine Bibliotheks-Footprints mit Bauteilumriss/Beschriftung.
- **DRC-Bericht beigelegt** (`drc_report.txt`, 933 Meldungen): größter Anteil Clearance/
  Solder-Mask an den eng gepackten QFN-Reglern (deckt sich mit den in den Flux-Dokumenten
  selbst genannten Engstellen), Rest überwiegend kosmetisch (Silk).
- Keine Kupfer-Zonen/Flächenfüllungen übernommen (falls das Original welche hatte)
- Keine Bohrungen für die 2 M3-Befestigungslöcher (bekannt: NPTH Ø3,2mm bei ca. (-43,31)
  und (41,-40) mm relativ zur Boardmitte – lassen sich schnell manuell ergänzen)


## Neu: Schaltplan (`luefterknoten-steuerung.kicad_sch`)

Zusätzlich zum Board gibt es jetzt einen vollständigen, elektrisch verifizierten Schaltplan:

- **112 Bauteile**, als generische Rechteck-Symbole mit den echten Pin-Nummern (keine
  hübschen Bibliothekssymbole, aber elektrisch exakt)
- **Verbindung über Labels statt gezeichneter Wires**: jeder Pin trägt ein Netz-Label statt
  einer gezogenen Leitung – Standardvorgehen bei automatisiert erzeugten Schaltplänen,
  elektrisch vollkommen gleichwertig
- **Verifiziert per KiCad-Netzlisten-Export**: 0 unverbundene Pins, 92 Netze – die BUS-,
  3V3-, 24V_PROTECTED- usw. Netze verbinden korrekt alle zugehörigen Bauteile
- Bauteile grob nach Referenz sortiert in einem Raster angeordnet (A2-Blattgröße) – keine
  funktionale Gruppierung nach Schaltungsblöcken
- Reale Bauteilwerte (Widerstands-/Kapazitätswerte, MPNs) aus der Flux-BOM übernommen, wo
  vorhanden

**Praktischer Nutzen:** Der Schaltplan dient vor allem als elektrische Referenz/Dokumentation
und zum Cross-Check beim Routen (bei Bedarf "Highlight Net" nutzen) – nicht als Blatt zum
Ausdrucken. Für eine wirklich lesbare Darstellung lohnt es sich, die Bauteile in KiCad nach
Funktionsblock neu anzuordnen und echte Wires statt Labels zu ziehen, wo es die Übersicht
verbessert.
