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
3. Allgemeine Gerätedatei flashen: `esphome run lueftung-single.yaml` (bzw. `lueftung-twin.yaml`). Der Knoten
   meldet sich als „Lüftung xxxxxx“ (letzte 6 Stellen der MAC).
4. Im USB-Log steht jede Minute `[thread] Rolle: …`: `detached` = sucht das Netz (meist falscher Thread-Datensatz
   oder Router außer Reichweite), `child`/`router`/`leader` = verbunden.

## Einrichten in Home Assistant

1. Gerät hinzufügen (ESPHome-Integration, API-Schlüssel). Ohne Adresse bleibt der Knoten am Bus still, die Lüfter
   bleiben aus.
2. **„Erkennen“** drücken: Die Lüfter dieses Knotens laufen 15 s mit 80 % Zuluft. So findet man den Einbauort.
   Gerät umbenennen und dem Raum zuordnen.
3. Unter **Konfiguration**: Stockwerk, ggf. Richtungstausch – **Adresse zuletzt** (im ganzen Haus eindeutig). Ab der
   Adresse nimmt der Knoten am Bus teil.
4. Richtung prüfen: „Erkennen“ bläst immer Zuluft. Kommt die Luft heraus, „Lüfter x Richtung tauschen“ einschalten.
5. Optional NTC-Abgleich: beide Fühler eines Lüfters in gleicher Luft messen, Unterschied unter „NTC x Abgleich“
   eintragen. Für die Steuerung nicht nötig (sie wertet Änderungen und Unterschiede ≥ 3 K aus).
6. Lüfterspannung prüfen: „Lüfterspannung“ (Diagnose) mit dem Messgerät an C6/C7 vergleichen. Kleinste Spannung so
   wählen, dass der Lüfter sicher anläuft.
7. Eigene **Gerätedatei** anlegen (Name ohne MAC-Anhang, `geraetetyp`, Sensorpakete, siehe
   [../firmware/README.md](../firmware/README.md#gerätedatei)) und einmal darüber flashen, damit OTA und
   „Update all“ den Knoten unter seinem Namen finden. Die Einstellungen aus Home Assistant bleiben im Knoten.
8. Raumlogik nach Bedarf: „Feuchte-Boost“/„Beschlagschutz“ auf „Nur Automatik“, Werte aus HA senden
   ([home-assistant.md](home-assistant.md#api-aktionen)).

**Doppelte Adresse:** „Adresskonflikt“ meldet ein Knoten, wenn er Rahmen mit seiner eigenen Adresse hört oder ihn
der Koordinator 10 SYNC lang nicht führt – meist senden zwei Knoten im selben Zeitschlitz.

## Updates (OTA über Thread)

Jeder Knoten hat seine Gerätedatei und damit seinen eigenen Build. Über Thread dauert ein Update mehrere Minuten,
deshalb nacheinander:

```bash
for k in d-4-lueftung-bb3884 o-1-lueftung-bb4e28; do
  esphome run $k.yaml --device $k.local --no-logs
done
```

Den Namen zeigt die Diagnose „Hostname“. Im ESPHome Device Builder ist jede Gerätedatei eine Kachel, „Update all“
bespielt alle nacheinander. Knoten mit verschiedenen Firmwareständen vertragen sich am Bus während des Durchlaufs.

Einstellungen aus Home Assistant liegen im Flash der Platine. Nach einem **Platinentausch** neu einstellen – außer
sie stehen als Startwert in der Gerätedatei (`ntc1_abgleich`, `wechselschwelle` …).

## Bundle (`.esphomebundle.tar.gz`)

Ein Bundle wird aus einer Gerätedatei gebaut und enthält Gerätedatei, `lueftung.yaml`, `common/`, die Komponente und
die `secrets.yaml`:

```bash
esphome bundle d-4-lueftung-bb3884.yaml        # erzeugt d-4-lueftung-bb3884.esphomebundle.tar.gz
esphome compile d-4-lueftung-bb3884.esphomebundle.tar.gz
```

**Ein Bundle mit echten Secrets enthält den Thread-Netzwerkschlüssel und den API-Schlüssel – nicht weitergeben,
nicht einchecken.** Zum Weitergeben `secrets.yaml` vorher durch Platzhalter ersetzen (das Bundle kompiliert dann,
findet aber kein Netz).
