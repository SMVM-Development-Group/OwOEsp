# MEGA PROMPT -- Build "CS2 Live Radar" From Scratch

> **How to use this document:** You are a coding agent. Your repository is **completely empty**.
> The text below is your full task: build the entire project from scratch, then run the
> acceptance tests in section 12 and report the results. Everything you need is specified here --
> architecture, file layout, data formats, exact math, UI behavior, a simulator for testing
> without the game, and the Game State Integration (GSI) config. Do not ask questions; make
> reasonable decisions where this document is silent, but treat every number and formula in
> sections 5-9 as normative.

---

## 0. Definition of done

The project is done when, on a clean machine with only Node.js >= 18 and Python (or any static
file server) installed:

1. `node relay/relay.js --demo` starts and serves a simulated live CS2 match on de_dust2.
2. Opening the static site with `?relay=http://localhost:8765&name=Tester` shows a live radar:
   10 animated player dots (5 T orange, 5 CT blue) with facing cones and names, a white ring on
   "Carry99", an orange "C4" chip next to the bomb carrier, and -- 20 seconds into each 70-second
   cycle -- a pulsing red "C4" marker with a running countdown that turns into "C4 EXPLODED"
   and then repeats.
3. All features work with **zero** npm packages, **zero** build steps, and **zero** external
   runtime dependencies (no CDNs, no frameworks).
4. All acceptance tests in section 12 pass.

---

## 1. Mission

Build a **live tactical radar web app for Counter-Strike 2**, made of two parts:

### Part A: Static website (hostable on Vercel or any static host)

A single-page radar viewer:

- Renders a chosen map's official radar image (2048x2048 PNG) with pan and zoom.
- Lets the user type a player name (stored locally, shown as a chip in the top bar).
- Lets the user click the map to drop numbered markers; each marker stores world coordinates
  that are shown in a side panel.
- Has a **LIVE layer**: connects to a small local relay and draws, in real time: every player of
  both teams as a colored dot with a facing cone and name, a bulletproof indicator for the bomb
  carrier (C4 chip), and the planted bomb as a pulsing marker with countdown.
- Automatically switches to the map of the live match when that map is known.

### Part B: Local relay (Node.js)

A tiny HTTP server with **no dependencies** that receives live match data and re-serves it to
the website (the website polls it every 300 ms):

