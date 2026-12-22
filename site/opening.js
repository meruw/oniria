// The opening film of the website.
//
// A ball of yarn rolls once around and lays its thread; flowers, stars, paws
// and more yarn pop up where it passes. Everything spirals in, the ball bursts,
// and out come a cat drawn in one line and the name of the game. Then the cat
// opens as a window onto the page. About five seconds; a click, a key, the
// wheel or a touch jumps to the window.
//
// The script in the head of index.html decides if the film plays, picks its
// colours and covers the page until it starts. For trying
// things out, ?film in the address always plays it, ?film=thread, seated or
// hops picks the ending and &look=0 to 4 the colours. Then __film(2.5) in the
// console holds the film at that second, and __film() lets it go on.
//
// The whole film is one function of time, drawn with flat shapes in a
// 1280 x 720 frame that is scaled and centred to fit the window.
(() => {
  "use strict";
  const root = document.documentElement;
  if (!root.classList.contains("film-wait")) return;
  const asked = new URLSearchParams(location.search);

  // ---- Its colours: a few evenings ----
  const LOOKS = [   // the last shape colour is the ink
    { paper: "#241d33", ink: "#fbeee6", ink2: "#fccc96", star: "#f08090", sat: "#fbd65c", shapes: ["#f08090", "#fccc96", "#8fd3a8", "#73c7f2", "#fbeee6"] },
    { paper: "#090d2d", ink: "#fff2d8", ink2: "#ffbe3b", star: "#ffbe3b", sat: "#ff6b5c", shapes: ["#ffbe3b", "#ff6b5c", "#2fcbb0", "#5b8def", "#fff2d8"] },
    { paper: "#0b221f", ink: "#fffae7", ink2: "#ffc94d", star: "#ffc94d", sat: "#ff8fa3", shapes: ["#6fbf5f", "#ffc94d", "#ff8fa3", "#3fa7d6", "#fffae7"] },
    { paper: "#161525", ink: "#fff2db", ink2: "#f2b705", star: "#f2600c", sat: "#0e8c8a", shapes: ["#f2600c", "#f2b705", "#0e8c8a", "#d7263d", "#fff2db"] },
    { paper: "#0a0f26", ink: "#f1f5ff", ink2: "#f9e08c", star: "#ffd23f", sat: "#ff5e8a", shapes: ["#ffd23f", "#ff5e8a", "#39e6c8", "#7c8cff", "#f1f5ff"] },
  ];
  const look = Number(root.dataset.look) || 0;
  const P = LOOKS[look];

  // ---- How the name arrives ----
  const THREAD = 0;   // the ball writes it with its thread
  const SEATED = 1;   // the cat sits down as its first letter
  const HOPS = 2;     // the ball hops along the letters and stays as the dot of the last one
  const named = ["thread", "seated", "hops"].indexOf(asked.get("film"));
  const ending = named >= 0 ? named : Math.floor(Math.random() * 3);
  const dotShape = asked.has("look") ? look % 3 : Math.floor(Math.random() * 3);   // what the ball leaves on the first i

  // ---- Time ----
  const FAST = 1.45;   // the orbits run on a faster clock, `w`
  const LAP0 = .15, LAP1 = .95, WIND = 2.12, PULL0 = 2.3, PULL1 = 2.55, SEED = 2.48;
  const SHIFT = SEED / FAST - 2.08;   // everything from the burst on runs on `t`
  const POP = 2.08, LEAVE = 4.55, HOLE = 4.94, END = 5.62;
  const CX = 640, CY = 360, TAU = 2 * Math.PI, PI = Math.PI;
  const CAT_Y = 272, CAT_R = 64, SEED_R = 16;
  const SIZE = 158, BASE = .36;   // of the letters, and how far below their middle they stand
  const WORD_Y = ending === SEATED ? 352 : 440;

  const { sin, cos, min, max, abs, floor, hypot, exp, pow } = Math;
  const clamp = (x) => min(1, max(0, x));
  const prog = (t, a, b) => clamp((t - a) / (b - a));
  const lerp = (a, b, p) => a + (b - a) * p;
  const smooth = (p) => p * p * (3 - 2 * p);
  const easeOut = (p) => 1 - pow(1 - p, 3);
  const easeIn = (p) => p * p * p;
  const easeInOut = (p) => p < .5 ? 4 * p * p * p : 1 - pow(-2 * p + 2, 3) / 2;
  const easeBack = (p, c) => 1 + (c + 1) * pow(p - 1, 3) + c * pow(p - 1, 2);
  const spring = (p) => p <= 0 ? 0 : p >= 1 ? 1 : 1 - exp(-7 * p) * cos(11 * p);
  const bump = (t, c, w) => max(0, 1 - abs(t - c) / w);
  // The game's own dice, in its single precision, so that the same petals fall.
  const f32 = Math.fround;
  function hash(i) {
    const v = f32(f32(sin(f32(f32(i * f32(127.1)) + f32(11.7)))) * f32(43758.5453));
    return v - floor(v);
  }
  const rgb = (hex) => [1, 3, 5].map((i) => parseInt(hex.slice(i, i + 2), 16));
  const mix = (a, b, p) => [lerp(a[0], b[0], p), lerp(a[1], b[1], p), lerp(a[2], b[2], p)];
  const css = (c) => `rgb(${floor(c[0])},${floor(c[1])},${floor(c[2])})`;
  const INK = rgb(P.ink), INK2 = rgb(P.ink2), STAR = rgb(P.star), PAPER = rgb(P.paper), SHAPES = P.shapes.map(rgb);

  // ---- The canvas: the whole window, over everything on the page ----
  const sheet = document.createElement("canvas");
  sheet.className = "film-sheet";
  sheet.setAttribute("aria-hidden", "true");
  const ctx = sheet.getContext("2d");
  let scale = 1, left = 0, top = 0, wide = 1000;
  function resize() {
    const dpr = min(2, window.devicePixelRatio || 1), w = sheet.clientWidth, h = sheet.clientHeight;
    const fit = min(w / 760, h / 620);
    sheet.width = Math.round(w * dpr);
    sheet.height = Math.round(h * dpr);
    scale = fit * dpr;
    left = sheet.width / 2 - CX * scale;
    top = sheet.height / 2 - CY * scale;
    wide = (hypot(w, h) / 2 / fit + 90) / .7;   // a cat this big covers the window: the head is narrowest at about 0.7
  }

  // ---- Drawing ----
  // A place to draw in, like a sheet of paper that is moved, turned and scaled.
  function push(x, y, turn = 0, sx = 1, sy = sx) {
    ctx.save();
    ctx.translate(x, y);
    if (turn) ctx.rotate(turn);
    if (sx !== 1 || sy !== 1) ctx.scale(sx, sy);
  }
  const pop = () => ctx.restore();
  function color(c, alpha = 1) { ctx.fillStyle = ctx.strokeStyle = c; ctx.globalAlpha = clamp(alpha); }
  function dot(x, y, r) { if (r > 0) { ctx.beginPath(); ctx.arc(x, y, r, 0, TAU); ctx.fill(); } }
  function oval(rx, ry) { ctx.beginPath(); ctx.ellipse(0, 0, rx, ry, 0, 0, TAU); ctx.fill(); }
  function ring(x, y, r, w) { if (r > 0) { ctx.lineWidth = w; ctx.beginPath(); ctx.arc(x, y, r, 0, TAU); ctx.stroke(); } }
  function addDot(path, x, y, r) { path.moveTo(x + r, y); path.arc(x, y, r, 0, TAU); }

  // ---- The shapes: flat, soft, one colour each. Built once, one unit big. ----
  const SPARKLE = new Path2D();   // a plump sparkle with four rounded tips: a thin one with a rim of .13 all around
  for (let i = 0; i < 4; i++) {
    const a = i * PI / 2 - PI / 2, b = a + PI / 2, m = a + PI / 4;   // from one tip to the next, with the waist between them
    const xs = [cos(a) * .87, cos(m) * .348, cos(b) * .87], ys = [sin(a) * .87, sin(m) * .348, sin(b) * .87];
    for (let k = 0; k <= 12; k++) {
      const t = k / 12, u = 1 - t, along = (v) => u * u * v[0] + 2 * u * t * v[1] + t * t * v[2], slope = (v) => u * (v[1] - v[0]) + t * (v[2] - v[1]);
      const dx = slope(xs), dy = slope(ys), rim = .13 / hypot(dx, dy);
      SPARKLE.lineTo(along(xs) + dy * rim, along(ys) - dx * rim);
    }
    SPARKLE.arc(xs[2], ys[2], .13, b - 1.195, b + 1.195);
  }
  SPARKLE.closePath();
  function star(r) { if (r > 0) { push(0, 0, 0, r); ctx.fill(SPARKLE); pop(); } }
  function blossom(d, r, middle) {
    ctx.beginPath();
    for (let i = 0; i < 5; i++) { const a = -PI / 2 + i * TAU / 5; addDot(ctx, cos(a) * d, sin(a) * d, r); }
    addDot(ctx, 0, 0, middle);
    ctx.fill();
  }
  function flower(r, c, bloom) {   // a scalloped outline with a dot
    color(c);
    blossom(r * .5 * bloom, r * .44, r * .34);
    color(P.paper);
    blossom(r * .5 * bloom, r * .31, r * .32);
    color(c);
    dot(0, 0, r * .11);
  }
  const PAW = new Path2D();   // one pad and four toes, toes pointing up
  PAW.ellipse(0, .3, .56, .46, 0, 0, TAU);
  for (const [x, y] of [[-.62, -.22], [-.22, -.62], [.22, -.62], [.62, -.22]]) {
    const a = x * .5;
    PAW.moveTo(x + .2 * cos(a), y + .2 * sin(a));
    PAW.ellipse(x, y, .2, .24, a, 0, TAU);
  }
  function paw(r) { push(0, 0, 0, r); ctx.fill(PAW); pop(); }
  const YARN_END = new Path2D(), YARN_TURNS = new Path2D();   // its loose end, and the thread wound across
  for (let i = 0; i <= 16; i++) { const k = i / 16; YARN_END.lineTo(.35 + 1.35 * k, .9 + .2 * sin(k * 7.5) * (.4 + k)); }
  for (let k = 0; k < 3; k++) {
    const bow = .5 * (k - 1) - .12;
    for (let i = 0; i <= 12; i++) {
      const a = lerp(-1, 1, i / 12), x = bow + .42 * (1 - a * a), y = .72 * a * Math.sqrt(1 - bow * bow * .5);
      if (i) YARN_TURNS.lineTo(x, y); else YARN_TURNS.moveTo(x, y);
    }
  }
  for (let i = 0; i <= 8; i++) {   // two turns the other way, tucked under the rest
    const a = lerp(2.45, 3.75, i / 8), x = .12 + .98 * cos(a), y = .52 + .5 * sin(a);
    if (i) YARN_TURNS.lineTo(x, y); else YARN_TURNS.moveTo(x, y);
  }
  function yarn(r, c, tail) {   // the turns are cut out in the colour of the paper
    if (r <= 0) return;
    push(0, 0, 0, r);
    color(c);
    if (tail) { ctx.lineWidth = max(2.4 / r, .12); ctx.stroke(YARN_END); }
    dot(0, 0, 1);
    color(P.paper);
    ctx.lineWidth = .115;
    ctx.stroke(YARN_TURNS);
    pop();
  }

  // ---- Beat one: three orbits, every shape in its own slot ----
  const FLOWER = 0, YARN = 1, SPARK = 2, DOT = 3, PLUS = 4, STEP = 5;
  const BANDS = [
    { R: 106, w: -.5, v: -2.4, late: .07 },
    { R: 180, w: .26, v: 1.9, late: 0 },
    { R: 262, w: .38, v: 1.5, late: .12 },
  ];
  const lap = (w) => w < LAP1 ? smooth(prog(w, LAP0, LAP1)) : 1 + .45 * easeOut(prog(w, LAP1, 1.4));
  const ball = { x: 0, y: 0 };
  function ballAt(u) {   // once around the middle orbit, then in to the centre
    const v = u <= 1 ? 0 : min(1, (u - 1) / .45);
    const a = -PI / 2 + (u <= 1 ? TAU * u : 2.8 * v), r = 180 * pow(1 - v, 1.4);
    ball.x = cos(a) * r;
    ball.y = sin(a) * r;
    return ball;
  }
  const slots = [];
  function fill(band, a0, items, big) {
    items.forEach(([kind, r], k) => {
      const angle = a0 + k * TAU / items.length;
      let best = .15, least = 9;
      for (let i = 0; i <= 200; i++) {   // when does the ball pass this slot?
        const w = .15 + i * .004;
        const gap = -PI / 2 + TAU * smooth(prog(w, LAP0, LAP1)) - angle - BANDS[band].w * w;
        const d = abs((gap % TAU + TAU + PI) % TAU - PI);
        if (d < least) { least = d; best = w; }
      }
      const n = slots.length;
      const shades = kind === FLOWER || kind === YARN ? 4 : 5;   // these two are never the colour of the ink
      slots.push({ kind, r, band, a0: angle, at: best + BANDS[band].late, ph: hash(n + 3) * TAU, tilt: (hash(n + 71) - .5) * .4, big, color: P.shapes[n % shades] });
    });
  }
  fill(1, .2, [[FLOWER, 32], [YARN, 27], [FLOWER, 29], [YARN, 23], [FLOWER, 31], [YARN, 26], [FLOWER, 28], [YARN, 24]], true);
  fill(1, .2 + .5 * TAU / 8, [[DOT, 8], [STEP, 12], [DOT, 7], [PLUS, 9], [DOT, 9], [STEP, 12], [DOT, 7], [PLUS, 9]], false);
  fill(0, .1, [[SPARK, 14], [DOT, 7], [PLUS, 8], [SPARK, 13], [DOT, 6], [SPARK, 15], [DOT, 8], [PLUS, 8], [SPARK, 13], [DOT, 6]], false);
  fill(2, 0, [[FLOWER, 20], [DOT, 8], [STEP, 14], [YARN, 13], [SPARK, 17], [DOT, 6], [PLUS, 9], [FLOWER, 21], [DOT, 8], [YARN, 12], [STEP, 14], [SPARK, 18], [DOT, 7], [PLUS, 9]], false);

  const dust = [];   // shed by the ball on the way
  for (let i = 0; i < 48; i++) {
    const born = .17 + i / 48 * 1.2, from = ballAt(lap(born));
    dust.push({
      born, life: min(.6 + hash(i) * .6, 2.2 - born), size: 1.8 + hash(i + 200) * 2.8,
      x: CX + from.x + (hash(i + 50) - .5) * 12, dx: (hash(i + 90) - .5) * 52,
      y: CY + from.y + (hash(i + 130) - .5) * 12, dy: (hash(i + 170) - .5) * 52 + 16,
    });
  }

  function drawShape(o, c, alpha, bloom) {
    const solid = alpha > .8;   // the ghosts are plain blots
    color(c, alpha);
    switch (o.kind) {
      case FLOWER: if (solid) flower(o.r * 1.06, c, bloom); else ring(0, 0, o.r * .8, o.r * .26); break;
      case YARN: if (solid) yarn(o.r, c, true); else dot(0, 0, o.r); break;
      case SPARK: star(o.r * 1.12); break;
      case STEP: paw(o.r); break;
      case PLUS:
        ctx.lineWidth = 4;
        ctx.beginPath();
        ctx.moveTo(-o.r, 0); ctx.lineTo(o.r, 0);
        ctx.moveTo(0, -o.r); ctx.lineTo(0, o.r);
        ctx.stroke();
        break;
      default: dot(0, 0, o.r);
    }
  }
  const pose = { x: 0, y: 0, scale: 1, turn: 0, p: 0, pull: 0 }, ghost = { ...pose };
  const GHOSTS = [[.045, .1], [.03, .18], [.015, .3]];   // how far behind, and how strong
  function place(out, o, w, lag) {   // false while the shape is not there
    const b = BANDS[o.band], p = prog(w, o.at, o.at + .34), wl = w - lag;
    const pull = easeIn(prog(wl, PULL0 + o.band * .04, PULL1));
    if (p <= 0 || pull >= 1) return false;
    const settled = smooth(prog(w, o.at + .3, o.at + .75));
    const angle = o.a0 + b.w * w + b.v * easeIn(prog(wl, WIND - .1, PULL1)) - .14 * (1 - easeOut(p));
    let r = lerp(b.R + (180 - b.R) * .45, b.R, easeBack(p, 1.4));
    r *= 1 + .045 * (1 - easeInOut(prog(w, 1.15, 1.5)));      // the ring tightens once it is full
    r *= 1 + .08 * sin(PI * prog(w, WIND, PULL0 + .02));      // breathes out before the collapse
    r += 3.5 * sin(3 * angle - w * 5 + o.band * 2) * settled; // a wave runs through each band
    r *= 1 - pull;
    const own = o.kind === PLUS ? 1.4 * (w - o.at)
      : o.kind === FLOWER ? .5 * (w - o.at)
      : o.kind === YARN ? settled * sin(w * 2 + o.ph) * .35
      : settled * sin(w * 2.2 + o.ph) * .22;
    out.x = CX + cos(angle) * r;
    out.y = CY + sin(angle) * r;
    out.scale = easeBack(p, 2.6) * (1 + settled * .07 * sin(w * 5.2 + o.ph)) * (1 - .82 * pull);
    out.turn = (o.kind === STEP ? angle + PI : o.tilt) - 1.8 * (1 - easeOut(p)) + own + (b.v < 0 ? -2.4 : 2.4) * pull;   // paws walk along their orbit
    out.p = p;
    out.pull = pull;
    return true;
  }
  function drawOrbits(w) {
    const collapse = easeIn(prog(w, PULL0, PULL1));
    // light gathering in the centre
    const glow = (.34 * easeOut(prog(w, 1, 1.7)) + .05 * sin(w * 7) * prog(w, 1.2, 1.6) + .4 * collapse) * (1 - prog(w, PULL1, PULL1 + .3));
    if (glow > 0) {
      const r = lerp(78, 140, collapse) + 6 * sin(w * 7), light = ctx.createRadialGradient(CX, CY, 0, CX, CY, r);
      light.addColorStop(0, `rgba(${STAR},${clamp(glow)})`);
      light.addColorStop(1, `rgba(${STAR},0)`);
      color(light);
      dot(CX, CY, r);
    }
    if (w >= PULL1) return;

    const u = lap(w), seen = min(1, u), guide = .24 * (1 - prog(w, WIND, PULL0 + .12));
    const swell = (1 + .045 * (1 - easeInOut(prog(w, 1.15, 1.5)))) * (1 + .08 * sin(PI * prog(w, WIND, PULL0 + .02)));
    if (guide > 0) {   // dotted orbits, turning with their bands
      color(P.ink, guide);
      ctx.beginPath();
      for (let b = 0; b < 3; b += 2) {
        const n = floor(TAU * BANDS[b].R / 10), r = BANDS[b].R * swell;
        for (let i = 0; i < n && i / n <= seen; i++) {
          const a = -PI / 2 + TAU * i / n + BANDS[b].w * w * .2;
          addDot(ctx, CX + cos(a) * r, CY + sin(a) * r, 1);
        }
      }
      ctx.fill();
    }
    // and on the middle one the thread the ball has laid, a little loose
    color(P.star);
    ctx.lineWidth = 3.2;
    ctx.beginPath();
    const turned = 1.9 * easeIn(prog(w, WIND - .1, PULL1));
    for (let i = 0; i <= 140 && i / 140 <= seen + .0001; i++) {
      const k = i / 140, a = -PI / 2 + TAU * k + turned, r = (180 * swell + 3.5 * sin(k * 38 + w * 2) + 2 * sin(k * 90)) * (1 - collapse);
      ctx.lineTo(CX + cos(a) * r, CY + sin(a) * r);
    }
    for (let i = 0; i <= 24 && u > 1; i++) {
      const q = ballAt(1 + (min(u, 1.45) - 1) * i / 24);
      ctx.lineTo(CX + q.x * (1 - collapse), CY + q.y * (1 - collapse));
    }
    ctx.stroke();

    dust.forEach((d, i) => {
      const age = (w - d.born) / d.life;
      if (age <= 0 || age >= 1) return;
      const e = easeOut(age), r = d.size * (1 - .4 * age);
      push(d.x + d.dx * e, d.y + d.dy * e, w * 3 + i);
      color(P.shapes[i % 5], sin(PI * age) * (.6 + .4 * sin(w * 18 + i)));
      if (i & 1) star(r * 1.7); else dot(0, 0, r);
      pop();
    });
    for (const o of slots) {   // the shapes, with ghosts once they start to fall inward
      if (!place(pose, o, w, 0)) continue;
      if (pose.pull > .01) for (const [lag, alpha] of GHOSTS) {
        if (!place(ghost, o, w, lag)) continue;
        push(ghost.x, ghost.y, ghost.turn, ghost.scale);
        drawShape(o, o.color, alpha, 1);
        pop();
      }
      const q = o.big ? prog(w, o.at + .12, o.at + .55) : 0;
      if (q > 0 && q < 1) { color(o.color, .5 * (1 - q)); ring(pose.x, pose.y, o.r * 1.15 + 6 + 20 * easeOut(q), 2); }   // a soft ring blooms off each big one as it lands
      push(pose.x, pose.y, pose.turn, pose.scale);
      drawShape(o, o.color, 1, lerp(.4, 1, easeOut(pose.p)));
      pop();
    }
    ctx.lineCap = "butt";
    for (let i = 0; i < 16; i++) {   // streaks pulled into the centre
      const q = prog(w, PULL0 - .1 + (i % 4) * .03, PULL1);
      if (q <= 0 || q >= 1) continue;
      const a = i * TAU / 16 + .2 + 1.2 * easeIn(q), r1 = lerp(330, 24, easeIn(q)), r2 = lerp(330, 24, easeIn(clamp(q + .14)));
      color(P.shapes[i % 5], .55 * sin(PI * q));
      ctx.lineWidth = 2.5;
      ctx.beginPath();
      ctx.moveTo(CX + cos(a) * r1, CY + sin(a) * r1);
      ctx.lineTo(CX + cos(a + .1) * r2, CY + sin(a + .1) * r2);
      ctx.stroke();
    }
    ctx.lineCap = "round";
    if (w > .12) {   // the ball: it rolls around, then sits in the middle and winds everything up
      const q = ballAt(min(u, 1.45));
      const r = 17 * easeBack(prog(w, .12, .32), 2.4) * (1 + .1 * sin(w * 9) * prog(w, 1.4, 1.7)) + 9 * easeIn(prog(w, PULL0, SEED));
      push(CX + q.x, CY + q.y, u * 11 + 6 * easeIn(prog(w, WIND, SEED)));
      yarn(r, P.star, false);
      pop();
    }
  }

  // ---- Beat two: the burst and the cat ----
  function drawBurst(t) {
    const p = prog(t, POP, 2.6), p2 = prog(t, POP, 2.75), e = easeOut(p2);
    if (p <= 0 || p >= 1) return;
    color(P.star, (1 - p) * .85);
    ring(CX, CY, lerp(36, 215, easeOut(p)), lerp(9, .5, p));
    color(P.sat, (1 - p) * .5);
    ring(CX, CY, lerp(20, 150, easeOut(prog(t, 2.14, 2.6))), lerp(5, .5, p));
    for (let i = 0; i < 12; i++) {
      const a = i * TAU / 12 + .31 + .5 * e, d = lerp(48, 170 + (i % 2) * 52, e), r = (9 - (i % 3) * 2) * (1 - easeIn(p2));
      push(CX + cos(a) * d, CY + sin(a) * d, a + p2 * 3);
      color(P.shapes[i % 5]);
      if (i % 2) star(r * 1.3); else dot(0, 0, r * .7);
      pop();
    }
  }
  // The cat's head, one unit to each cheek. `ears`: 0 folded flat, 1 up. `twitch` moves the right one.
  function head(path, twitch, ears) {
    const tx = lerp(.7, .86, ears), ty = lerp(-.72, -1.04, ears), ox = lerp(.97, 1.03, ears), oy = lerp(-.5, -.72, ears), ix = lerp(.5, .58, ears), iy = lerp(-.78, -.96, ears);
    path.moveTo(-.95, -.18);
    path.quadraticCurveTo(-ox, oy, -tx, ty);
    path.quadraticCurveTo(-ix, iy, -.34, -.74);
    path.quadraticCurveTo(0, -.88, .34, -.74);
    path.quadraticCurveTo(ix + twitch * .4, iy - twitch * .3, tx + twitch, ty - twitch * .4);
    path.quadraticCurveTo(ox + twitch * .5, oy, .95, -.18);
    path.bezierCurveTo(1.1, .3, .78, .8, 0, .8);
    path.bezierCurveTo(-.78, .8, -1.1, .3, -.95, -.18);
    path.closePath();
  }
  const HEAD = new Path2D();
  head(HEAD, 0, 1);
  function silhouette(x, y, turn, r) { if (r > 0) { push(x, y, turn, r); ctx.fill(HEAD); pop(); } }
  const glad = (t) => smooth(prog(t, 4.2, 4.34));   // the pleased squint just before the window
  function drawCat(r, t, aux, weight) {
    const h = glad(t), f = 2.2 + (t - 2.8) * 1.5, front = smooth(clamp(sin(f) * 2.2)) * smooth(prog(t, 2.95, 3.25)) * (1 - h);
    const gx = .045 * cos(f) * front, gy = .022 * front;   // its eyes follow the flower while it passes in front
    const breathe = 1 + .012 * sin(t * 2.6) + .06 * sin(PI * prog(t, 4.22, 4.5));
    const open = prog(t, 2.4, 2.6) * (1 - .92 * bump(t, 3.3, .13)) * (1 - h * 2);
    push(0, 0, 0, max(.01, r));
    ctx.translate(0, .8);   // it sways and breathes from the chin
    ctx.rotate(gx * 1.5);
    ctx.scale(1, breathe);
    ctx.translate(0, -.8);
    color(P.star);
    ctx.lineWidth = weight;
    ctx.beginPath();
    head(ctx, .09 * bump(t, 3.82, .13), spring(prog(t, 2.14, 2.78)));   // one ear twitches; ears spring up after the head
    ctx.stroke();
    if (aux > 0) {
      for (let s = -1; s <= 1; s += 2) {
        if (h > 0) { push(s * .58, .2); color(P.sat, .5 * h * aux); oval(.13, .075); pop(); }   // a blush comes with the squint
        if (h > .5) {   // eyes: two little arches
          color(css(mix(PAPER, INK, aux)));
          ctx.lineWidth = .055;
          ctx.beginPath();
          ctx.arc(s * .36, .056, .1125, PI * 1.14, PI * 1.86);
          ctx.stroke();
        } else { push(s * .36 + gx, gy); color(P.ink, aux); oval(.09, max(.018, .108 * open)); pop(); }   // eyes: two dots that blink
      }
      color(P.sat, aux);   // nose
      ctx.beginPath();
      ctx.moveTo(-.068, .25);
      ctx.lineTo(0, .335);
      ctx.lineTo(.068, .25);
      ctx.fill();
    }
    pop();
  }
  // A swirl of petals circles the head: a small flower leads, petals trail
  // behind and thin out. It passes behind the head at the back and in front
  // under the chin.
  function drawSwirl(t, front, y, k0) {
    const gone = easeIn(prog(t, 4.45, 4.7)), k = k0 * (1 - gone);
    if (t < 2.4 || gone >= 1 || k <= 0) return;
    push(CX, y, 0, k);
    ctx.translate(0, 14);
    ctx.rotate(-.28);
    for (let i = 9; i >= 0; i--) {
      const f = 2.2 + (t - 2.8) * 1.5 - i * .23, born = easeBack(prog(t, 2.45 + i * .05, 2.78 + i * .05), 2.2), u = i / 9;
      if ((sin(f) > 0) !== front || born <= 0) continue;
      push(cos(f) * 112, sin(f) * 34 + sin(t * 3 + i * 1.7) * 2.2 * u, i ? f * 1.5 + i : t * 1.3, born * (1 + .16 * sin(f)));
      if (i) {
        const r = lerp(8.5, 3, u);
        color(P.shapes[i % 4], lerp(1, .4, u));
        if (i % 3 === 2) star(r * 1.2); else oval(r * .58, r);
      } else flower(13, P.sat, 1);
      pop();
    }
    pop();
  }
  const petals = [];   // a few tumble down behind the name
  for (let i = 0; i < 8; i++) petals.push({ born: 2.75 + hash(i + 300), ph: hash(i + 320) * TAU, r: 6 + hash(i + 340) * 4.5, x: CX - 340 + hash(i + 360) * 640, dx: 30 + hash(i + 380) * 50, y: CY - 230 + hash(i + 400) * 130 });
  function drawPetals(t) {
    const gone = 1 - prog(t, 4.35, 4.55);
    if (gone <= 0) return;
    petals.forEach((d, i) => {
      const a = t - d.born, life = prog(a, 0, 1.7);
      if (a <= 0 || life >= 1) return;
      push(d.x + d.dx * a + sin(a * 3 + d.ph) * 16, d.y + 150 * a * (.6 + .35 * a), a * 2.4 + d.ph, 1, .52 + .48 * sin(a * 5 + d.ph));
      color(P.shapes[i % 4], pow(sin(PI * life), .6) * .8 * gone);
      oval(d.r * .55, d.r);
      pop();
    });
  }
  const TWINKLES = [[-170, -120, 3, 12], [186, -50, 3.5, 10]];
  function drawTwinkles(t) {
    TWINKLES.forEach(([x, y, at, r], i) => {
      const p = prog(t, at, at + .6);
      if (p <= 0 || p >= 1) return;
      push(CX + x, CY + y, p * 1.2, max(.01, sin(PI * p)));
      color(P.shapes[i + 1]);
      star(r);
      pop();
    });
  }

  // ---- The name in round letters ----
  // Outlines traced from M PLUS Rounded 1c ExtraBold, which is under the SIL
  // Open Font License 1.1.
  // Thousandths of an em around the middle of each letter.
  const OUTLINES = {
    a: { wide: 579, loops: [
      [-46, -170, 18, -171, 48, -168, 95, -161, 120, -153, 145, -143, 172, -125, 191, -105, 206, -80, 220, -37,
       226, 3, 227, 300, 226, 315, 218, 333, 195, 353, 183, 358, 170, 359, 123, 358, 108, 353, 92, 343, 80,
       325, 73, 290, 45, 318, 23, 336, -22, 358, -70, 368, -125, 366, -155, 358, -192, 336, -216, 313, -234,
       285, -243, 260, -248, 233, -250, 208, -246, 168, -231, 125, -216, 103, -197, 84, -160, 60, -102, 39,
       -40, 30, 58, 26, 64, 23, 63, -7, 55, -30, 43, -43, 20, -54, -20, -58, -62, -56, -175, -38, -197, -44,
       -214, -60, -218, -70, -220, -82, -216, -107, -206, -127, -187, -146, -170, -153, -130, -161],
      [-12, 122, -40, 127, -62, 135, -82, 148, -95, 165, -101, 185, -99, 218, -86, 238, -70, 249, -52, 253,
       -35, 253, 3, 246, 20, 236, 35, 223, 48, 208, 56, 193, 64, 165, 65, 130, 63, 123, 55, 121] ] },
    i: { wide: 352, loops: [
      [-40, -390, 35, -391, 50, -386, 68, -374, 81, -352, 84, -317, 79, -295, 66, -277, 55, -269, 38, -262,
       -30, -261, -40, -262, -52, -266, -70, -279, -79, -290, -85, -307, -86, -335, -83, -352, -75, -367, -65,
       -378],
      [-40, -160, 28, -161, 45, -158, 60, -150, 71, -140, 79, -127, 83, -112, 83, 310, 79, 325, 68, 341, 55,
       351, 38, 358, -30, 359, -47, 356, -62, 348, -73, 338, -85, 313, -86, -110, -81, -127, -71, -142, -57,
       -153] ] },
    n: { wide: 613, loops: [
      [51, -170, 93, -171, 115, -168, 163, -153, 180, -143, 195, -130, 213, -107, 223, -87, 238, -30, 244, 25,
       244, 300, 243, 313, 238, 328, 220, 349, 200, 358, 193, 359, 133, 358, 113, 349, 96, 333, 89, 318, 87,
       300, 87, 60, 83, 10, 75, -15, 63, -31, 50, -38, 33, -43, 13, -44, -2, -43, -25, -36, -42, -23, -63, -2,
       -78, 28, -81, 48, -81, 303, -82, 315, -90, 333, -105, 349, -125, 358, -195, 358, -210, 353, -233, 333,
       -240, 315, -242, 303, -242, -102, -241, -115, -236, -130, -217, -151, -202, -158, -185, -161, -135,
       -160, -115, -153, -102, -142, -92, -127, -85, -96, -50, -129, -30, -143, 8, -160] ] },
    o: { wide: 586, loops: [
      [-31, -170, 25, -170, 75, -163, 110, -153, 155, -131, 192, -100, 221, -62, 244, -15, 256, 35, 261, 100,
       256, 163, 244, 213, 221, 260, 192, 298, 155, 328, 110, 350, 63, 363, 0, 369, -62, 364, -112, 351, -157,
       328, -194, 298, -224, 260, -246, 213, -258, 163, -263, 98, -258, 35, -243, -22, -230, -50, -213, -77,
       -177, -116, -135, -144, -87, -161],
      [-12, -58, -35, -53, -55, -43, -71, -27, -81, -12, -91, 13, -96, 38, -100, 80, -100, 118, -93, 175, -83,
       205, -73, 223, -55, 241, -40, 249, -25, 253, 0, 256, 33, 251, 48, 244, 68, 226, 78, 210, 88, 185, 93,
       160, 97, 118, 97, 80, 96, 53, 88, 13, 81, -7, 71, -25, 53, -43, 33, -53, 10, -58] ] },
    r: { wide: 505, loops: [
      [-143, -160, -77, -161, -65, -158, -50, -151, -37, -137, -29, -120, -25, -61, 8, -97, 30, -115, 70, -138,
       115, -153, 155, -160, 175, -156, 193, -140, 204, -117, 205, -97, 201, -75, 196, -65, 180, -49, 160, -39,
       100, -28, 60, -11, 26, 15, 2, 45, -13, 80, -21, 118, -22, 300, -24, 318, -29, 330, -40, 343, -50, 351,
       -67, 358, -132, 359, -150, 356, -173, 340, -183, 325, -186, 315, -188, -105, -183, -127, -173, -142,
       -160, -153] ] },
  };
  // Goes around an outline through the middles of its sides: gentle turns come
  // out as curves, so that no corners show on a big screen, and sharp ones stay.
  function trace(path, xs, ys) {
    const n = xs.length;
    path.moveTo((xs[n - 1] + xs[0]) / 2, (ys[n - 1] + ys[0]) / 2);
    for (let i = 0; i < n; i++) {
      const a = (i + n - 1) % n, b = (i + 1) % n, x = xs[i], y = ys[i], mx = (x + xs[b]) / 2, my = (y + ys[b]) / 2;
      const ux = x - xs[a], uy = y - ys[a], vx = xs[b] - x, vy = ys[b] - y;
      if ((ux * vx + uy * vy) / (hypot(ux, uy) * hypot(vx, vy)) > .75) path.quadraticCurveTo(x, y, mx, my);
      else { path.lineTo(x, y); path.lineTo(mx, my); }
    }
    path.closePath();
  }
  // The dot of an i is left out: something else always takes its place.
  const LETTERS = {};
  for (const [name, { wide: advance, loops }] of Object.entries(OUTLINES)) {
    const letter = LETTERS[name] = { path: new Path2D(), advance: advance / 1000, top: 9, dotX: 0, dotY: 0, dotR: 0 };
    for (const p of loops) {
      const xs = p.filter((_, i) => i % 2 === 0).map((v) => v / 1000), ys = p.filter((_, i) => i % 2).map((v) => v / 1000);
      const x0 = min(...xs), x1 = max(...xs), y0 = min(...ys), y1 = max(...ys);
      if (name === "i" && y1 < 0) { letter.dotX = (x0 + x1) / 2; letter.dotY = (y0 + y1) / 2; letter.dotR = (x1 - x0) / 2; continue; }
      letter.top = min(letter.top, y0);
      trace(letter.path, xs, ys);
    }
  }
  const word = [];   // each letter and the place of its middle
  let wordL = CX, wordR = CX;
  {
    const name = [..."oniria"].map((c) => LETTERS[c]), width = name.reduce((sum, l) => sum + l.advance, 0) * SIZE;
    wordL = CX - width / 2;
    wordR = wordL;
    for (const letter of name) { word.push({ letter, x: wordR + letter.advance * SIZE / 2 }); wordR += letter.advance * SIZE; }
  }
  const WORD = new Path2D();   // all of it, for the highlight
  word.forEach(({ letter, x }, i) => { if (ending !== SEATED || i) WORD.addPath(letter.path, new DOMMatrix([SIZE, 0, 0, SIZE, x, WORD_Y])); });
  const inkAt = (x) => mix(INK, INK2, clamp((x - wordL) / (wordR - wordL)));   // one gradient along the whole word
  const GLINT = css(mix(STAR, [255, 255, 255], .45));

  // Where the cat sits once it is out.
  const seat = ending === SEATED ? { x: word[0].x - 20, y: WORD_Y + (word[0].letter.top + BASE) * .5 * SIZE + 4, r: 52 } : { x: CX, y: CAT_Y, r: CAT_R };
  const HOP0 = 3.02, HOP = .17;   // when the ball lands on the first letter, and how long each hop takes
  const stops = word.slice(0, 5).map(({ letter, x }, i) => i === 4   // where it lands, and to stay
    ? { x: x + letter.dotX * SIZE, y: WORD_Y + letter.dotY * SIZE }
    : { x, y: WORD_Y + letter.top * SIZE - 22 });

  function drawDotShape(which, r, grow, t) {   // something small in place of the dot of an i
    if (grow <= 0) return;
    push(0, 0, 0, max(.01, grow));
    if (which === 0) { ctx.translate(0, -r * .1); ctx.rotate(.12 * sin(t * 3)); color(P.sat); paw(r * 1.35); }
    else if (which === 1) { ctx.rotate(.5 * t); flower(r * 1.45, P.shapes[2], 1); }
    else { ctx.rotate(.2 * sin(t * 2.4)); color(P.shapes[3]); star(r * 1.6); }
    pop();
  }
  // A sparkle spins up on each slot, then the letter pops out of it and cools to ink.
  function drawWord(t) {
    const n = word.length, mid = (n - 1) / 2, base = WORD_Y + SIZE * BASE, seated = ending === SEATED;
    const towardX = seated ? word[0].x : CX, towardY = seated ? WORD_Y : CAT_Y + 70;
    for (let i = seated ? 1 : 0; i < n; i++) {   // the cat is the first letter when it is seated
      const { letter, x } = word[i], t0 = (seated ? 2.62 : 2.42) + i * .07, sp = prog(t, t0 - .2, t0 + .12), seed = i % 4;
      if (sp > 0 && sp < 1) {
        push(x, WORD_Y + 14, sp * 2.6, max(.01, sin(PI * sp)));
        color(P.shapes[seed]);
        star(15);
        pop();
      }
      const p = prog(t, t0, t0 + .46), edge = abs(i - mid) / mid, o0 = 4.4 + (1 - edge) * .08, q = easeIn(prog(t, o0, o0 + .18));   // on the way out the letters shrink toward the cat
      if (p <= 0 || q >= 1) continue;
      const up = -22 * sin(PI * clamp(p * 1.3)) * (1 - p), s = easeBack(p, 3) * (1 - q), cool = easeOut(clamp(p * 1.5 - .15));
      if (s <= 0) continue;
      let squash = 0, lit = 0;
      if (ending === HOPS) {   // the ball has just landed on it
        const since = t - HOP0 - i * HOP;
        if (since > 0 && i <= 4) { squash = exp(-since * 8) * cos(since * 24); lit = exp(-since * 3.2); }
      }
      push(lerp(x, towardX, .3 * q), lerp(base, towardY + SIZE * BASE, .4 * q) + up, (1 - easeOut(p)) * (i % 2 ? .26 : -.26), s * (1 + .16 * squash), s * (1 - .26 * squash));
      ctx.translate(0, -SIZE * BASE);
      const half = letter.advance / 2, shade = ctx.createLinearGradient(-half, 0, half, 0);
      for (let k = 0; k < 2; k++) shade.addColorStop(k, css(mix(mix(inkAt(x + (k ? half : -half) * SIZE), SHAPES[(i + 1) % 4], lit * .85), SHAPES[seed], 1 - cool)));
      ctx.save();
      ctx.scale(SIZE, SIZE);
      color(shade, p * 4);
      ctx.fill(letter.path, "evenodd");
      ctx.restore();
      if (letter.dotR > 0) {
        const r = letter.dotR * SIZE;
        push(letter.dotX * SIZE, letter.dotY * SIZE);
        if (!seated) { if (i === 2) drawDotShape(dotShape, r, easeBack(prog(t, HOP0 + 2 * HOP + .12, HOP0 + 2 * HOP + .42), 2.6), t); }   // what the ball leaves behind on the first i
        else if (i === 2) drawDotShape(0, r, easeBack(prog(t, 3.2, 3.5), 2.6), t);
        else { ctx.rotate(.25 * sin(t * 2)); yarn(r * 1.3 * easeBack(prog(t, 3.32, 3.62), 2.6), P.star, true); }
        pop();
      }
      pop();
    }
    if (ending === HOPS && t > HOP0 - .3) {   // the ball, from letter to letter
      const u = (t - HOP0) / HOP, k = min(4, max(0, floor(u) + 1));   // the letter it is flying to
      const b = stops[k], ax = k ? stops[k - 1].x : word[0].x - 190, ay = k ? stops[k - 1].y : b.y + 130;
      const f = clamp(k ? u + 1 - k : (t - HOP0 + .3) / .3), high = (k ? 46 : 120) * 4 * f * (1 - f), rest = max(0, t - HOP0 - 4 * HOP);
      const gone = easeIn(prog(t, 4.44, 4.62)), settle = rest > 0 ? 9 * exp(-rest * 7) * abs(sin(rest * 15)) : 0;
      push(lerp(lerp(ax, b.x, f), CX, .3 * gone), lerp(lerp(ay, b.y, f) - high - settle, CAT_Y + 70, .4 * gone), min(u, 4) * 1.7 + .2 * sin(rest * 2.2) * clamp(rest), max(.01, 1 - gone));
      yarn(lerp(20, word[4].letter.dotR * SIZE * 1.3, clamp(rest * 5)), P.star, rest > .05);
      pop();
    }
    const g = prog(t, 3.75, 4.3);   // a slanted highlight that only shows on the letters
    if (g > 0 && g < 1) {
      const x = lerp(wordL - 110, wordR + 40, easeInOut(g)) + 17, gh = SIZE * .6;
      ctx.save();
      ctx.beginPath();
      for (let k = 0; k < 2; k++) {
        const a = x + (k ? 42 : 0), b = a + (k ? 8 : 28);
        ctx.moveTo(a + 17, WORD_Y - gh); ctx.lineTo(b + 17, WORD_Y - gh);
        ctx.lineTo(b - 17, WORD_Y + gh); ctx.lineTo(a - 17, WORD_Y + gh);
        ctx.closePath();
      }
      ctx.clip();
      color(GLINT, .55 + .45 * sin(PI * g));
      ctx.fill(WORD, "evenodd");
      ctx.restore();
    }
  }

  // ---- The name written with one thread, from the first letter to a tail that ends in the ball ----
  const UNIT = 92, THREAD_X = CX - 3.36 * UNIT, THREAD_Y = WORD_Y + 52, THREAD_W = 13;   // one unit is the height of an o
  const CURVES = [   // cubic curves, each from where the last one ended
    [.42, -1.12, .04, -.92, .04, -.46], [.04, -.08, .26, .03, .46, .03], [.82, .03, .95, -.28, .93, -.52], [.91, -.84, .7, -1.02, .56, -.9], [.44, -.78, .74, -.6, 1.02, -.68], [1.2, -.73, 1.3, -.94, 1.42, -.94],
    [1.54, -.94, 1.46, -.4, 1.42, 0], [1.46, -.48, 1.62, -.97, 1.9, -.96], [2.2, -.95, 2.13, -.55, 2.11, -.28], [2.09, -.02, 2.24, .05, 2.38, -.05], [2.58, -.2, 2.68, -.6, 2.74, -.93],
    [2.72, -.6, 2.67, -.32, 2.69, -.16], [2.72, .05, 2.9, .04, 3.02, -.08], [3.2, -.28, 3.28, -.62, 3.34, -.98],
    [3.36, -.84, 3.44, -.8, 3.56, -.82], [3.72, -.85, 3.8, -.84, 3.77, -.66], [3.74, -.46, 3.69, -.3, 3.71, -.15], [3.74, .05, 3.92, .04, 4.04, -.08], [4.22, -.28, 4.3, -.6, 4.36, -.93],
    [4.34, -.6, 4.29, -.32, 4.31, -.16], [4.34, .05, 4.5, .05, 4.62, -.06], [4.74, -.18, 4.78, -.34, 4.86, -.52],
    [5, -.86, 5.34, -1.08, 5.58, -.82], [5.32, -1.1, 4.88, -.9, 4.86, -.42], [4.85, .06, 5.24, .14, 5.44, -.24], [5.54, -.44, 5.6, -.68, 5.63, -.93], [5.6, -.6, 5.55, -.32, 5.58, -.15], [5.62, .06, 5.82, .06, 5.98, -.06],
    [6.24, -.26, 6.34, -.62, 6.62, -.6], [6.88, -.58, 6.86, -.24, 6.66, -.26], [6.52, -.28, 6.56, -.46, 6.68, -.44],
  ];
  const BACK = 10;     // this many points behind the pen the thread is clear of the gap around it
  const line = [];     // the points of the thread: x, y and how far along it they are, in units
  const twists = [];   // short slanted strokes all along: the twist of the thread
  const over = [];     // the points where it passes over an older part of itself
  let threadLength = 0, threadColor = "", twistColor = "";
  if (ending === THREAD) {
    let x0 = .8, y0 = -.8;
    const add = (x, y) => {
      const last = line[line.length - 1], p = { x: THREAD_X + x * UNIT, y: THREAD_Y + y * UNIT };
      if (last) threadLength += hypot(p.x - last.x, p.y - last.y) / UNIT;
      p.at = threadLength;
      line.push(p);
    };
    for (const [x1, y1, x2, y2, x3, y3] of CURVES) {
      for (let i = 0; i < 18; i++) {
        const t = i / 18, u = 1 - t, a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
        add(a * x0 + b * x1 + c * x2 + d * x3, a * y0 + b * y1 + c * y2 + d * y3);
      }
      x0 = x3;
      y0 = y3;
    }
    add(x0, y0);
    for (let i = 1; i < line.length; i++) {
      const p = line[i], q = line[i - 1];
      if (floor(p.at * 6) !== floor(q.at * 6)) {
        const len = max(.001, hypot(p.x - q.x, p.y - q.y)), ux = (p.x - q.x) / len, uy = (p.y - q.y) / len;
        twists.push({ i, x: p.x, y: p.y, dx: ux * 3.2 + uy * 4.4, dy: uy * 3.2 - ux * 4.4 });
      }
      if (i % 2 === 0 && line.some((o, k) => k < i - BACK && hypot(o.x - p.x, o.y - p.y) < THREAD_W + 4)) over.push(i);
    }
    // its colour goes from one end of the name to the other
    const gradient = (toward) => {
      const g = ctx.createLinearGradient(CX - 300, 0, CX + 300, 0);
      for (let k = 0; k < 2; k++) g.addColorStop(k, css(mix(mix(STAR, INK2, .75 * k), PAPER, toward)));
      return g;
    };
    threadColor = gradient(0);
    twistColor = gradient(.3);
  }
  function strand(from, to, c, w) {   // a stretch of the thread, from one of its points to another
    if (to <= from) return;
    color(c);
    ctx.lineWidth = w;
    ctx.beginPath();
    ctx.moveTo(line[from].x, line[from].y);
    for (let i = from + 1; i <= to; i++) ctx.lineTo(line[i].x, line[i].y);
    ctx.stroke();
  }
  function drawThread(t) {
    // written from the left, and reeled in from the left
    const pen = threadLength * easeInOut(prog(t, 2.42, 3.62)), gone = threadLength * easeIn(prog(t, 4.3, 4.62));
    let first = 0, last = 0;
    while (last + 1 < line.length && line[last + 1].at <= pen) last++;
    while (first < line.length && line[first].at < gone) first++;
    if (first <= last) {
      // Where it crosses itself a thin gap shows which part lies on top: the
      // paper around the new part is wiped, then that part is drawn again.
      let from = first, mark = 0;
      const twist = (to) => {   // up to this point, once nothing more is laid over it
        ctx.lineCap = "butt";
        ctx.lineWidth = 2;
        color(twistColor);
        ctx.beginPath();
        for (; mark < twists.length && twists[mark].i <= to; mark++) {
          const m = twists[mark];
          if (m.i > first) { ctx.moveTo(m.x - m.dx, m.y - m.dy); ctx.lineTo(m.x + m.dx, m.y + m.dy); }
        }
        ctx.stroke();
        ctx.lineCap = "round";
      };
      strand(first + BACK + 1, last, P.paper, THREAD_W + 6.4);
      for (const i of over) {
        if (i > last) break;
        if (i - first <= BACK) continue;
        strand(from, i - 1, threadColor, THREAD_W);
        twist(i - 1 - BACK - 4);
        color(P.paper);
        dot(line[i].x, line[i].y, THREAD_W / 2 + 3.2);
        strand(i - BACK, i, threadColor, THREAD_W);
        from = i;
      }
      strand(from, last, threadColor, THREAD_W);
      twist(last);
    }
    for (let i = 0; i < 2; i++) {   // the dots of the two i's are left by paws, once the ball has gone by
      const p = prog(t, 3.56 + i * .13, 3.86 + i * .13), q = easeIn(prog(t, 4.4, 4.56));
      if (p <= 0 || q >= 1) continue;
      push(THREAD_X + (i ? 4.4 : 2.78) * UNIT, THREAD_Y - 1.36 * UNIT - 26 * (1 - easeOut(p)), i ? .2 : -.16, max(.01, easeBack(p, 2.6) * (1 - q)));
      color(i ? P.shapes[2] : P.sat);
      paw(16);
      pop();
    }
    // the ball: out of the burst to the left, along the line as a pen, and to rest inside the tail
    const come = easeInOut(prog(t, 2.12, 2.44)), done = prog(t, 3.6, 3.85), leave = easeIn(prog(t, 4.5, 4.66));
    if (t > 2.12 && leave < 1) {
      const x = lerp(CX, line[last].x, come), y = lerp(CY, line[last].y, come) - 60 * sin(PI * come);
      push(x + 4 * done, y - done, pen * 2.1 + 6 * come + gone * 1.2);
      yarn(lerp(19, 25, easeBack(done, 2.2)) * (1 - leave) * lerp(.4, 1, come), P.star, false);
      pop();
    }
  }

  // ---- The film: draws the picture at this second ----
  function render(seconds) {
    const t = seconds - SHIFT, w = seconds * FAST;
    const go = easeInOut(prog(t, 4.6, 5.2)), x = lerp(seat.x, CX, go), y = lerp(seat.y, CY, go), turn = .16 * easeInOut(prog(t, 4.72, 5.6));
    const sat = wide * easeIn(prog(t, 4.82, 5.48));
    const flood = (c) => { color(c); ctx.fillRect(CX - 2 * wide, CY - 2 * wide, 4 * wide, 4 * wide); };
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.lineCap = ctx.lineJoin = "round";
    if (t >= HOLE) ctx.clearRect(0, 0, sheet.width, sheet.height);
    ctx.setTransform(scale, 0, 0, scale, left, top);

    if (t >= HOLE) {   // a second colour follows the cat, then a cat-shaped hole opens onto the page
      const big = lerp(seat.r * .8, wide, easeIn(prog(t, 4.72, 5.38))), hole = wide * easeIn(prog(t, HOLE, 5.6));
      if (big < wide) flood(P.paper);
      if (sat < wide) { color(P.star); silhouette(x, y, turn, big); color(P.sat); silhouette(x, y, turn, sat); } else flood(P.sat);
      color("#000");
      ctx.globalCompositeOperation = "destination-out";
      silhouette(x, y, turn, hole);
      ctx.globalCompositeOperation = "source-over";
      return;
    }
    flood(P.paper);
    if (w < PULL1 + .3) drawOrbits(w);
    if (t < POP) return;
    drawPetals(t);
    drawTwinkles(t);
    drawBurst(t);
    if (ending === THREAD) drawThread(t); else drawWord(t);

    const seated = ending === SEATED, settle = easeInOut(prog(t, 2.32, 2.82));
    const weight = seated ? lerp(.12, .27, settle) : .12;   // as a letter it is drawn as heavy as one
    const aux = easeOut(prog(t, 2.1, 2.25)) * (1 - prog(t, 4.55, 4.8));
    if (t < LEAVE) {   // it springs out of the ball and takes its seat
      const k = spring(prog(t, POP, 2.85)), since = max(0, t - 2.8);
      const cx = lerp(CX, seat.x, settle), cy = lerp(CY, seat.y, settle) - (seated ? 70 * sin(PI * settle) : 0), land = seated ? exp(-since * 8) * sin(since * 26) : 0;
      if (!seated) drawSwirl(t, false, cy, k);
      push(cx, cy + 8 * land, -.234 * (1 - easeOut(prog(t, POP, 2.6))));
      drawCat(lerp(SEED_R, lerp(CAT_R, seat.r, settle), k), t, aux, weight);
      pop();
      if (!seated) drawSwirl(t, true, cy, k);
      return;
    }
    // it fills with colour, dips and starts to grow
    const dip = easeOut(prog(t, LEAVE, 4.72)), solid = prog(t, LEAVE, 4.75), lean = turn - .045 * dip * (1 - prog(t, 4.72, 4.9));
    const r = lerp(seat.r * (1 - .2 * dip), wide, easeIn(prog(t, 4.72, 5.38)));
    if (!seated) drawSwirl(t, false, y, 1);
    if (solid < 1) { push(x, y, lean); drawCat(r, t, aux, weight); pop(); }
    color(P.star, solid);
    silhouette(x, y, lean, r);
    if (!seated) drawSwirl(t, true, y, 1);
    color(P.sat);
    silhouette(x, y, turn, sat);
  }

  // ---- Playing it ----
  let time = 0, before = 0, next = 0, held = false;
  // A graphics card that has never drawn these shapes needs a moment for each
  // kind of them. So before it starts, and still under the cover, the film
  // draws one picture of each part, for a second at most.
  const rehearsal = [.7, 1.65, 2.2, 2.75, 3.6, 4.05, 4.3, 4.5, 4.9], arrived = performance.now();
  function frame(now) {
    next = requestAnimationFrame(frame);
    if (held) return;
    if (rehearsal.length && now - arrived < 1000) { draw(rehearsal.shift()); return; }
    if (before) time += min(.1, (now - before) / 1000);
    before = now;
    if (time - SHIFT >= END) finish();
    else { draw(time); root.classList.remove("film-wait"); }   // from here on the canvas covers the page
  }
  function draw(at) {   // whatever goes wrong in here, the page must not stay covered
    try { render(at); } catch (e) { finish(); console.error(e); }
  }
  function redraw() { resize(); draw(time); }
  function pause() { before = 0; }   // while the tab is hidden the film waits
  function skip() {
    rehearsal.length = 0;
    if (time - SHIFT < LEAVE) time = LEAVE + SHIFT;
  }

  // A press belongs to the film while it lasts, never to what is under it.
  // Shortcuts go through untouched.
  const pageKeys = new Set([" ", "Enter", "Tab", "ArrowUp", "ArrowDown", "ArrowLeft", "ArrowRight", "PageUp", "PageDown", "Home", "End"]);
  function onKey(e) {
    if (e.ctrlKey || e.metaKey || e.altKey) return;
    if (pageKeys.has(e.key)) e.preventDefault();
    if (!e.repeat) skip();
  }
  function onWheel(e) {
    if (e.ctrlKey) return;   // zooming
    e.preventDefault();
    skip();
  }
  const listeners = [
    [window, "pointerdown", skip], [window, "wheel", onWheel], [window, "touchmove", (e) => e.preventDefault()],
    [window, "keydown", onKey], [window, "resize", redraw], [document, "visibilitychange", pause],
  ];
  function finish() {
    cancelAnimationFrame(next);
    for (const [target, type, listener] of listeners) target.removeEventListener(type, listener);
    sheet.remove();
    root.classList.remove("film", "film-wait");
    root.style.removeProperty("--film");
    root.style.removeProperty("--bar");
    delete root.dataset.look;
  }

  // The page keeps the room of its scrollbar while it cannot scroll, so that
  // nothing moves when the bar comes back.
  document.body.style.overflow = "scroll";
  root.style.setProperty("--bar", window.innerWidth - root.clientWidth + "px");
  document.body.style.overflow = "";
  document.body.append(sheet);
  for (const [target, type, listener] of listeners) target.addEventListener(type, listener, { passive: false });
  try { sessionStorage.setItem("film", "seen"); } catch (e) { /* then it plays again next time */ }
  next = requestAnimationFrame(frame);
  redraw();

  if (asked.has("film")) window.__film = (at) => {
    held = at !== undefined;
    before = 0;
    if (held) { time = at; draw(time); root.classList.remove("film-wait"); }
    return time;
  };
})();
