# Inbetriebnahme, Updates, Bundles

Vorher: Platinen-Nacharbeiten erledigen ([../platine/README.md](../platine/README.md#nacharbeiten-vor-dem-ersten-einschalten)).

## Vorbereitung

1. ESPHome installieren (geprüft mit 2026.11.2), Projekt `firmware/` öffnen.
2. `secrets.yaml` aus `secrets.example.yaml` anlegen:
   - `thread_tlv`: Home Assistant → Einstellungen → Thread → Netzwerk → „Aktiver Datensatz (TLV)“
   - `api_key`: 32 Byte Base64 (z. B. `openssl rand -base64 32`)

## Erstes Flashen (USB über J9)

1. Versorgung über die 24 V an J1B. **J9-1 (3V3) nie mit 5 V verbinden.** Zum Flashen reichen GND, D−, D+
   (J9-2, -7, -8).
2. Download-Modus: BOOT halten, EN tippen, BOOT loslassen. Ohne Taster: J9-3 (BOOT) mit J9-2 (GND) verbinden, neu
   starten, flashen, Draht entfernen, neu starten. Ohne Firmware meldet sich der USB-Port ständig an und ab – das ist
   der leere Flash.
3. Flashen: `esphome run lueftungsknoten.yaml`, dieselbe Datei für Single und Twin. Der Knoten meldet sich als
   „Lüftung xxxxxx“ (letzte 6 Stellen der MAC).
4. Im USB-Log steht jede Minute `[thread] Rolle: …`: `detached` = sucht das Netz (meist falscher Thread-Datensatz
   oder Router außer Reichweite), `child`/`router`/`leader` = verbunden.

## Einrichten in Home Assistant

Braucht die Integration [HA-Lueftungsknoten](https://github.com/themicro1/HA-Lueftungsknoten) ab 0.7.0 und ein
Administratorkonto. Sie speichert alles im Knoten; danach läuft er auch ohne Home Assistant.

1. Gerät hinzufügen (ESPHome-Integration, API-Schlüssel). Ohne Adresse und bestätigten Typ bleiben die Lüfter aus.
2. Lüftungsknoten → „Konfigurieren“ → „Knoten einrichten“ → Knoten wählen.
3. **„Erkennen“:** Die Lüfter dieses Knotens laufen 15 s mit 80 % Zuluft. So findet man den Einbauort.
4. **Name, Zone, Adresse, Typ und Sensoren** eintragen:
   - Adresse im ganzen Haus eindeutig. Ab der Adresse nimmt der Knoten am Bus teil.
   - Typ prüfen: Vorgeschlagen wird Twin, sobald Fühler 3 oder 4 antwortet. Ein Twin mit zwei fehlenden Fühlern sieht
     aus wie ein Single.
   - Sensoren auf „Automatisch suchen“ lassen: Gefundene bleiben ein. Nur wer beim Suchen fehlte, wird beim nächsten
     Start wieder gesucht. Was nicht gesteckt ist, auf „Aus“ stellen.
   - Der Knoten startet danach von selbst neu.
5. Richtung prüfen: „Erkennen“ bläst immer Zuluft. Kommt die Luft heraus, die Drehrichtung dieses Lüfters tauschen.
6. Optional NTC-Abgleich: beide Fühler eines Lüfters in gleicher Luft messen, Unterschied eintragen. Für die Steuerung
   nicht nötig (sie wertet Änderungen und Unterschiede ≥ 3 K aus).
7. Lüfterspannung prüfen: „Lüfterspannung“ (Diagnose) mit dem Messgerät an C6/C7 vergleichen. Läuft ein Lüfter nicht
   sicher an, `spannung_min` in `lueftungsknoten.yaml` erhöhen; das gilt für alle Knoten.
8. Raumlogik nach Bedarf: Feuchte-Boost und Beschlagschutz auf „Nur Automatik“, Quellen in der Integration wählen.

Ohne die Integration geht es über die Aktion `einstellen`
([home-assistant.md](home-assistant.md#einrichtung-über-die-integration)).

**Doppelte Adresse:** „Adresskonflikt“ meldet ein Knoten, wenn er Rahmen mit seiner eigenen Adresse hört oder ihn
der Koordinator 10 SYNC lang nicht führt – meist senden zwei Knoten im selben Zeitschlitz.

## Updates (OTA über Thread)

Einmal bauen, dann jeden Knoten nacheinander bespielen; über Thread dauert es je Knoten mehrere Minuten:

```bash
esphome compile lueftungsknoten.yaml
for k in lueftung-bb3884 lueftung-bb4e28; do
  esphome upload lueftungsknoten.yaml --device $k.local
done
```

Den Namen zeigt die Diagnose „Hostname“. Ohne `--device` bietet ESPHome die im Netz gefundenen Knoten zur Auswahl an.
Knoten mit verschiedenen Firmwareständen vertragen sich am Bus während des Durchlaufs.

Einstellungen liegen im Flash der Platine. Nach einem **Platinentausch** neu einrichten. Die
Diagnosedatei der Integration enthält alle Werte; vor einem geplanten Tausch herunterladen.

### Umstieg von 2.11.x

1. Integration 0.7.0 zuerst installieren; sie kann auch ältere Firmware.
2. Eigene Werte für Wechselschwelle, Mindestspannung/-stärke und die Abtau-Parameter notieren. Weichen sie von den
   Vorgaben ab, in `lueftungsknoten.yaml` eintragen, sie gelten dann für alle Knoten.
3. Den Knoten **einmal mit seiner bisherigen Gerätedatei** auf 2.12.0 bringen. Er übernimmt dabei Gerätetyp, Stockwerk
   und alle gespeicherten Einstellungen; vorhandene Sensoren findet er selbst.
4. Danach auf `lueftungsknoten.yaml` wechseln, dabei als Ziel den **alten** Hostnamen angeben:
   `esphome upload lueftungsknoten.yaml --device d-4-lueftung-bb3884.local`. Der Knoten heißt im Netz danach
   `lueftung-bb3884`.

Wer Schritt 3 auslässt, muss den Gerätetyp in der Integration bestätigen; bis dahin bleiben die Lüfter aus.
Zurück auf 2.11.x: mit der alten Gerätedatei flashen (nicht erprobt); danach Stockwerk, Adresse und Einstellungen in
Home Assistant prüfen.

## Bundle (`.esphomebundle.tar.gz`)

Ein Bundle enthält `lueftungsknoten.yaml`, `lueftung.yaml`, `common/`, die Komponente und
die `secrets.yaml`:

```bash
esphome bundle lueftungsknoten.yaml            # erzeugt lueftungsknoten.esphomebundle.tar.gz
esphome compile lueftungsknoten.esphomebundle.tar.gz
```

**Ein Bundle mit echten Secrets enthält den Thread-Netzwerkschlüssel und den API-Schlüssel – nicht weitergeben,
nicht einchecken.** Zum Weitergeben `secrets.yaml` vorher durch Platzhalter ersetzen (das Bundle kompiliert dann,
findet aber kein Netz).
