# Inbetriebnahme, Updates, Bundles

Vorher: Platinen-Nacharbeiten erledigen ([../platine/README.md](../platine/README.md#nacharbeiten-vor-dem-ersten-einschalten)).

## Vorbereitung

1. ESPHome installieren (geprüft mit 2026.11.2), Projekt `firmware/` öffnen.
2. `secrets.yaml` aus `secrets.example.yaml` anlegen:
   - `thread_tlv`: Home Assistant → Einstellungen → Thread → Netzwerk → „Aktiver Datensatz (TLV)“
   - `api_key`: 32 Byte Base64 (z. B. `openssl rand -base64 32`). Nie den Platzhalter aus dem Repository behalten: Er ist
     öffentlich, und wer im Netz ist, könnte damit Knoten steuern und Firmware aufspielen.
     [Später wechseln](#api-schlüssel-wechseln)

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
3. Den Knoten **einmal mit seiner bisherigen Gerätedatei** auf 2.12.0 bringen. Er übernimmt dabei Gerätetyp, Zone
   und alle gespeicherten Einstellungen; vorhandene Sensoren findet er selbst.
4. Danach auf `lueftungsknoten.yaml` wechseln, dabei als Ziel den **alten** Hostnamen angeben:
   `esphome upload lueftungsknoten.yaml --device d-4-lueftung-bb3884.local`. Der Knoten heißt im Netz danach
   `lueftung-bb3884`.

Wer Schritt 3 auslässt, muss den Gerätetyp in der Integration bestätigen; bis dahin bleiben die Lüfter aus.
Zurück auf 2.11.x: mit der alten Gerätedatei flashen (nicht erprobt); danach Stockwerk, Adresse und Einstellungen in
Home Assistant prüfen.

## API-Schlüssel wechseln

Derselbe Schlüssel sichert die Verbindung zu Home Assistant und das Aufspielen über das Netz. Beim Wechsel erwartet der
Knoten deshalb noch den alten Schlüssel, während die neue Firmware schon den neuen enthält. Dafür gibt es in ESPHome
`old_key` (Konfiguration geprüft mit 2026.12.2, am Gerät noch nicht erprobt): Lehnt der Knoten den neuen Schlüssel ab,
versucht ESPHome es mit dem alten.

1. Neuen Schlüssel erzeugen und im Passwortspeicher ablegen: `openssl rand -base64 32`, unter Windows in der PowerShell:

   ```powershell
   $b = New-Object byte[] 32; [Security.Cryptography.RandomNumberGenerator]::Create().GetBytes($b); [Convert]::ToBase64String($b)
   ```

2. In `secrets.yaml` den bisherigen Wert von `api_key` als `api_key_alt` eintragen, dann bei `api_key` den neuen.
   `thread_tlv` bleibt unverändert.
3. Am Ende von `lueftungsknoten.yaml` ergänzen (die Warnung „Found and merged multiple configurations for ota“ ist
   dabei normal):

   ```yaml
   ota:
     - platform: esphome
       encryption:
         old_key: !secret api_key_alt
   ```

4. Jeden Knoten **einzeln mit Zielangabe** aufspielen: im Device Builder „Installieren“ → „Erweiterte Optionen“ →
   „Geräte-IP oder Hostname“, z. B. `lueftung-bb3884.local`, oder mit `esphome run lueftungsknoten.yaml --device …`.
   Nicht über „Installieren“ der Integration: Sie bricht ab, solange Home Assistant noch den alten Schlüssel benutzt,
   und bietet ohne neue Versionsnummer ohnehin nichts an.
5. Home Assistant meldet danach beim ESPHome-Eintrag des Knotens, dass eine neue Anmeldung nötig ist. Dort den neuen
   Schlüssel eintragen. Entitäten und Einstellungen bleiben erhalten. Bis dahin lüftet der Knoten selbstständig weiter;
   ohne Verbindung startet er nach 30 min neu.
6. Erst wenn **alle** Knoten den neuen Schlüssel haben: den Block aus Schritt 3 und `api_key_alt` wieder entfernen.

Ein Knoten, der beim Wechsel fehlt, behält den alten Schlüssel. Er braucht dann `old_key` noch einmal oder wird per USB
geflasht; dort spielt der Schlüssel keine Rolle. Wer eigene Gerätedateien nutzt (Umstieg von 2.11.x), ergänzt den Block
aus Schritt 3 auch dort.

Schlägt das Aufspielen fehl, läuft der Knoten mit alter Firmware und altem Schlüssel weiter.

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
