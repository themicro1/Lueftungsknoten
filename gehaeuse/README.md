# Gehäuse

OpenSCAD-Gehäuse v2 für die 100 × 100-mm-Platine, neben dem Lüfter montiert.

![Vorschau](vorschau.png)

- Unterteil mit 4 M3-Domen (Befestigungslöcher der Platine)
- aufgerasteter Deckel mit abgerundeter Oberseite (4 Rastzungen)
- Kabelöffnungen als dünne Ausbrechfelder (geschlossen gedruckt, bei Bedarf ausbrechen)
- 2 Senkbohrungen im Boden zur Wandmontage

| Datei | Inhalt |
|---|---|
| `luefterknoten-gehaeuse.scad` | parametrisches Modell; `part = "unterteil" \| "deckel" \| "beide"` |
| `luefterknoten-gehaeuse-unterteil.stl`, `-deckel.stl` | Druckdateien |
| `vorschau.png` | Ansicht |

Raumsensoren (SHT45, SCD41) gehören nicht über die Spannungsregler – sie messen dort zu warm. Am besten außen am
Gehäuse oder mit eigenen Lüftungsöffnungen über dem Sensor.
