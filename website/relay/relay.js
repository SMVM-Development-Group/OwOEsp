#!/usr/bin/env node
/* ============================================================================
   CS2 Radar relay - receives live match data and re-serves it to the website.
   No dependencies, Node 18+.

   Usage:
     node relay.js                 listen on http://127.0.0.1:8765
     node relay.js --port 9000     custom port
     node relay.js --host 0.0.0.0  reachable from your LAN
     node relay.js --demo          simulated live match (for testing)

   Endpoints (all CORS-enabled, the website polls GET /state):
     POST /gsi     CS2 Game State Integration. While spectating a match the
                   game sends allplayers + bomb data here (see the .cfg in
                   this folder).
     POST /state   normalized snapshot pushed by any custom sender
                   (e.g. a client/cheat): { map, you?, players[], bomb? }
     GET  /state   latest normalized snapshot (what the website draws)
   ========================================================================== */
"use strict";
const http = require("http");

// ------------------------------------------------------------------ args --
const args = process.argv.slice(2);
const argVal = (name, def) => {
  const i = args.indexOf(name);
  return i >= 0 && args[i + 1] ? args[i + 1] : def;
};
const PORT = parseInt(argVal("--port", "8765"), 10);
const HOST = argVal("--host", "127.0.0.1");
const DEMO = args.includes("--demo");

let state = { ready: false };   // latest normalized snapshot
let updatedAt = 0;              // ms timestamp of the last update
let source = "";                // "gsi" | "push" | "demo"

function setState(s, src) {
  if (!s) return;
  s.t = Date.now() / 1000;
  s.source = src;
  s.ready = true;
  state = s;
  updatedAt = Date.now();
  source = src;
}

