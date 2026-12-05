// Runs the browser build of ONIRIA (play/oniria.js and play/oniria.wasm,
// built by build_web.sh) in the "Play it in the browser" section. Nothing is
// downloaded until the player presses Start.
//
// The game listens to the whole window for keys, so the page decides when it
// gets them: after a click on the game, until a click elsewhere, the page
// being hidden or the game being scrolled out of view. Losing the keyboard
// pauses the game.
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
  const idleHint = hint.textContent;

  let ready = false;
  let active = false;

  function setActive(on) {
    if (!ready || on === active) return;
    active = on;
    root.classList.toggle("active", on);
    window.Module._WebSetActive(on ? 1 : 0);
    hint.textContent = on ? "The game has your keyboard now. Click anywhere outside it to get it back."
                          : "Paused. Click the game to keep going.";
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
      locateFile: (file) => "play/" + file,
      print: () => {},
      printErr: (text) => console.warn(text),
      onRuntimeInitialized() {
        ready = true;
        status.hidden = true;
        root.classList.add("running");
        full.hidden = false;
        hint.textContent = idleHint;
        setActive(true);
        canvas.focus({ preventScroll: true });
      },
    };
    const script = document.createElement("script");
    script.src = "play/oniria.js";
    script.onerror = () => { status.textContent = "Sorry, the game didn't load. Try reloading the page."; };
    document.body.appendChild(script);
  });
})();
