# CS2 Radar Relay

Kleiner lokaler Server (Node, **keine Dependencies**), der Live-Match-Daten
annimmt und an die Website weiterreicht. Die Website (Vercel oder lokal) pollt
`GET /state` und zeichnet Gegner, Teamkollegen und die Bombe aufs Radar.

```
CS2 (GSI, Spectator) ──POST /gsi──▶ relay.js ──GET /state──▶ Website
Client/Cheat         ──POST /state─▶
```

## Schnelltest (Demo-Daten, ohne CS2)

```bash
node relay.js --demo
```

Dann die Website öffnen mit `?relay=http://localhost:8765&name=DeinName`
oder den LIVE-Knopf benutzen. `Carry99` trägt die Bombe (C4-Badge), nach 20 s
wird sie gelegt, 40 s später explodiert sie — der Zyklus wiederholt sich.

## Echtes Match (Spectator über GSI)

1. `gamestate_integration_cs2radar.cfg` aus diesem Ordner nach
   `...\steamapps\common\Counter-Strike Global Offensive\game\csgo\cfg\`
   kopieren.
2. `node relay.js` starten (ohne `--demo`).
3. CS2 starten und ein Match **zuschauen** (Freunde über „Watch", GOTV, eigenes
   Match als Specator oder Demo). Solange du zuschaust, schickt das Spiel alle
   Spieler beider Teams + Bombenstatus.

> **Wichtig:** Beim SELBSTSPIELEN gibt Valve per GSI nur deine eigene Position
> und den Bombenstatus heraus — keine Gegnerdaten (das ist Valves Regel, keine
> Einschränkung des Relays). Gegner live im eigenen Match gehen nur über einen
> eigenen Sender (siehe unten), z. B. den OwOEsp-Client.

## Eigener Sender (z. B. Client/Cheat)

Der Relay nimmt jederzeit normalisierte Snapshots entgegen:

```http
POST http://127.0.0.1:8765/state
{
  "map": "de_dust2",
  "you": "1",
  "players": [
    { "id": "1", "name": "enemy1", "team": "T", "x": 100.5, "y": -200.0,
      "yaw": 90, "hp": 87, "alive": true, "hasBomb": true }
  ],
  "bomb": { "state": "planted", "x": -1400, "y": 2300, "timer": 34.5, "carrier": "1" }
}
```

- `team`: `"T"` (gold) oder `"CT"` (blau)
- `yaw`: Source-Winkel in Grad (0 = Ost, gegen den Uhrzeigersinn von oben)
- `bomb.state`: `carried` (nur `carrier` nötig) / `planted` / `defusing` /
  `defused` / `exploded` / `dropped` (mit `x`,`y`)
- `you`: id des eigenen Spielers (wird weiß umringt)

## Website verbinden

- Auf demselben PC: `?relay=http://localhost:8765` oder im Start-Dialog das
  Relay-Feld ausfüllen + LIVE-Knopf. (Chrome/Edge erlauben `http://localhost`
  auch von einer HTTPS-Seite aus.)
- Freunde (remote): Tunnel starten, z. B.
  `cloudflared tunnel --url http://localhost:8765` → die angezeigte
  `https://…trycloudflare.com`-URL als `?relay=` verwenden.

Der Relay selbst gehört **nicht** auf Vercel (Vercel ist statisch/serverless) —
er läuft auf dem PC mit CS2 (oder auf einem kleinen VPS/Render-Service).
