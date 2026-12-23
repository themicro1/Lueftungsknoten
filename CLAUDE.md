# CLAUDE.md – Arbeitsregeln für dieses Repository

Lüftungsknoten: ESPHome-Firmware, Platine und Gehäuse für eine eigene Steuerung von inVENTer-Pendellüftern.
Sprache in Code-Kommentaren, Doku und Commits: **Deutsch**.

## Struktur

- `docs/` – öffentliche Dokumentation (aktueller Stand und Designentscheidungen, keine Entwicklungshistorie)
- `firmware/` – ESPHome-Projekt; Kernlogik in `components/luefterknoten/` (C++), Simulation in `firmware/test/`
- `platine/` – KiCad-Rekonstruktion der gebauten Platine, BOM, Nacharbeiten
- `gehaeuse/` – OpenSCAD/STL
- Die Home-Assistant-Integration liegt in einem eigenen Repo (`themicro1/HA-Lueftungsknoten`); die Schnittstelle
  (API-Aktionen, Entitäten) ist in `docs/home-assistant.md` beschrieben – bei Änderungen dort mitpflegen.

## Harte Regeln

- **Keine Secrets**: `secrets.yaml`, Thread-Netzwerkschlüssel/TLV, API-Schlüssel, Bundles mit echten Secrets nie
  einchecken und nie in Ausgaben zeigen. Platzhalter: `thread_tlv: 0e080000000000000000`,
  `api_key: UExBVFpIQUxURVItQklUVEUtRVJTRVRaRU4tMDAwMCE=`.
- **Keine personenbezogenen Daten** (Namen, Adressen, Raumnamen mit Personen) in Code, Doku, Testdaten.
- **Entitätsnamen nicht ändern**: gespeicherte Einstellungen und HA-Entity-IDs hängen daran. Neue Entitäten nur
  ergänzen; vor einem Release die sichtbaren Entitäten mit der Vorversion vergleichen.
- **Busprotokoll nur hinten erweitern** (gemischte Firmwarestände während OTA). Änderungen in
  `docs/bus-protokoll.md` nachziehen.
- **Meldungsrate an HA im Blick halten** (Ziel < 500 Zustandsänderungen/h je Knoten): neue Sensoren mit
  `throttle_average`/Delta-Filter, Diagnosen selten.
- Standard ist sicheres Verhalten bei fehlenden Werten (siehe `docs/steuerung.md`, „Fehlende Werte“).

## Prüfen vor jedem Commit an der Firmware

```bash
cd firmware
cp secrets.example.yaml secrets.yaml   # falls nicht vorhanden; Platzhalter reichen
for f in lueftungsknoten d-4-lueftung-bb3884 o-1-lueftung-bb4e28 o-4-lueftung-bb4e14 o-5-lueftung-bb4e64 lueftung-single lueftung-twin; do
  esphome config $f.yaml > /dev/null || echo "FEHLER $f"
done
g++ -std=gnu++20 -O1 -Wall -I test/fake -I components/luefterknoten \
    test/sim.cpp components/luefterknoten/luefterknoten.cpp components/luefterknoten/raumlogik.cpp -o sim
./sim 0 raum && ./sim | grep -c FEHLER     # erwartet: 0
```

Versionsnummer: `firmware/common/basis.yaml` (`version:`), dazu `CHANGELOG.md`.

## Lizenzen

`firmware/` GPL-3.0, `platine/`, `gehaeuse/`, `docs/` und übrige Dateien CC BY-NC-SA 4.0 mit Zusatzerlaubnis
Selbstkostenpreis (siehe `LICENSE`). Fremdcode nur übernehmen, wenn seine Lizenz dazu passt.