// ----------------------------------------------------------- GSI -> state --
function parseTriplet(s) {
  if (typeof s !== "string") return null;
  const p = s.split(",");
  if (p.length < 2) return null;
  const x = parseFloat(p[0]), y = parseFloat(p[1]), z = parseFloat(p[2] || "0");
  return (isFinite(x) && isFinite(y)) ? { x, y, z } : null;
}
// forward vector -> Source yaw (0 deg = +X/east, counter-clockwise from above)
function yawFromForward(f) {
  const v = parseTriplet(f);
  if (!v) return 0;
  return Math.atan2(v.y, v.x) * 180 / Math.PI;
}
function hasC4(p) {
  if (!p || !p.weapons) return false;
  for (const k of Object.keys(p.weapons)) {
    const w = p.weapons[k];
    if (w && typeof w.name === "string" && w.name.indexOf("weapon_c4") >= 0) return true;
  }
  return false;
}
function playerFromGsi(id, p) {
  const pos = parseTriplet(p.position);
  if (!pos) return null;
  return {
    id,
    name: p.name || "",
    team: p.team || (p.state && p.state.team) || "",
    x: pos.x, y: pos.y,
    yaw: yawFromForward(p.forward),
    hp: (p.state && p.state.health != null) ? p.state.health : 100,
    alive: !(p.state && p.state.health === 0),
    hasBomb: hasC4(p),
  };
}
function normalizeGsi(g) {
  if (!g || !g.provider) return null;
  const mapName = (g.map && g.map.name) ? String(g.map.name).replace(/^workshop\//, "") : "";
  const out = { map: mapName, players: [], bomb: null, round: null, you: null };
  if (g.round) out.round = { phase: g.round.phase || "", bomb: g.round.bomb || "" };
  if (g.player && g.player.steamid) out.you = String(g.player.steamid);

  const b = g.bomb || {};
  if (b.state) {
    const bp = parseTriplet(b.position);
    out.bomb = {
      state: b.state,
      x: bp ? bp.x : undefined,
      y: bp ? bp.y : undefined,
      timer: b.countdown != null ? parseFloat(b.countdown) : null,
      carrier: (b.carrier != null && b.carrier !== "") ? String(b.carrier) : null,
    };
  }

  if (g.allplayers) {
    // Spectating: every player of both teams + weapons (bomb carrier).
    for (const id of Object.keys(g.allplayers)) {
      const p = playerFromGsi(id, g.allplayers[id] || {});
      if (!p) continue;
      if (p.hasBomb && out.bomb) out.bomb.carrier = id;
      out.players.push(p);
    }
  } else if (g.player && g.player.position) {
    // Playing yourself: Valve only exposes your own position + bomb state.
    const p = playerFromGsi(out.you || "me", g.player);
    if (p) {
      if (p.hasBomb && out.bomb) out.bomb.carrier = p.id;
      out.players.push(p);
    }
  }
  if (!out.players.length && !out.map) return null;
  return out;
}

// ------------------------------------------------------------------ http --
const CORS = {
  "Access-Control-Allow-Origin": "*",
  "Access-Control-Allow-Methods": "GET, POST, OPTIONS",
  "Access-Control-Allow-Headers": "Content-Type",
};
function send(res, code, obj) {
  res.writeHead(code, Object.assign({ "Content-Type": "application/json", "Cache-Control": "no-store" }, CORS));
  res.end(JSON.stringify(obj));
}
const server = http.createServer((req, res) => {
  if (req.method === "OPTIONS") { res.writeHead(204, CORS); return res.end(); }
  const url = (req.url || "/").split("?")[0];

  if (req.method === "POST" && (url === "/gsi" || url === "/state")) {
    let body = "", over = false;
    req.on("data", (c) => { body += c; if (body.length > 2e6) { over = true; req.destroy(); } });
    req.on("end", () => {
      if (over) return;
      let j = null;
      try { j = JSON.parse(body); } catch (_) { /* invalid */ }
      if (!j) return send(res, 400, { ok: false, error: "invalid json" });
      if (url === "/gsi") {
        const s = normalizeGsi(j);
        if (s) { setState(s, "gsi"); send(res, 200, { ok: true, players: s.players.length }); }
        else send(res, 200, { ok: true, ignored: true });
      } else {
        if (Array.isArray(j.players)) { setState(j, j.source || "push"); send(res, 200, { ok: true, players: j.players.length }); }
        else send(res, 400, { ok: false, error: "expected { players: [...] }" });
      }
    });
    return;
  }

  if (req.method === "GET" && url === "/") {
    const age = updatedAt ? (Date.now() - updatedAt) / 1000 : null;
    return send(res, 200, {
      name: "cs2-radar relay", ok: true, demo: DEMO,
      source: source || null, updatedAgo: age,
      endpoints: ["POST /gsi", "POST /state", "GET /state"],
    });
  }
  if (req.method === "GET" && url === "/state") {
    const age = updatedAt ? (Date.now() - updatedAt) / 1000 : null;
    const fresh = state.ready && age != null && age < 7;
    return send(res, 200, fresh ? Object.assign({ age }, state)
                                : { ready: false, age, source: source || null });
  }
  send(res, 404, { ok: false, error: "not found" });
});
server.listen(PORT, HOST, () => {
  console.log(`[relay] listening on http://${HOST}:${PORT}${DEMO ? "  (demo data)" : ""}`);
  if (DEMO) startDemo();
});

// ------------------------------------------------------------------ demo --
// Simulated live match on de_dust2: two teams walking plausible routes,
// bomb carried -> planted -> exploded on a loop.
const DEMO_PLAYERS = [
  { name: "Carry99",  team: "T",  speed: 220, pts: [[-822, -795], [0, 300], [-350, 1150], [-1200, 1950], [-1400, 2300]] },
  { name: "LongDude", team: "T",  speed: 240, pts: [[-822, -795], [250, -780], [1150, -350], [1160, 900], [1116, 2459]] },
  { name: "CatWalk",  team: "T",  speed: 230, pts: [[-822, -795], [-100, 600], [250, 1500], [750, 2200], [1116, 2459]] },
  { name: "AFK_Guy",  team: "T",  speed: 0,   dead: true, pts: [[-700, -650]] },
  { name: "MidRoam",  team: "T",  speed: 210, pts: [[-100, 400], [0, 1100], [-100, 1700], [-50, 900]] },
  { name: "SiteA",    team: "CT", speed: 200, pts: [[382, 2102], [900, 2400], [1116, 2459], [1200, 1900], [900, 1700]] },
  { name: "SiteB",    team: "CT", speed: 190, pts: [[382, 2102], [-100, 1750], [-600, 2100], [-1400, 2300], [-1300, 1950]] },
  { name: "MidCT",    team: "CT", speed: 230, pts: [[382, 2102], [150, 1500], [0, 1000], [150, 600], [0, 1200]] },
  { name: "Rotator",  team: "CT", speed: 240, pts: [[382, 2102], [700, 1700], [500, 900], [0, 1500]] },
  { name: "LongCT",   team: "CT", speed: 235, pts: [[900, 2200], [1300, 300], [1200, -350], [700, -200]] },
];
const CARRIER = 0;              // demo player index that carries the bomb
const CYCLE_S = 70;             // carried 20s -> planted 40s -> brief explode -> new cycle

let demoLast = 0, demoPlanted = null, demoCycle = -1;
for (const d of DEMO_PLAYERS) { d.seg = 0; d.u = 0; d.x = d.pts[0][0]; d.y = d.pts[0][1]; d.yaw = 0; }

function demoMove(d, dt) {
  if (!d.speed || d.dead) return;
  let remain = d.speed * dt;
  while (remain > 0) {
    const a = d.pts[d.seg], b = d.pts[(d.seg + 1) % d.pts.length];
    const len = Math.hypot(b[0] - a[0], b[1] - a[1]) || 1;
    const left = len * (1 - d.u);
    if (remain < left) { d.u += remain / len; remain = 0; }
    else { remain -= left; d.seg = (d.seg + 1) % d.pts.length; d.u = 0; }
  }
  const a = d.pts[d.seg], b = d.pts[(d.seg + 1) % d.pts.length];
  d.x = a[0] + (b[0] - a[0]) * d.u;
  d.y = a[1] + (b[1] - a[1]) * d.u;
  d.yaw = Math.atan2(b[1] - a[1], b[0] - a[0]) * 180 / Math.PI;
}

function startDemo() {
  demoLast = Date.now();
  const t0 = Date.now();
  setInterval(() => {
    const now = Date.now(), dt = Math.min(0.5, (now - demoLast) / 1000);
    demoLast = now;
    for (const d of DEMO_PLAYERS) demoMove(d, dt);

    const total = (now - t0) / 1000;
    const cyc = total % CYCLE_S;
    const cycleIdx = Math.floor(total / CYCLE_S);
    if (cycleIdx !== demoCycle) { demoCycle = cycleIdx; demoPlanted = null; }

    const c = DEMO_PLAYERS[CARRIER];
    let bomb;
    if (cyc < 20) {
      bomb = { state: "carried", carrier: "demo-" + CARRIER };
    } else if (cyc < 60) {
      if (!demoPlanted) demoPlanted = { x: c.x, y: c.y };
      bomb = { state: "planted", x: demoPlanted.x, y: demoPlanted.y,
               timer: +(60 - cyc).toFixed(1), carrier: "demo-" + CARRIER };
    } else if (cyc < 62) {
      bomb = { state: "exploded", x: demoPlanted ? demoPlanted.x : undefined,
               y: demoPlanted ? demoPlanted.y : undefined, carrier: "demo-" + CARRIER };
    } else {
      bomb = { state: "carried", carrier: "demo-" + CARRIER };
    }

    const players = DEMO_PLAYERS.map((d, i) => ({
      id: "demo-" + i, name: d.name, team: d.team,
      x: d.x, y: d.y, yaw: d.yaw, hp: 100,
      alive: !d.dead,
      hasBomb: bomb.state === "carried" && bomb.carrier === "demo-" + i,
    }));
    setState({ map: "de_dust2", players, bomb, you: "demo-" + CARRIER, round: null }, "demo");
  }, 100);
}
