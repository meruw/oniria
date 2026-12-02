// A tiny playable taste of ONIRIA for the website.
//
// One endless little song, synthesized with the Web Audio API, and a chart
// written to match it: the kick drum is a log to hop, the snare is yarn to bat,
// the open hi-hat is a butterfly to swat and the start of every phrase rings a
// bell. Everything is timed against the audio clock, and key presses are
// mapped onto it through getOutputTimestamp, so what is judged is what is heard.
(function () {
  "use strict";

  const canvas = document.getElementById("toy-canvas");
  if (!canvas) return;
  const g = canvas.getContext("2d");
  const startBtn = document.getElementById("toy-start");
  const scoreEl = document.getElementById("toy-score");
  const streakEl = document.getElementById("toy-streak");
  const judgeEl = document.getElementById("toy-judge");
  const keyBtns = Array.from(document.querySelectorAll(".toy-keys .k"));
  const reduceMotion = window.matchMedia("(prefers-reduced-motion: reduce)").matches;
  // index.html?watch lets the cat play by itself, like the game's watch mode.
  const watch = new URLSearchParams(location.search).has("watch");

  let W = 960;                     // narrower on phones, so the path is not tiny
  const H = 320;
  const HOP = 0, BAT = 1, SWAT = 2, RING = 3;
  const COLORS = ["#ee9e54", "#f2728c", "#73c7f2", "#fbd65c"];
  const NAMES = ["hop", "bat", "swat", "ring"];
  const KEYS = { KeyD: HOP, KeyF: BAT, KeyJ: SWAT, KeyK: RING, ArrowLeft: HOP, ArrowDown: BAT, ArrowUp: SWAT, ArrowRight: RING };

  const BPM = 108, BEAT = 60 / BPM, BAR = 4 * BEAT;
  const LEAD_BARS = 2;             // a count-in before the first thing to answer
  const SPEED = 300;               // pixels per second along the path
  const HIT_X = 230, PATH_Y = 246;
  const WINDOWS = [0.045, 0.09, 0.135]; // purrfect, nice, ok (seconds either way)
  const JUDGE_TEXT = ["purrfect!", "nice", "ok"];
  const POINTS = [300, 200, 100];

  // ---------- The chart ----------
  // Bars are written as [beat, action] pairs; later phrases use busier bars.
  const BARS = {
    a: [[0, HOP], [1, BAT], [2, HOP], [3, BAT]],
    b: [[0, HOP], [1, BAT], [2, HOP], [2.5, HOP], [3, BAT]],
    c: [[0, HOP], [1, BAT], [1.5, SWAT], [2, HOP], [3, BAT], [3.5, SWAT]],
    d: [[0, HOP], [0.5, SWAT], [1, BAT], [2, HOP], [2.5, SWAT], [3, BAT], [3.5, BAT]],
    e: [[0, HOP], [1, BAT], [2, HOP], [3, BAT], [3.5, SWAT]],
    f: [[0, HOP], [0.75, HOP], [1, BAT], [2, HOP], [2.5, SWAT], [3, BAT]],
  };
  const PHRASES = [
    "aaaaaaba",
    "aeaeabac",
    "acaeacbe",
    "cdcbcdfe",
  ];
  function barNotes(bar) {
    // bar counts from the first charted bar
    const phrase = Math.floor(bar / 8), inPhrase = bar % 8;
    const plan = PHRASES[Math.min(phrase, PHRASES.length - 1)];
    const notes = BARS[plan[inPhrase]].map(([b, a]) => [b, a]);
    if (phrase > 0 && inPhrase === 0) notes[0][1] = RING; // a bell opens every phrase after the first
    return notes;
  }

  // ---------- Audio ----------
  let ac = null, master = null, noise = null;
  let t0 = 0;                     // audio-clock time of song beat 0
  let playing = false, paused = false, scheduledUntil = 0;

  function makeAudio() {
    const Ctx = window.AudioContext || window.webkitAudioContext;
    ac = new Ctx({ latencyHint: "interactive" });
    const comp = ac.createDynamicsCompressor();
    comp.threshold.value = -14; comp.ratio.value = 3;
    master = ac.createGain();
    master.gain.value = 0.55;
    master.connect(comp).connect(ac.destination);
    noise = ac.createBuffer(1, ac.sampleRate, ac.sampleRate);
    const d = noise.getChannelData(0);
    for (let i = 0; i < d.length; i++) d[i] = Math.random() * 2 - 1;
  }

  function env(gainNode, t, peak, attack, decay) {
    const p = gainNode.gain;
    p.setValueAtTime(0.0001, t);
    p.exponentialRampToValueAtTime(peak, t + attack);
    p.exponentialRampToValueAtTime(0.0001, t + attack + decay);
  }
  function tone(type, freq, t, peak, attack, decay, dest, freqEnd) {
    const o = ac.createOscillator(), gn = ac.createGain();
    o.type = type;
    o.frequency.setValueAtTime(freq, t);
    if (freqEnd) o.frequency.exponentialRampToValueAtTime(freqEnd, t + decay * 0.6);
    env(gn, t, peak, attack, decay);
    o.connect(gn).connect(dest || master);
    o.start(t); o.stop(t + attack + decay + 0.05);
  }
  function hiss(t, peak, decay, hp, bp) {
    const s = ac.createBufferSource(); s.buffer = noise;
    const f = ac.createBiquadFilter(); f.type = bp ? "bandpass" : "highpass"; f.frequency.value = hp;
    const gn = ac.createGain(); env(gn, t, peak, 0.002, decay);
    s.connect(f).connect(gn).connect(master);
    s.start(t, Math.random() * 0.5); s.stop(t + decay + 0.05);
  }
  const kick = (t) => tone("sine", 140, t, 0.9, 0.003, 0.32, null, 42);
  const snare = (t) => { hiss(t, 0.32, 0.2, 1800, true); tone("triangle", 200, t, 0.25, 0.002, 0.09, null, 150); };
  const hat = (t, open) => hiss(t, open ? 0.12 : 0.05, open ? 0.16 : 0.04, 8000);
  const chime = (t) => { tone("sine", 1760, t, 0.08, 0.003, 1.0); tone("sine", 2640, t, 0.04, 0.003, 0.7); };

  const midi = (m) => 440 * Math.pow(2, (m - 69) / 12);
  // F major, I V vi IV: a cozy loop.
  const CHORDS = [[53, 57, 60, 65], [48, 55, 60, 64], [50, 57, 62, 65], [46, 53, 58, 62]];
  function bar(t, b) {
    const ch = CHORDS[((b % 4) + 4) % 4];
    tone("sine", midi(ch[0] - 12), t, 0.22, 0.01, BAR * 0.45);
    tone("sine", midi(ch[0] - 12), t + 2 * BEAT, 0.18, 0.01, BAR * 0.45);
    for (let i = 1; i < 4; i++) {
      tone("triangle", midi(ch[i] + 12), t, 0.025, 0.25, BAR * 0.9);
    }
    // a little music-box line, the same every two bars
    const line = [0, 2, 1, 3, 2, 1, 0, 2];
    for (let i = 0; i < 8; i++) {
      if ((b + i) % 3 === 1) continue;
      tone("sine", midi(ch[1 + (line[i] % 3)] + 24), t + i * BEAT / 2, 0.035, 0.004, 0.35);
    }
  }

  // The drums follow the chart, so every thing on the path is a sound you hear.
  function scheduleBar(b, t) {
    bar(t, b);
    for (let i = 0; i < 8; i++) hat(t + i * BEAT / 2, false);
    const c = b - LEAD_BARS;
    if (c < 0) { kick(t); kick(t + 2 * BEAT); return; }
    for (const [beat, a] of barNotes(c)) {
      const at = t + beat * BEAT;
      if (a === HOP) kick(at);
      else if (a === BAT) snare(at);
      else if (a === SWAT) hat(at, true);
      else { kick(at); chime(at); }
    }
  }

  // Hit sounds: each action its own instrument, climbing a pentatonic scale
  // in the song's key as the streak grows, like in the game.
  const PENTA = [65, 67, 69, 72, 74, 77, 79, 81, 84, 86];
  function hitSound(a, n) {
    const t = ac.currentTime;
    const f = midi(PENTA[n % PENTA.length]);
    if (a === HOP) { tone("sine", f, t, 0.22, 0.002, 0.25); tone("sine", f * 4, t, 0.05, 0.002, 0.05); }
    else if (a === BAT) tone("sine", f * 1.5, t, 0.22, 0.004, 0.18, null, f);
    else if (a === SWAT) { tone("triangle", f * 2, t, 0.16, 0.002, 0.4); tone("sine", f * 6, t, 0.03, 0.002, 0.06); }
    else { tone("sine", f * 2, t, 0.14, 0.002, 0.9); tone("sine", f * 5.4, t, 0.04, 0.002, 0.5); }
  }

  // ---------- Clocks ----------
  // The song time being heard right now, and the song time a press at a given
  // performance.now() timestamp corresponds to.
  function heardAt(perfMs) {
    if (!ac) return 0;
    if (ac.getOutputTimestamp) {
      const ts = ac.getOutputTimestamp();
      if (ts.performanceTime > 0) return ts.contextTime + (perfMs - ts.performanceTime) / 1000 - t0;
    }
    return ac.currentTime - (ac.outputLatency || ac.baseLatency || 0) - t0;
  }
  const songNow = () => (paused ? pausedAt : heardAt(performance.now()));
  let pausedAt = 0;

  // ---------- Game state ----------
  let notes = [];                  // {t, a, state: 0 waiting, 1 hit, 2 missed, at}
  let chartedBars = 0;
  let score = 0, streak = 0, hitsInARow = 0;
  let pose = { a: -1, at: -10 };
  let judge = { text: "", at: -10, kind: 0 };
  const parts = [];

  function chartUntil(time) {
    while ((chartedBars + LEAD_BARS) * BAR < time) {
      for (const [beat, a] of barNotes(chartedBars)) {
        notes.push({ t: (chartedBars + LEAD_BARS) * BAR + beat * BEAT, a, state: 0, at: 0 });
      }
      chartedBars++;
    }
  }

  function setJudge(text, kind, now) {
    judge = { text, at: now, kind };
    judgeEl.textContent = text;
    judgeEl.style.color = kind === 0 ? "#cc6074" : kind === 3 ? "#8a6c72" : "#5c4048";
    judgeEl.classList.remove("pop"); void judgeEl.offsetWidth; judgeEl.classList.add("pop");
  }
  function updateHud() {
    scoreEl.textContent = score.toLocaleString("en");
    streakEl.textContent = streak;
  }

  function press(a, perfMs) {
    flashKey(a);
    if (!playing || paused) return;
    const now = heardAt(perfMs);
    pose = { a, at: songNow() };
    let best = null, bestErr = 1;
    for (const n of notes) {
      if (n.state !== 0 || n.a !== a) continue;
      const err = Math.abs(now - n.t);
      if (err < bestErr) { best = n; bestErr = err; }
    }
    if (!best || bestErr > WINDOWS[2]) return; // a press with nothing near costs nothing
    const grade = bestErr <= WINDOWS[0] ? 0 : bestErr <= WINDOWS[1] ? 1 : 2;
    best.state = 1; best.at = songNow();
    streak++;
    score += Math.round(POINTS[grade] * (1 + Math.min(streak, 50) / 50));
    hitSound(a, streak);
    const early = now < best.t;
    setJudge(grade === 0 ? JUDGE_TEXT[0] : JUDGE_TEXT[grade] + (early ? " · early" : " · late"), grade, songNow());
    burst(itemX(best, songNow()), itemY(a), a, grade === 0 ? 14 : 8);
    updateHud();
  }

  function flashKey(a) {
    const b = keyBtns[a];
    if (!b) return;
    b.classList.add("down");
    setTimeout(() => b.classList.remove("down"), 110);
  }

  // ---------- Particles ----------
  function burst(x, y, a, count) {
    for (let i = 0; i < count; i++) {
      const ang = Math.random() * Math.PI * 2, sp = 80 + Math.random() * 180;
      parts.push({
        x, y, vx: Math.cos(ang) * sp, vy: Math.sin(ang) * sp - 120, life: 0.7 + Math.random() * 0.4, age: 0,
        kind: Math.random() < 0.35 ? "heart" : "star", color: i % 3 === 0 ? "#ffffff" : COLORS[a], size: 5 + Math.random() * 5,
      });
    }
  }

  // ---------- Drawing ----------
  const itemX = (n, now) => HIT_X + (n.t - now) * SPEED;
  const itemY = (a) => (a === SWAT ? PATH_Y - 70 : a === RING ? PATH_Y - 92 : PATH_Y - 8);
  const ink = "#5c4048";

  function hash(i) { const s = Math.sin(i * 127.1 + 311.7) * 43758.5453; return s - Math.floor(s); }

  function drawScene(now, world) {
    // sky
    const sky = g.createLinearGradient(0, 0, 0, 200);
    sky.addColorStop(0, "#ffd3e0"); sky.addColorStop(1, "#fff2dc");
    g.fillStyle = sky; g.fillRect(0, 0, W, H);
    // sun
    g.fillStyle = "rgba(255, 236, 170, .55)"; g.beginPath(); g.arc(W - 140, 70, 46, 0, 7); g.fill();
    g.fillStyle = "#fff1b8"; g.beginPath(); g.arc(W - 140, 70, 30, 0, 7); g.fill();
    // rainbow, once a streak is going
    const rb = Math.max(0, Math.min(1, (streak - 16) / 8));
    if (rb > 0) {
      const cols = ["#f7a1b0", "#fcc79a", "#fbe7a0", "#bfe6b0", "#a8d8f2", "#c9b6ee"];
      g.lineWidth = 9;
      cols.forEach((c, i) => {
        g.strokeStyle = c; g.globalAlpha = rb * 0.75;
        g.beginPath(); g.arc(W * 0.54, 230, 190 - i * 9, Math.PI, 0); g.stroke();
      });
      g.globalAlpha = 1;
    }
    // clouds
    for (let i = 0; i < 4; i++) {
      const x = ((i * 290 - world * 0.06) % (W + 260) + W + 260) % (W + 260) - 130, y = 40 + hash(i) * 60;
      g.fillStyle = "rgba(255,255,255,.85)";
      g.beginPath(); g.ellipse(x, y, 46, 16, 0, 0, 7); g.ellipse(x + 26, y - 10, 26, 16, 0, 0, 7); g.ellipse(x - 22, y - 4, 20, 12, 0, 0, 7); g.fill();
    }
    // far low-poly hills
    hills(world * 0.15, 150, 44, ["#cfe9c4", "#c2e2b6"], 170);
    hills(world * 0.35, 178, 30, ["#b5dca4", "#a8d496"], 120);
    // ground
    g.fillStyle = "#a6d58f"; g.fillRect(0, 196, W, H - 196);
    // path
    g.fillStyle = "#f7c6cc"; g.fillRect(0, PATH_Y - 30, W, 64);
    g.fillStyle = "#fbd9dd"; g.fillRect(0, PATH_Y - 30, W, 8);
    g.fillStyle = "#e9aeb7"; g.fillRect(0, PATH_Y + 30, W, 4);
    // flowers and tufts along the path, fixed in the world
    const first = Math.floor(world / 46) - 1;
    for (let i = first; i < first + W / 46 + 3; i++) {
      const x = i * 46 - world + hash(i) * 30, top = hash(i * 3) < 0.5;
      const y = top ? PATH_Y - 38 - hash(i * 7) * 14 : PATH_Y + 46 + hash(i * 7) * 22;
      if (hash(i * 5) < 0.45) {
        const c = ["#ffffff", "#f8a2b0", "#fbd65c", "#c9b6ee"][Math.floor(hash(i * 11) * 4)];
        g.strokeStyle = "#6fa860"; g.lineWidth = 2; g.beginPath(); g.moveTo(x, y + 10); g.lineTo(x, y); g.stroke();
        g.fillStyle = c; for (let p = 0; p < 5; p++) { g.beginPath(); g.arc(x + Math.cos(p * 1.26) * 4, y + Math.sin(p * 1.26) * 4, 3.2, 0, 7); g.fill(); }
        g.fillStyle = "#f2a04e"; g.beginPath(); g.arc(x, y, 2.4, 0, 7); g.fill();
      } else {
        g.fillStyle = "#88c272";
        g.beginPath(); g.moveTo(x - 6, y + 8); g.lineTo(x - 2, y - 4); g.lineTo(x + 1, y + 8); g.lineTo(x + 4, y - 2); g.lineTo(x + 7, y + 8); g.fill();
      }
    }
  }

  function hills(offset, base, height, cols, step) {
    const first = Math.floor(offset / step) - 1;
    for (let i = first; i < first + W / step + 3; i++) {
      const x = i * step - offset, h = height * (0.6 + hash(i * 13) * 0.6);
      g.fillStyle = cols[0];
      g.beginPath(); g.moveTo(x - step * 0.7, base + 30); g.lineTo(x, base - h); g.lineTo(x + step * 0.7, base + 30); g.fill();
      g.fillStyle = cols[1];
      g.beginPath(); g.moveTo(x, base - h); g.lineTo(x + step * 0.7, base + 30); g.lineTo(x + step * 0.1, base + 30); g.fill();
    }
  }

  function drawBeatLines(now) {
    const firstBeat = Math.ceil((now - HIT_X / SPEED) / BEAT);
    for (let b = firstBeat; ; b++) {
      const x = HIT_X + (b * BEAT - now) * SPEED;
      if (x > W) break;
      g.fillStyle = b % 4 === 0 ? "rgba(255,255,255,.75)" : "rgba(255,255,255,.4)";
      g.fillRect(x - 1.5, PATH_Y - 22, 3, 48);
    }
  }

  function drawSpot(now) {
    const phase = ((now % BEAT) + BEAT) % BEAT / BEAT;
    const r = 30 + (1 - phase) * 8;
    const gr = g.createRadialGradient(HIT_X, PATH_Y, 4, HIT_X, PATH_Y, r);
    gr.addColorStop(0, "rgba(255,255,240,.95)"); gr.addColorStop(1, "rgba(255,255,240,0)");
    g.fillStyle = gr; g.beginPath(); g.ellipse(HIT_X, PATH_Y, r, r * 0.45, 0, 0, 7); g.fill();
  }

  function drawItem(n, now) {
    let x = itemX(n, now), y = itemY(n.a), alpha = 1, scale = 1, rot = 0;
    if (n.state === 1) {               // answered: pops up and away
      const k = Math.min(1, (now - n.at) / 0.4);
      x = HIT_X + 20 + k * 90; y -= Math.sin(k * Math.PI) * 60 + k * 30; alpha = 1 - k; scale = 1 + k * 0.4; rot = k * 4;
      if (n.a === RING) { x = itemX(n, now); y = itemY(n.a); rot = Math.sin(k * 18) * 0.5 * (1 - k); alpha = 1; scale = 1; }
    } else if (n.state === 2) {
      alpha = Math.max(0, 1 - (now - n.at) / 0.5) * 0.6;
    }
    if (x < -60 || x > W + 60 || alpha <= 0) return;
    g.save(); g.globalAlpha = alpha;
    // the bellflower stands on its arch
    if (n.a === RING) {
      g.strokeStyle = "#7aa85a"; g.lineWidth = 5; g.lineCap = "round";
      g.beginPath(); g.moveTo(x - 30, PATH_Y + 24); g.quadraticCurveTo(x - 28, PATH_Y - 128, x, PATH_Y - 130); g.quadraticCurveTo(x + 28, PATH_Y - 128, x + 30, PATH_Y + 24); g.stroke();
      g.strokeStyle = "#5e8c44"; g.lineWidth = 2; g.beginPath(); g.moveTo(x, PATH_Y - 128); g.lineTo(x, PATH_Y - 112); g.stroke();
    }
    g.translate(x, y); g.rotate(rot); g.scale(scale, scale);
    g.lineWidth = 2.5; g.strokeStyle = ink; g.lineJoin = "round";
    if (n.a === HOP) {
      g.fillStyle = "#c8794a"; roundRect(-26, -12, 46, 24, 6); g.fill(); g.stroke();
      g.fillStyle = "#f2c08a"; g.beginPath(); g.ellipse(20, 0, 7, 12, 0, 0, 7); g.fill(); g.stroke();
      g.strokeStyle = "#9a5634"; g.lineWidth = 2; g.beginPath(); g.moveTo(-18, -4); g.lineTo(0, -4); g.moveTo(-10, 5); g.lineTo(10, 5); g.stroke();
    } else if (n.a === BAT) {
      const spin = n.state === 0 ? now * 3 : 0;
      g.fillStyle = "#f2728c"; g.beginPath(); g.arc(0, -4, 17, 0, 7); g.fill(); g.stroke();
      g.save(); g.rotate(spin); g.strokeStyle = "#ffd0da"; g.lineWidth = 2;
      g.beginPath(); g.arc(0, -4, 11, 0.3, 2.6); g.moveTo(-14, -8); g.quadraticCurveTo(0, 0, 14, -10); g.moveTo(-6, -18); g.quadraticCurveTo(-2, -4, 4, 10); g.stroke(); g.restore();
    } else if (n.a === SWAT) {
      const flap = Math.abs(Math.sin(now * 14 + n.t)) * 0.8 + 0.2;
      g.fillStyle = "#73c7f2";
      g.save(); g.scale(flap, 1);
      g.beginPath(); g.ellipse(-11, -8, 12, 10, -0.5, 0, 7); g.ellipse(11, -8, 12, 10, 0.5, 0, 7); g.fill(); g.stroke();
      g.fillStyle = "#b6e2fa"; g.beginPath(); g.ellipse(-8, 8, 8, 7, 0.4, 0, 7); g.ellipse(8, 8, 8, 7, -0.4, 0, 7); g.fill(); g.stroke();
      g.restore();
      g.fillStyle = ink; g.beginPath(); g.ellipse(0, 0, 3, 11, 0, 0, 7); g.fill();
    } else {
      g.fillStyle = "#fbd65c";
      g.beginPath(); g.moveTo(-14, 12); g.quadraticCurveTo(-14, -16, 0, -16); g.quadraticCurveTo(14, -16, 14, 12); g.closePath(); g.fill(); g.stroke();
      g.fillStyle = "#e0a83a"; g.beginPath(); g.arc(0, 15, 4, 0, 7); g.fill(); g.stroke();
    }
    g.restore();
  }

  function roundRect(x, y, w, h, r) {
    g.beginPath(); g.moveTo(x + r, y); g.arcTo(x + w, y, x + w, y + h, r); g.arcTo(x + w, y + h, x, y + h, r); g.arcTo(x, y + h, x, y, r); g.arcTo(x, y, x + w, y, r); g.closePath();
  }

  function drawCat(now) {
    const k = (now - pose.at) / 0.3;           // 0..1 while an action plays
    const act = k >= 0 && k < 1 ? pose.a : -1;
    const beatPhase = ((now % BEAT) + BEAT) % BEAT / BEAT;
    const step = playing && !paused ? Math.sin(beatPhase * Math.PI * 2) : 0;
    let jump = 0, squash = 1, pawX = 0, pawY = 0, tilt = 0;
    if (act === HOP) { jump = Math.sin(k * Math.PI) * 46; squash = 1 + Math.sin(k * Math.PI) * 0.08; }
    if (act === BAT) { pawX = Math.sin(k * Math.PI) * 26; pawY = -Math.sin(k * Math.PI) * 6; }
    if (act === SWAT) { pawX = Math.sin(k * Math.PI) * 14; pawY = -Math.sin(k * Math.PI) * 48; tilt = -Math.sin(k * Math.PI) * 0.12; }
    if (act === RING) { tilt = Math.sin(k * Math.PI * 3) * 0.12; pawY = -Math.sin(k * Math.PI) * 30; pawX = Math.sin(k * Math.PI) * 6; }
    if (!playing) jump = 0;
    const bob = Math.abs(step) * 3;
    const cx = HIT_X - 54, cy = PATH_Y + 4 - jump - bob;

    // shadow
    g.fillStyle = "rgba(92,64,72,.18)";
    g.beginPath(); g.ellipse(HIT_X - 50, PATH_Y + 10, 40 - jump * 0.3, 7, 0, 0, 7); g.fill();

    g.save(); g.translate(cx, cy); g.scale(1 / squash, squash); g.translate(-cx, -cy);
    g.lineWidth = 2.5; g.strokeStyle = ink; g.lineJoin = "round"; g.lineCap = "round";
    // tail
    const sway = Math.sin(now * 3) * 8;
    g.strokeStyle = ink; g.lineWidth = 11;
    g.beginPath(); g.moveTo(cx - 28, cy - 26); g.quadraticCurveTo(cx - 52, cy - 40, cx - 46 + sway, cy - 70); g.stroke();
    g.strokeStyle = "#f2a04e"; g.lineWidth = 6.5; g.stroke();
    g.lineWidth = 2.5; g.strokeStyle = ink;
    // legs
    const legs = [[-20, step], [-8, -step], [12, -step], [24, step]];
    for (const [lx, s] of legs) {
      g.fillStyle = "#f2a04e";
      roundRect(cx + lx - 5 + s * 3, cy - 14 - Math.max(0, s) * 4, 10, 16, 5); g.fill(); g.stroke();
    }
    // body
    g.fillStyle = "#f2a04e"; g.beginPath(); g.ellipse(cx, cy - 26, 34, 20, 0, 0, 7); g.fill(); g.stroke();
    g.fillStyle = "#fff3e0"; g.beginPath(); g.ellipse(cx + 12, cy - 18, 16, 10, 0, 0, 7); g.fill();
    g.strokeStyle = "#d98436"; g.lineWidth = 3;
    g.beginPath(); g.moveTo(cx - 14, cy - 44); g.lineTo(cx - 10, cy - 34); g.moveTo(cx - 2, cy - 46); g.lineTo(cx, cy - 36); g.stroke();
    g.strokeStyle = ink; g.lineWidth = 2.5;
    // the paw that acts
    if (pawX || pawY) {
      const px = cx + 30 + pawX, py = cy - 12 + pawY;
      g.fillStyle = "#f2a04e"; g.beginPath(); g.moveTo(cx + 22, cy - 22); g.lineTo(px, py); g.lineWidth = 10; g.stroke();
      g.strokeStyle = "#f2a04e"; g.lineWidth = 6; g.stroke();
      g.strokeStyle = ink; g.lineWidth = 2.5; g.fillStyle = "#fff3e0"; g.beginPath(); g.arc(px, py, 6.5, 0, 7); g.fill(); g.stroke();
      if (act === BAT || act === SWAT) {           // a bright arc behind the swipe
        g.strokeStyle = COLORS[act]; g.globalAlpha = 1 - k; g.lineWidth = 6;
        g.beginPath(); act === BAT ? g.arc(cx + 30, cy - 18, 34, -1.1, 0.9) : g.arc(cx + 30, cy - 30, 40, -2.2, -0.2); g.stroke();
        g.globalAlpha = 1; g.lineWidth = 2.5; g.strokeStyle = ink;
      }
    }
    // head
    g.save(); g.translate(cx + 32, cy - 54); g.rotate(tilt);
    g.fillStyle = "#f2a04e";
    g.beginPath(); g.moveTo(-22, -6); g.lineTo(-18, -34); g.lineTo(-2, -18); g.closePath(); g.fill(); g.stroke();
    g.beginPath(); g.moveTo(22, -6); g.lineTo(18, -34); g.lineTo(2, -18); g.closePath(); g.fill(); g.stroke();
    g.fillStyle = "#f8a2b0";
    g.beginPath(); g.moveTo(-17, -12); g.lineTo(-16, -26); g.lineTo(-8, -18); g.fill();
    g.beginPath(); g.moveTo(17, -12); g.lineTo(16, -26); g.lineTo(8, -18); g.fill();
    g.fillStyle = "#f2a04e"; g.beginPath(); g.ellipse(0, 0, 27, 23, 0, 0, 7); g.fill(); g.stroke();
    g.fillStyle = "#fff3e0"; g.beginPath(); g.ellipse(4, 10, 15, 10, 0, 0, 7); g.fill();
    // eyes: closed happy arcs on a purrfect, round otherwise
    const happy = judge.kind === 0 && now - judge.at < 0.35;
    if (happy) {
      g.beginPath(); g.arc(-7, 0, 5, Math.PI * 1.1, Math.PI * 1.9); g.moveTo(17, 0); g.arc(13, 0, 5, Math.PI * 1.1, Math.PI * 1.9); g.lineWidth = 3; g.stroke(); g.lineWidth = 2.5;
    } else {
      g.fillStyle = "#3a2e36";
      g.beginPath(); g.ellipse(-7, -1, 5, 6.5, 0, 0, 7); g.ellipse(13, -1, 5, 6.5, 0, 0, 7); g.fill();
      g.fillStyle = "#fff"; g.beginPath(); g.arc(-5.5, -3.5, 2, 0, 7); g.arc(14.5, -3.5, 2, 0, 7); g.fill();
    }
    g.fillStyle = "rgba(248,162,176,.85)"; g.beginPath(); g.ellipse(-16, 8, 5, 3, 0, 0, 7); g.ellipse(22, 8, 5, 3, 0, 0, 7); g.fill();
    g.fillStyle = "#e57d8f"; g.beginPath(); g.moveTo(1, 6); g.lineTo(6, 6); g.lineTo(3.5, 9); g.fill();
    g.beginPath(); g.moveTo(-1, 12); g.quadraticCurveTo(1.5, 14, 3.5, 11); g.quadraticCurveTo(5.5, 14, 8, 12); g.lineWidth = 1.8; g.stroke();
    g.restore();
    g.restore();
  }

  function drawParticles(dt) {
    for (let i = parts.length - 1; i >= 0; i--) {
      const p = parts[i];
      p.age += dt; if (p.age >= p.life) { parts.splice(i, 1); continue; }
      p.x += p.vx * dt; p.y += p.vy * dt; p.vy += 420 * dt;
      g.globalAlpha = 1 - p.age / p.life; g.fillStyle = p.color; g.strokeStyle = ink; g.lineWidth = 1.2;
      const s = p.size;
      g.beginPath();
      if (p.kind === "star") {
        for (let j = 0; j < 10; j++) { const r = j % 2 ? s * 0.45 : s, an = j * Math.PI / 5 - Math.PI / 2; g.lineTo(p.x + Math.cos(an) * r, p.y + Math.sin(an) * r); }
      } else {
        g.moveTo(p.x, p.y + s * 0.8); g.bezierCurveTo(p.x - s * 1.4, p.y - s * 0.2, p.x - s * 0.5, p.y - s * 1.2, p.x, p.y - s * 0.4);
        g.bezierCurveTo(p.x + s * 0.5, p.y - s * 1.2, p.x + s * 1.4, p.y - s * 0.2, p.x, p.y + s * 0.8);
      }
      g.closePath(); g.fill(); g.stroke();
    }
    g.globalAlpha = 1;
  }

  // ---------- Loop ----------
  let lastFrame = performance.now(), idleWorld = 0;
  function frame(nowMs) {
    const dt = Math.min(0.05, (nowMs - lastFrame) / 1000); lastFrame = nowMs;
    const now = playing ? songNow() : nowMs / 1000;
    if (playing && !paused) {
      // keep the audio scheduled a little ahead
      while (scheduledUntil < ac.currentTime - t0 + 0.25) {
        const b = Math.round(scheduledUntil / BAR);
        scheduleBar(b, t0 + b * BAR);
        scheduledUntil += BAR;
      }
      chartUntil(now + W / SPEED + BAR);
      if (watch) for (const n of notes) if (n.state === 0 && now >= n.t) press(n.a, performance.now());
      for (const n of notes) {
        if (n.state === 0 && now - n.t > WINDOWS[2]) {
          n.state = 2; n.at = now;
          if (streak > 0 || judge.kind !== 3) setJudge("oops", 3, now);
          streak = 0; updateHud();
        }
      }
      notes = notes.filter((n) => itemX(n, now) > -80 || (n.state === 1 && now - n.at < 0.5));
    } else if (!playing) {
      idleWorld += dt * 40;
    }
    const world = playing ? now * SPEED : idleWorld;

    const shake = !reduceMotion && judge.kind === 0 && now - judge.at < 0.12 ? (1 - (now - judge.at) / 0.12) * 3 : 0;
    g.save();
    g.translate((Math.random() - 0.5) * shake, (Math.random() - 0.5) * shake);
    drawScene(now, world);
    if (playing) { drawBeatLines(now); drawSpot(now); }
    const visible = playing ? notes.slice().sort((p, q) => q.t - p.t) : [];
    for (const n of visible) if (n.a === RING) drawItem(n, now);
    drawCat(now);
    for (const n of visible) if (n.a !== RING) drawItem(n, now);
    drawParticles(dt);
    g.restore();
    requestAnimationFrame(frame);
  }

  function fit() {
    W = canvas.parentElement.clientWidth < 600 ? 600 : 960;
    canvas.style.aspectRatio = W + " / " + H;
    const dpr = Math.min(2, window.devicePixelRatio || 1);
    canvas.width = W * dpr; canvas.height = H * dpr;
    g.setTransform(dpr, 0, 0, dpr, 0, 0);
  }

  // ---------- Start, pause, resume ----------
  function start() {
    if (!ac) makeAudio();
    if (!playing) {
      playing = true; paused = false;
      notes = []; chartedBars = 0; score = 0; streak = 0; updateHud();
      t0 = ac.currentTime + 0.15; scheduledUntil = 0;
    }
    if (paused) { paused = false; }
    ac.resume();
    startBtn.hidden = true;
    judgeEl.textContent = "";
  }
  function pause() {
    if (!playing || paused) return;
    pausedAt = songNow(); paused = true;
    ac.suspend();
    startBtn.hidden = false;
    startBtn.innerHTML = '<span class="paw" aria-hidden="true"></span>Keep walking';
  }

  startBtn.addEventListener("click", start);
  keyBtns.forEach((b) => b.addEventListener("pointerdown", (e) => {
    e.preventDefault();
    if (!playing || paused) start();
    press(+b.dataset.lane, e.timeStamp);
  }));
  window.addEventListener("keydown", (e) => {
    if (!(e.code in KEYS) || e.repeat || e.ctrlKey || e.metaKey || e.altKey) return;
    if (!playing || paused) return;           // the page's own keys work until the toy is started
    e.preventDefault();
    press(KEYS[e.code], e.timeStamp);
  });
  window.addEventListener("keydown", (e) => { if (e.code === "Escape") pause(); });
  document.addEventListener("visibilitychange", () => { if (document.hidden) pause(); });
  if ("IntersectionObserver" in window) {
    new IntersectionObserver((entries) => {
      for (const en of entries) if (!en.isIntersecting) pause();
    }, { threshold: 0.25 }).observe(canvas);
  }

  window.addEventListener("resize", fit);
  fit();
  requestAnimationFrame(frame);
})();