- `POST /gsi` -- raw CS2 **Game State Integration** payloads. While spectating (GOTV, watching a
  friend's match, demo playback) CS2 includes **all players of both teams** plus bomb state, so
  enemies and the bomb carrier appear automatically.
- `POST /state` -- a normalized snapshot pushed by any custom client (e.g., a tool that reads the
  local game). This is the path for showing enemies during one's *own* live match.
- `GET /state` -- the latest normalized snapshot, which the website draws.
- `--demo` mode -- simulates a plausible live match on de_dust2 so the entire system can be
  developed and tested without ever launching CS2.

### Part C: Game State Integration config

A ready-to-copy `gamestate_integration_*.cfg` file plus short instructions (section 10).

---

## 2. Hard constraints

1. **Website:** exactly one `index.html` (CSS in `<style>`, JS in `<script>`) plus assets.
   Vanilla HTML/CSS/JS only. No frameworks, no libraries, no bundlers, no CDN links, no build
   step, no service worker.
2. **Relay:** one `relay.js`. Node.js >= 18. Only `require("http")` from Node (other built-ins
   allowed only if genuinely needed). No `npm install` anywhere in the project.
3. All text/source files must be **ASCII-safe** and work on Windows.
4. The static site must remain fully usable when the relay is offline (maps, markers, zoom).
5. The website must work when served from `http://localhost:PORT` **and** when hosted on a
   static HTTPS host while the relay runs on the gamer's PC. Send permissive CORS headers from
   the relay (`Access-Control-Allow-Origin: *`). Chromium treats `http://localhost` as a
   trustworthy origin even from HTTPS pages, so no HTTPS is required for the relay itself.
6. Render on demand (poll ticks and user interactions). Do not run a continuous heavy loop.
7. Never touch the game process. The relay is a passive HTTP endpoint; CS2 pushes to it.

---

## 3. Repository layout

```
/
  index.html                        # the entire website (single file)
  maps.json                         # map calibration + labels + image paths
  vercel.json                       # static hosting config (cleanUrls, cache headers)
  radars/                           # 2048x2048 radar PNGs, one per map
    de_dust2.png
    de_mirage.png
    de_inferno.png
    de_nuke.png
    de_ancient.png
    de_anubis.png
    de_cache.png
    de_overpass.png
    de_train.png
    de_vertigo.png
  relay/
    relay.js                        # the relay (zero dependencies)
    gamestate_integration_cs2radar.cfg
    README.md                       # German or English setup guide (see section 11)
```

The radar PNGs are external assets (official overview images, square, 2048x2048). They may be
missing while you develop: the site must render a neutral placeholder (dark panel with the map
label and a subtle grid) so everything else stays testable. Once the PNGs are dropped into
`radars/`, everything must just work -- the calibration values in section 6 are final and must
not be changed.

---

## 4. Architecture and data flow

```
CS2 (spectating: GOTV / watch / demo)  --POST /gsi---->  relay.js  --GET /state-->  website
custom client (reads own game)         --POST /state-->  (on the PC with CS2)
relay.js --demo (built-in simulator)   ----------------->  "                  "
```

- The website polls `GET /state` every 300 ms with a 1.5 s abort timeout (recursive
  `setTimeout`, never overlapping requests).
- The relay keeps only the latest snapshot and a timestamp. A snapshot older than 7 seconds is
  reported as stale (`ready: false`), because GSI is event-driven and a quiet game (freeze time)
  may legitimately pause updates; GSI `heartbeat` (10 s) guarantees at least periodic traffic.
- Everything is stateless: each POST is a full snapshot (CS2 GSI sends complete snapshots, not
  diffs; `POST /state` sends full normalized snapshots too).

---

## 5. Coordinates, calibration, orientation (CRITICAL -- exact math)

### 5.1 Calibration model

Each map has three calibration values, taken from the community-standard boltobserv/simple-radar
calibration set (`res`, `offx`, `offy`), renamed here to `scale`, `offsetX`, `offsetY`:

- `scale` -- world units per pixel in a **1024x1024 reference space** ("1024-space").
- `offsetX` -- distance from the world origin to the **left** edge of the image, in world units.
- `offsetY` -- distance from the world origin to the **bottom** edge of the image, in world units.

World -> 1024-space (x to the right, y up):

```
x1024 = (worldX + offsetX) / scale
y1024 = 1024 - (worldY + offsetY) / scale        // y is flipped: north is up
```

The PNGs are 2048x2048, i.e. exactly 2x the 1024-space. Final image pixels:

```
px = x1024 * 2
py = y1024 * 2
```

Inverse (image pixel on the 2048 PNG -> world):

```
worldX = (px / 2) * scale - offsetX
worldY = (1024 - py / 2) * scale - offsetY
```

World `+X` points east (right on the image), world `+Y` points north (up on the image).

### 5.2 Worked example and validation anchors (de_dust2)

`scale = 4.40, offsetX = 2470, offsetY = 1255`:

- World (0, 1000) ("mid"):
  x1024 = 2470/4.4 = 561.4; y1024 = 1024 - 2255/4.4 = 511.5 -> px = 1122.7, py = 1023.0.
  This is the exact center of the 2048 image. MUST land in the middle of the map (crosshair
  area). This is the primary calibration test.
- World (-822, -795) (T spawn) -> px = 749.1, py = 1838.9. Bottom-left quadrant; MUST be inside
  the T spawn area.
- World (382, 2102) (CT spawn) -> top middle-left; MUST be inside CT spawn.
- World (1116, 2459) (A site) -> px ~= 1631, py ~= 297 -> upper-right; MUST be on A site.

If these anchors do not match the map, the transform is wrong -- do not "tweak" individual
values, fix the math.

### 5.3 Yaw / facing direction

GSI provides a unit `forward` vector `"fx, fy, fz"` in Source coordinates. Source yaw (degrees):

```
yawDeg = atan2(fy, fx) * 180 / PI        // 0 = +X (east), counter-clockwise seen from above
```

The radar draws with canvas conventions (0 = up, angles clockwise). Convert:

```
screenAngleRad = (90 - yawDeg) * PI / 180
```

Sanity check: yaw 90 (north) -> congruence with "up" (screenAngle 0); yaw 0 (east) -> right;
yaw 180 (west) -> left. A facing cone is drawn from the dot center within +/- 0.42 rad around
`screenAngleRad`, radius 22 px (screen-space), i.e. using
`ctx.arc(x, y, 22, -PI/2 + screenAngleRad - 0.42, -PI/2 + screenAngleRad + 0.42)`.

---

## 6. maps.json (exact content)

```json
{
  "default": "de_dust2",
  "maps": {
    "de_dust2":   { "label": "Dust II",  "image": "radars/de_dust2.png",   "scale": 4.40, "offsetX": 2470, "offsetY": 1255 },
    "de_mirage":  { "label": "Mirage",   "image": "radars/de_mirage.png",  "scale": 5.02, "offsetX": 3240, "offsetY": 3410 },
    "de_inferno": { "label": "Inferno",  "image": "radars/de_inferno.png", "scale": 4.91, "offsetX": 2090, "offsetY": 1150 },
    "de_nuke":    { "label": "Nuke",     "image": "radars/de_nuke.png",    "scale": 6.98, "offsetX": 3290, "offsetY": 5990 },
    "de_ancient": { "label": "Ancient",  "image": "radars/de_ancient.png", "scale": 4.26, "offsetX": 2590, "offsetY": 2520 },
    "de_anubis":  { "label": "Anubis",   "image": "radars/de_anubis.png",  "scale": 5.25, "offsetX": 2830, "offsetY": 2030 },
    "de_cache":   { "label": "Cache",    "image": "radars/de_cache.png",   "scale": 5.54, "offsetX": 2020, "offsetY": 2390 },
    "de_overpass":{ "label": "Overpass", "image": "radars/de_overpass.png","scale": 5.18, "offsetX": 4830, "offsetY": 3540 },
    "de_train":   { "label": "Train",    "image": "radars/de_train.png",   "scale": 4.74, "offsetX": 2730, "offsetY": 2360 },
    "de_vertigo": { "label": "Vertigo",  "image": "radars/de_vertigo.png", "scale": 4.96, "offsetX": 3890, "offsetY": 3800 }
  }
}
```

The dropdown order is the JSON order; keys 1..0 map to the 10 maps in that order.

---

## 7. Normalized live snapshot schema (relay <-> website contract)

The relay ALWAYS serves this shape from `GET /state` (when fresh). The website must treat a
snapshot as "live" only if `Array.isArray(snapshot.players)`.

```json
{
  "ready": true,
  "t": 1712345678.9,          // unix seconds, when the snapshot was stored
  "age": 0.12,                // seconds since the last update (added by GET /state)
  "source": "gsi",            // "gsi" | "push" | "demo"
  "map": "de_dust2",          // map name as in maps.json (strip any "workshop/" prefix)
  "you": "76561198000000000", // optional: steamid of the local player, if known
  "players": [
    {
      "id": "76561198000000000",
      "name": "player",
      "team": "T",            // "T" | "CT" (may be "" if unknown)
      "x": 100.5,             // WORLD coordinates (website applies calibration)
      "y": -200.0,
      "yaw": 90.0,            // Source degrees, 0 = east, CCW seen from above
      "hp": 87,
      "alive": true,
      "hasBomb": false        // true for the C4 carrier
    }
  ],
  "bomb": {                   // null or omitted when nothing is known
    "state": "planted",       // carried | dropped | planted | defusing | defused | exploded
    "x": -1400.0,             // only when the bomb is on the ground (planted/dropped)
    "y": 2300.0,
    "timer": 34.5,            // seconds, when known
    "carrier": "76561198000000000"  // id of the carrier, when known
  },
  "round": { "phase": "live", "bomb": "planted" }   // optional pass-through
}
```

Stale response (what the site shows as "waiting for data"):

```json
{ "ready": false, "age": 12.4, "source": "gsi" }
```

Notes:
- `bomb.x`/`bomb.y` are absent for `carried` (the carrier's dot carries the C4 badge instead).
- Dead players are still included (`alive: false`).
- Players whose position cannot be parsed are skipped by the relay.

---

## 8. Website specification (index.html)

### 8.1 Layout

- **Top bar:** title "CS2 RADAR"; a map `<select>` (the 10 maps); a spacer; a **LIVE pill
  button**; a **player chip** showing the entered name plus a small edit (pencil) button that
  reopens the start dialog.
- **Stage (flex-1):** a full-area `<canvas>` showing the radar. Overlaid bottom bar with:
  current cursor world coordinates ("x 123, y -456 (u)"), a hint line
  ("Drag = pan - Wheel = zoom - Click = marker - Right-click = remove marker"), and zoom
  controls: "-", a percentage label, "+", "Fit".
- **Marker panel (right side, toggleable):** header "MARKERS n" plus a "clear" button; when
  empty show "Click on the map to drop a marker."; when not empty, a list of rows: number badge,
  world coordinates "x 123, y 456 (u)", and an "x" remove button. Hovering a row highlights the
  marker on the canvas. Toggled with the H key or a button.
- **Start overlay:** dark full-screen card on first load with: heading, short text
  ("Enter your name and open a map."), a name input, a map `<select>`, an optional
  "LIVE RELAY (OPTIONAL)" input with placeholder `http://localhost:8765`, and a primary
  "Open radar" button. Opening validates the name (non-empty; otherwise red outline) and stores
  the values.

### 8.2 Static behavior

- **Pan/zoom:** drag pans; the wheel zooms around the cursor position; zoom clamp is
  `[fit * 0.25, fit * 12]` where `fit` is the zoom at which the whole map fills the view with
  ~26 px padding. The zoom label shows `round(z / fit * 100) + "%"` -- i.e. 100% == fit. The
  "Fit" button (and the F key) resets to fit.
- **Markers:** a left click on the map adds a marker at that world position (index = next free
  number for this map, 1-based). Number label drawn on the canvas. Right click within 16 screen
  px of a marker removes it (otherwise right click does nothing). The panel "x" also removes.
  Markers persist per map.
- **Map switching:** dropdown and keys 1..0 for the 10 maps; switching refits the view. H toggles
  the marker panel. F fits. Keyboard shortcuts must not fire while typing in an input.
- **Placeholder rendering:** if the radar image fails to load, draw a dark placeholder panel with
  the map label and a subtle grid; all features (markers, zoom, live layer) keep working.

### 8.3 URL parameters and persistence

- `?relay=<url>` -- sets the relay URL (persisted, normalized: trim, strip trailing slashes) and
  connects live immediately.
- `?name=<name>` -- prefills the name and auto-opens the radar (skips the overlay).
- `?auto=1` -- opens the radar without prefilling a name.
- localStorage keys: `cs2radar.player`, `cs2radar.relay`, `cs2radar.map` (last viewed),
  `cs2radar.markers` (JSON `{ "<map>": [{x, y}, ...] }`).

### 8.4 LIVE layer (polling and status)

- The LIVE pill button toggles the connection. Pill states via CSS classes:
  `off` (grey dot #5a6472), `wait` (yellow #e8c14d), `on` (green #35d07f + soft glow),
  `err` (red #ff5c5c). Its tooltip carries details, e.g.
  `"Live: 10 players on de_dust2 (source demo, age 0.1s)"`.
- Polling loop: one `fetch(url + "/state", {cache: "no-store"})` with `AbortController`
  timeout 1500 ms; schedule the next poll 300 ms after completion via `setTimeout`
  (recursive, never overlapping). Reset failure counter on success.
- Failure handling: increment a consecutive-failure counter; after 3 consecutive failures show
  `err`; on recovery back to `on`. A fresh-but-empty response (`ready: false`) shows `wait`
  ("Relay online, waiting for match data").
- On success: store the snapshot; **auto map switch** if `snapshot.map` exists in maps.json and
  differs from the current map (then load it). Keep the current map (and hide the live layer)
  if the snapshot map is unknown/workshop.
- The live layer is drawn ONLY when `snapshot.map === currently displayed map` (positions would
  be wrong otherwise).
- Keep also a manual single-dot hook (legacy, independent of the relay):
  `window.setPlayerDot(worldX, worldY, yawDeg)` and `window.clearPlayerDot()`.

### 8.5 Live rendering spec (canvas, screen space)

Draw order: radar image -> markers -> live players -> live bomb -> manual dot.

Per player (skip if > 40 px outside the viewport):

- Team colors: `T = #ffb84d`, `CT = #4da3ff`, unknown `#c8d1dc`.
- Alive: facing cone from the dot center within +/- 0.42 rad around the heading, radius 22,
  fill = team color at ~22% alpha (e.g. append `"38"` to the 6-digit hex). Then the dot:
  filled circle r = 6 in the team color, dark outline `#101317`, lineWidth 2.
- Dead: a grey X (two crossing lines, +/- 4 px), stroke `rgba(200,209,220,.5)`, lineWidth 2 --
  no dot, no cone.
- "You" highlight (player id === `snapshot.you`, OR case-insensitive name match with the entered
  player name -- only when a name was entered): extra white ring r = 10,
  `rgba(255,255,255,.85)`, lineWidth 2.
- Bomb carrier chip: only when `p.hasBomb && p.alive`: filled rect 21x13 at `(x+9, y-6.5)` in
  `#ff9f43`, then "C4" text 9px weight 800 in `#141414` centered at `(x+19.5, y-0.5)`.
  IMPORTANT: right of the dot, NOT above it -- above is the name label and would overlap.
- Name label for every player (alive and dead): 11px, weight 600, centered at `(x, y-15)`;
  draw a dark shadow first at `(x+1, y-14)` in `rgba(0,0,0,.6)`, then the text in
  `rgba(233,237,243,.92)` (white `#ffffff` for "you").

Bomb marker (only when `bomb.x` and `bomb.y` are numbers; states planted/dropped/defusing/
defused/exploded):

- Pulse value `p = 0.5 + 0.5 * sin(performance.now() / 220)`.
- Outer glow circle r = `8 + 4*p`: red `rgba(255,92,92, 0.15 + 0.25*p)`; for defused/exploded
  use green `rgba(53,208,127,.20)`.
- Core dot r = 6: `#ff5c5c` (planted/defusing/dropped), `#35d07f` (defused), `#8b95a5`
  (exploded); outline `#101317` lineWidth 2.
- Label above the dot at `(x, y-15)`, 12px weight 700, `#ffb1b1`:
  `"C4 " + timer.toFixed(1)` while planted/defusing and the timer is a number;
  `"C4 DEFUSED"` / `"C4 EXPLODED"` for the done states.

Re-render on every poll tick and on every user interaction. No continuous animation loop is
required (the bomb pulse then animates at poll cadence, which is fine).

### 8.6 Debug surface

Expose exactly:

```js
window.cs2radar = { state, live, loadMap, fitView, addMarker, worldToImg, imgToWorld };
```

- `state` -- internal UI state (including `maps`, `map`, `markers`, `player`, `relay`).
- `live` -- `{ on, fails, data }` (data = last snapshot).
- `worldToImg(wx, wy)` -- returns `{x, y}` in 2048-PNG pixel space; `imgToWorld` the inverse.

Acceptance tests rely on these names; do not rename.

---

## 9. Relay specification (relay/relay.js)

### 9.1 CLI

```
node relay.js                   # http://127.0.0.1:8765
node relay.js --port 9000       # custom port
node relay.js --host 0.0.0.0    # reachable from the LAN
node relay.js --demo            # simulated live match instead of real data
```

Print exactly one startup line:
`[relay] listening on http://<host>:<port>` plus `"  (demo data)"` when `--demo`.

### 9.2 HTTP endpoints

Common behavior for every response: JSON body, `Content-Type: application/json`,
`Cache-Control: no-store`, CORS headers
`Access-Control-Allow-Origin: *`,
`Access-Control-Allow-Methods: GET, POST, OPTIONS`,
`Access-Control-Allow-Headers: Content-Type`.
`OPTIONS` anything -> `204` with CORS headers and empty body.

- `POST /gsi` -- body limit 2 MB (destroy the request beyond that). Parse JSON; invalid ->
  `400 {"ok":false,"error":"invalid json"}`. Payload without `provider` ->
  `200 {"ok":true,"ignored":true}`. Otherwise normalize (9.3), store with source `"gsi"`,
  reply `200 {"ok":true,"players":<N>}`.
- `POST /state` -- normalized snapshot from any client. Valid iff the body is an object with
  `Array.isArray(body.players)`. Store with source `body.source || "push"` (set `t`, `ready`).
  Reply `200 {"ok":true,"players":N}`. Otherwise
  `400 {"ok":false,"error":"expected { players: [...] }"}`.
- `GET /state` -- if the last update is younger than 7 s: `200` with the stored snapshot plus
  `age` (seconds, float). Otherwise `200 {"ready":false,"age":<seconds|null>,"source":<...>}`.
- `GET /` -- `200 {"name":"cs2-radar relay","ok":true,"demo":<bool>,"source":<...>,
  "updatedAgo":<s|null>,"endpoints":["POST /gsi","POST /state","GET /state"]}`.
- Anything else -> `404 {"ok":false,"error":"not found"}`.

### 9.3 GSI normalization (field by field)

Typical CS2 GSI payload (while spectating):

```json
{
  "provider": { "steamid": "...", "name": "...", "version": 1 },
  "map":      { "name": "de_dust2", "phase": "live", "round": 5 },
  "player":   { "steamid": "...", "name": "...", "team": "CT",
                "state": { "health": 100 }, "position": "x, y, z", "forward": "x, y, z",
                "weapons": { "weapon_0": { "name": "weapon_c4" } } },
  "allplayers": {
    "76561198000000000": {
      "name": "player", "observer_slot": 0, "team": "T",
      "state": { "health": 100 },
      "weapons": { "weapon_0": { "name": "weapon_c4" } },
      "position": "x, y, z", "forward": "x, y, z"
    }
  },
  "bomb":  { "state": "planted", "position": "x, y, z", "countdown": "34.5" },
  "round": { "phase": "live", "bomb": "planted" }
}
```

Normalization rules:

1. Helper `parseTriplet(s)` -- parse `"a, b, c"` strings into `{x, y, z}` floats; `null` on
   failure (tolerate missing z).
2. `map` = `map.name`, strip a leading `"workshop/"`.
3. `you` = `String(player.steamid)` when present.
4. `bomb` (when `bomb.state` exists): `state`; `x`/`y` from `bomb.position` when parseable
   (otherwise leave `undefined`); `timer` = `parseFloat(bomb.countdown)` when present (else
   `null`); `carrier` = passthrough `String(bomb.carrier)` when non-empty, else `null`.
5. If `allplayers` exists (this is the spectator case): for every key, map the entry to
   `{ id: <steamid key>, name, team: p.team || p.state.team || "", x, y, yaw, hp, alive,
   hasBomb }` where:
   - `x`/`y` from `p.position` (skip the player when unparseable),
   - `yaw = atan2(fy, fx) * 180 / PI` from `p.forward`,
   - `hp = p.state.health` (default 100), `alive = !(p.state.health === 0)`,
   - `hasBomb` = any weapon whose `name` contains `"weapon_c4"`.
   If a player has the C4 and `bomb` is set: `bomb.carrier = <that id>`.
6. Else if `player.position` exists (you are playing yourself; Valve exposes only your own
   position): build ONE player from the `player` object with the same mapping,
   `id = you || "me"`; detect own `weapon_c4` the same way.
7. `round` = `{ phase: round.phase || "", bomb: round.bomb || "" }` when `round` exists.
8. Return `null` (-> ignored) when the payload yields neither players nor a map name.
9. Store: set `t = Date.now()/1000`, `ready = true`, `source`, and a module-level `updatedAt`.

Also export a small `hasC4(playerObject)` helper used by rules 5 and 6.

### 9.4 Freshness

`GET /state` compares `Date.now() - updatedAt` against 7 s. Rationale (document it in a
comment): CS2 GSI is event-driven; during quiet phases (freeze time) updates may pause, but the
`heartbeat` of 10 s bounds the gap. Freeze-time gaps under 7 s are fine.

### 9.5 Demo mode (exact simulation)

Enabled by `--demo`. Tick every 100 ms. Map `de_dust2`, `you = "demo-0"`, source `"demo"`.

Players (5 T, 5 CT; speed in world units/second; `pts` are looping waypoint polylines in world
coordinates). Movement: advance `speed * dt` along the polyline, wrap at the last point back to
the first; interpolate the position; `yaw = atan2(dy, dx) * 180/PI` of the current segment.
Initialize each player at `pts[0]`.

| # | Name     | Team | Speed | Alias | Waypoint loop |
|---|----------|------|-------|-------|---------------|
| 0 | Carry99  | T    | 220   | demo-0 (carrier, "you") | [-822,-795] -> [0,300] -> [-350,1150] -> [-1200,1950] -> [-1400,2300] |
| 1 | LongDude | T    | 240   | | [-822,-795] -> [250,-780] -> [1150,-350] -> [1160,900] -> [1116,2459] |
| 2 | CatWalk  | T    | 230   | | [-822,-795] -> [-100,600] -> [250,1500] -> [750,2200] -> [1116,2459] |
| 3 | AFK_Guy  | T    | 0     | dead: true -- never moves, `alive: false`, position [-700,-650] | [-700,-650] |
| 4 | MidRoam  | T    | 210   | | [-100,400] -> [0,1100] -> [-100,1700] -> [-50,900] |
| 5 | SiteA    | CT   | 200   | | [382,2102] -> [900,2400] -> [1116,2459] -> [1200,1900] -> [900,1700] |
| 6 | SiteB    | CT   | 190   | | [382,2102] -> [-100,1750] -> [-600,2100] -> [-1400,2300] -> [-1300,1950] |
| 7 | MidCT    | CT   | 230   | | [382,2102] -> [150,1500] -> [0,1000] -> [150,600] -> [0,1200] |
| 8 | Rotator  | CT   | 240   | | [382,2102] -> [700,1700] -> [500,900] -> [0,1500] |
| 9 | LongCT   | CT   | 235   | | [900,2200] -> [1300,300] -> [1200,-350] -> [700,-200] |

`hp` 100, `alive` true for everyone except AFK_Guy. `hasBomb` is true exactly for the carrier
(player 0) while the bomb state is `carried`:

Bomb cycle, 70 s period (capture the current wall-relative cycle time `cyc`):

- `0 <= cyc < 20` -- `{ state: "carried", carrier: "demo-0" }` (no x/y).
- `20 <= cyc < 60` -- `{ state: "planted", x, y, timer: 60 - cyc, carrier: "demo-0" }` where
  x/y is the position of player 0 captured once when the phase starts (the carrier "plants").
- `60 <= cyc < 62` -- `{ state: "exploded", x, y }` (same position).
- `62 <= cyc < 70` -- carried again; the next cycle plants at the new position.

Also include `round: null`. Reset `demoPlanted` at every cycle start.

### 9.6 Robustness and logging

- Never crash on malformed input: JSON parse errors -> 400; missing fields -> ignored.
- Handle aborted requests (`req.on("aborted")`) silently.
- One startup log line only (see 9.1); no per-request logging spam.

---

## 10. CS2 Game State Integration

Create `relay/gamestate_integration_cs2radar.cfg` with EXACTLY this content:

```
"CS2 Radar"
{
    "uri" "http://127.0.0.1:8765/gsi"
    "timeout" "5.0"
    "buffer"  "0.05"
    "throttle" "0.1"
    "heartbeat" "10.0"
    "data"
    {
        "provider"               "1"
        "map"                    "1"
        "round"                  "1"
        "bomb"                   "1"
        "phase_countdowns"       "1"
        "player_id"              "1"
        "player_state"           "1"
        "player_weapons"         "1"
        "player_position"        "1"
        "player_forward"         "1"
        "allplayers_id"          "1"
        "allplayers_state"       "1"
        "allplayers_weapons"     "1"
        "allplayers_position"    "1"
        "allplayers_forward"     "1"
    }
}
```

Install path (per Steam library):
`...\steamapps\common\Counter-Strike Global Offensive\game\csgo\cfg\gamestate_integration_cs2radar.cfg`
Restart CS2 afterwards.

Behavior to document in the README:

- While **spectating** (GOTV, "Watch" on a friend's live match, demo playback): CS2 sends
  `allplayers_*` with positions/teams/weapons for ALL players of both teams plus bomb state.
  Enemies and the bomb carrier appear automatically (carrier = the player whose weapons include
  `weapon_c4`).
- While **playing normally**: Valve intentionally sends only your own position/forward plus
  bomb state/countdown -- no other players. For a live radar during your own match, feed the
  relay via `POST /state` from a custom client (external tool), which is why that endpoint
  exists.

---

## 11. Deployment and docs

- **Website:** any static host. For Vercel: create the project with this folder as the root
  directory (Git import with "Root Directory" set, or `npx vercel --prod` from the folder).
  Recommended `vercel.json`:

  ```json
  {
    "cleanUrls": true,
    "headers": [
      { "source": "/radars/(.*)",
        "headers": [{ "key": "Cache-Control", "value": "public, max-age=31536000, immutable" }] }
    ]
  }
  ```

- **Relay:** runs as a process on the PC with CS2 (or a small VPS with Node). It must NOT be
  deployed to a static host. For remote viewers, tunnel it:
  `cloudflared tunnel --url http://localhost:8765`, then share the site link as
  `https://<site>/?relay=https://<tunnel>.trycloudflare.com&name=YourName`.
- **relay/README.md** must cover: quick demo start (`node relay.js --demo`), real match setup
  (copy the cfg, run the relay, spectate a match), the `POST /state` schema with a curl/
  PowerShell example, the spectator-vs-own-match limitation (section 10), the tunnel recipe,
  and the note that Chromium allows `http://localhost` fetches from HTTPS pages.

---

## 12. Acceptance tests (run all; report commands and observed results)

1. **Relay boots:** `node relay.js --demo` prints the startup line; `GET http://127.0.0.1:8765/`
   returns ok/demo. `GET /state` returns `ready:true`, `source:"demo"`, `map:"de_dust2"`,
   10 players, `bomb.state:"carried"`, exactly one player with `hasBomb` (Carry99).
2. **CORS:** response headers of `GET /state` include `Access-Control-Allow-Origin: *`.
3. **Live site:** serve the site statically (e.g. `python -m http.server 8791`) and open
   `http://localhost:8791/?relay=http://localhost:8765&name=Tester`: the overlay is skipped,
   the pill turns green within ~1 s, 10 dots render (5 orange, 5 blue) with cones, names,
   one grey X (AFK_Guy), a white ring on Carry99 and an orange "C4" chip directly right of its
   dot.
4. **Bomb cycle:** within ~20 s of the relay start a red pulsing marker labeled
   `C4 39.x` appears at Carry99's t=20 s position and counts down; it becomes `C4 EXPLODED`
   for ~2 s, then the carrier chip returns; the cycle repeats every 70 s.
5. **Calibration (dust2):** a marker dropped at world (0, 1000) renders at 2048-image pixel
   ~(1123, 1023) and sits mid; (-822,-795) bottom-left (T spawn); (1116, 2459) top-right
   (A site). Verify by comparing with the radar image.
6. **Static features offline:** with no relay, the whole site still works (name, map switch,
   pan/zoom, markers, panel).
7. **Zoom/pan:** wheel zoom is cursor-centered; the clamp holds; the label reads 100% at fit;
   "Fit"/F restores the view.
8. **Markers:** click adds a numbered marker with correct world coords in the panel; right
   click within 16 px removes it; panel "x" removes it; per-map persistence across reload;
   "clear" empties only the current map.
9. **Keys:** 1..0 switch maps; F fits; H toggles the panel; shortcuts are inert while typing in
   an input.
10. **Recovery:** kill the relay -> the pill goes yellow, then red after 3 failed polls; restart
    the relay -> green again automatically (no page reload).
11. **Push path:** `POST /state` with a handcrafted snapshot (one player + planted bomb) replaces
    the demo data (`source:"push"`) and the site draws it.
12. **Clean console:** during a 2-minute demo observation there are no JavaScript errors
    (transient network errors while restarting the relay are acceptable).
13. **Zero dependencies:** no `package.json`/`node_modules` is required for site or relay; no
    external network requests from the site other than the relay.

---

## 13. Non-goals (do not build)

- No accounts, no database, no persistence on any server; the relay is stateless.
- No WebSockets required (polling is the chosen transport).
- No mobile-specific layout (but keep it usable at small widths).
- No radar image generation; the PNGs are drop-in assets.
- No code that touches/injects into the game process, ever. GSI is a push mechanism; the custom
  sender path is plain HTTP from a separate process.

---

## 14. Code style

- Comment the non-obvious parts: the calibration transform, the yaw conversion, the GSI
  normalization branches, the demo cycle.
- Small helper functions; no dead code; no unused variables.
- Stable element ids used by the tests: `#liveBtn`, `#nameIn`, `#nameChip`, `#mapIn`, `#mapSel`,
  `#relayIn`, `#openBtn`, `#coordOut`, `#markersList`, `#clearBtn`.
- Keep everything ASCII (use "->", "--", plain quotes) so files are Windows/MSVC-safe.
- Prefer clarity over cleverness; a reader should be able to follow the radar math from the
  comments alone.

---

## 15. Suggested build order

1. `maps.json` + a minimal `index.html` that renders one map with pan/zoom + markers.
2. `relay/relay.js` skeleton: `GET /` + `GET /state` + demo simulator (section 9.5).
3. Website LIVE layer: pill, polling, players, bomb, badge (sections 8.4-8.5).
4. GSI path: `POST /gsi`, normalization (9.3), the cfg file (section 10).
5. `POST /state` push path + docs.
6. `vercel.json`, `relay/README.md`, then run ALL acceptance tests from section 12 and report.
```
