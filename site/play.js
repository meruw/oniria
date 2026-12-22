// Runs the browser build of ONIRIA (play/oniria.js and play/oniria.wasm,
// built by build_web.sh) in the "Play it in the browser" section. Nothing is
// downloaded until the player presses Start.
//
// The game listens to the whole window for keys, so the page decides when it
// gets them: after a click on the game, until a click elsewhere, the page
// being hidden or the game being scrolled out of view. Losing the keyboard
// pauses the game.
//
// Your own songs, chosen or dropped, are read here and copied into the game's
// in-memory file system. Nothing is uploaded anywhere.
(() => {
  "use strict";
  const root = document.getElementById("game");
  if (!root) return;
  const screen = document.getElementById("game-screen");
  const canvas = document.getElementById("canvas");
  const start = document.getElementById("game-start");
  const status = document.getElementById("game-status");
  const hint = document.getElementById("game-hint");
  const full = document.getElementById("game-full");
  const own = document.getElementById("game-own");
  const picker = document.getElementById("game-files");
  const idleHint = hint.textContent;
  const activeHint = "The game has your keyboard now. Click anywhere outside it to get it back.";

  let ready = false;
  let active = false;

  function setActive(on) {
    if (!ready || on === active) return;
    active = on;
    root.classList.toggle("active", on);
    window.Module._WebSetActive(on ? 1 : 0);
    hint.textContent = on ? activeHint : "Paused. Click the game to keep going.";
  }

  // Keys reach the game only while it is active. Keys that would scroll the
  // page are kept from doing so while it is.
  const scrollKeys = new Set(["ArrowUp", "ArrowDown", "ArrowLeft", "ArrowRight", "Space", "PageUp", "PageDown", "Home", "End"]);
  function gate(e) {
    if (!ready) return;
    if (!active) { e.stopImmediatePropagation(); return; }
    if (scrollKeys.has(e.code)) e.preventDefault();
  }
  window.addEventListener("keydown", gate, true);
  window.addEventListener("keyup", gate, true);

  canvas.addEventListener("pointerdown", () => { setActive(true); canvas.focus({ preventScroll: true }); });
  document.addEventListener("pointerdown", (e) => { if (!root.contains(e.target)) setActive(false); });
  document.addEventListener("visibilitychange", () => { if (document.hidden) setActive(false); });
  new IntersectionObserver((entries) => {
    for (const entry of entries) if (!entry.isIntersecting) setActive(false);
  }, { threshold: 0.25 }).observe(screen);

  full.addEventListener("click", () => {
    if (screen.requestFullscreen) screen.requestFullscreen().then(() => { setActive(true); canvas.focus(); }).catch(() => {});
  });

  // ---- Your own songs ----
  const formats = /\.(mp3|ogg|wav|flac|qoa)$/i;
  const maxBytes = 200 * 1024 * 1024;
  let waiting = [];   // chosen before the game had loaded

  function backToGame() {
    if (!ready) return;
    setActive(true);
    canvas.focus({ preventScroll: true });
  }

  // Where a song goes in the game's file system. The game names it after the
  // file, so only a different file with the same name gets a number.
  function pathFor(name, size) {
    const { FS } = window.Module;
    const clean = name.replace(/[\/\\\u0000-\u001f]/g, "_");
    const dot = clean.lastIndexOf(".");
    for (let n = 1; ; n++) {
      const path = "/songs/" + (n === 1 ? clean : `${clean.slice(0, dot)} (${n})${clean.slice(dot)}`);
      const there = FS.analyzePath(path);
      if (!there.exists) return { path, known: false };
      if (FS.stat(path).size === size) return { path, known: true };
    }
  }

  async function addSongs(files) {
    const songs = files.filter((f) => formats.test(f.name) && f.size <= maxBytes);
    if (!songs.length) {
      hint.textContent = files.some((f) => formats.test(f.name)) ? "That file is too big for the browser. The limit is 200 MB."
                                                                 : "The game can't read that kind of file. Try MP3, OGG, WAV or FLAC.";
      return;
    }
    if (!ready) {
      waiting = waiting.concat(songs);
      if (!start.hidden) start.click();
      return;
    }
    const { FS } = window.Module;
    const paths = [];
    for (const file of songs) {
      try {
        const bytes = new Uint8Array(await file.arrayBuffer());
        if (!FS.analyzePath("/songs").exists) FS.mkdir("/songs");
        const { path, known } = pathFor(file.name, bytes.length);
        if (!known) FS.writeFile(path, bytes, { canOwn: true });
        paths.push(path);
      } catch (e) {
        console.warn("Could not read " + file.name, e);
      }
    }
    if (!paths.length) { hint.textContent = "Sorry, that file couldn't be read."; return; }
    window.Module.ccall("WebAddSongs", null, ["string"], [paths.join("\n")]);
    backToGame();
    hint.textContent = activeHint;   // in place of an earlier "can't read that"
  }

  function pickSongs() { picker.value = ""; picker.click(); }
  own.addEventListener("click", pickSongs);
  picker.addEventListener("change", () => addSongs([...picker.files]));
  picker.addEventListener("cancel", backToGame);

  // Files can be dropped anywhere on the game. They are taken here, before the
  // game's own handler for them, so they are read the same way.
  root.addEventListener("dragover", (e) => { e.preventDefault(); root.classList.add("dropping"); }, true);
  root.addEventListener("dragleave", (e) => { if (!root.contains(e.relatedTarget)) root.classList.remove("dropping"); });
  root.addEventListener("drop", (e) => {
    e.preventDefault();
    e.stopPropagation();
    root.classList.remove("dropping");
    if (e.dataTransfer.files.length) addSongs([...e.dataTransfer.files]);
  }, true);

  // Lane buttons for touch screens.
  for (const button of root.querySelectorAll(".k")) {
    const lane = Number(button.dataset.lane);
    const press = (down) => (e) => {
      e.preventDefault();
      if (!ready) return;
      setActive(true);
      button.classList.toggle("down", down);
      window.Module._WebLane(lane, down ? 1 : 0);
    };
    button.addEventListener("pointerdown", press(true));
    button.addEventListener("pointerup", press(false));
    button.addEventListener("pointercancel", press(false));
    button.addEventListener("pointerleave", press(false));
  }

  start.addEventListener("click", () => {
    start.hidden = true;
    status.hidden = false;
    status.textContent = "Loading…";
    window.Module = {
      canvas,
      pickSongs,   // the game's own "+ Add a song" calls this
      locateFile: (file) => "play/" + file,
      print: () => {},
      printErr: (text) => console.warn(text),
      onRuntimeInitialized() {
        ready = true;
        status.hidden = true;
        root.classList.add("running");
        full.hidden = false;
        hint.textContent = idleHint;
        backToGame();
        if (waiting.length) addSongs(waiting.splice(0));
      },
    };
    const script = document.createElement("script");
    script.src = "play/oniria.js";
    script.onerror = () => { status.textContent = "Sorry, the game didn't load. Try reloading the page."; };
    document.body.appendChild(script);
  });
})();
