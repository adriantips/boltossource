// BoltOS in a browser tab. boltos.wasm is the real desktop kernel; this file
// is its machine: a screen, a PS/2 keyboard, a mouse, a clock and a speaker.
// Every hlt in the kernel unwinds to here (Asyncify) and rewinds next frame.
(function () {
  "use strict";
  const WASM = new URL("boltos.wasm", document.currentScript.src).href;

  const canvas = document.getElementById("screen");
  const status = document.getElementById("status");
  const q = new URLSearchParams(location.search);
  const big = q.get("res") === "1080" || (!q.get("res") && innerWidth >= 2200 && innerHeight >= 1300);
  const W = big ? 1920 : 1280, H = big ? 1080 : 720;
  canvas.width = W; canvas.height = H;
  const ctx = canvas.getContext("2d", { alpha: false });
  const img = ctx.createImageData(W, H);
  const out = new Uint32Array(img.data.buffer);

  let ex, mem, fb = 0, area = 0, areaSize = 0, sp0 = 0;
  let mode = 0;                     // 0 normal, 1 unwinding, 2 rewinding
  let entry = null, pending = false, halted = false;

  class Bail extends Error {}
  class Halt extends Error {}

  function u32() { return new Uint32Array(mem.buffer); }

  // --- the speaker: pcspk_tone() as a square wave ---------------------------
  let audio = null, osc = null;
  function tone(hz) {
    try {
      if (!audio) audio = new (window.AudioContext || window.webkitAudioContext)();
      if (osc) { osc.stop(); osc = null; }
      if (!hz) return;
      const g = audio.createGain(); g.gain.value = 0.05;
      osc = audio.createOscillator(); osc.type = "square"; osc.frequency.value = hz;
      osc.connect(g).connect(audio.destination); osc.start();
    } catch (e) { /* no sound is fine */ }
  }

  // --- serial port: kernel log lines land in devtools ----------------------
  let line = "";
  function putc(c) {
    if (c === 10) { console.log("[boltos] " + line); line = ""; }
    else if (c !== 13) line += String.fromCharCode(c);
  }

  const env = {
    wasm_idle() {
      if (mode === 2) { ex.asyncify_stop_rewind(); mode = 0; return; }
      const v = u32();
      v[area >> 2] = area + 8;
      v[(area >> 2) + 1] = area + 8 + areaSize;
      ex.asyncify_start_unwind(area);
      mode = 1;
    },
    wasm_halt() { throw new Halt(); },
    wasm_bail() { throw new Bail(); },
    wasm_now: () => performance.now(),
    // like a PC clock: local time, which is what the desktop shows
    wasm_epoch: () => Date.now() - new Date().getTimezoneOffset() * 60000,
    wasm_random(p, n) {
      const b = new Uint8Array(mem.buffer, p, n);
      for (let i = 0; i < n; i += 65536) crypto.getRandomValues(b.subarray(i, Math.min(n, i + 65536)));
    },
    wasm_putc: putc,
    wasm_power(what) {
      halted = true;
      if (what === 1) { setTimeout(() => location.reload(), 300); return; }
      ctx.fillStyle = "#000"; ctx.fillRect(0, 0, W, H);
      ctx.fillStyle = "#9aa"; ctx.font = "20px sans-serif"; ctx.textAlign = "center";
      ctx.fillText("BoltOS has shut down. Reload the page to boot it again.", W / 2, H / 2);
    },
    wasm_tone: tone,
  };

  // --- the screen: x8r8g8b8 in wasm memory -> RGBA on the canvas -------------
  let shown = -1;
  function present() {
    const gen = ex.wasm_fb_gen();
    if (gen === shown) return;     // nothing drawn since last time
    shown = gen;
    if (!fb) fb = ex.wasm_fb();
    const src = new Uint32Array(mem.buffer, fb, W * H);
    for (let i = 0; i < src.length; i++) {
      const p = src[i];
      out[i] = 0xFF000000 | ((p & 0xFF) << 16) | (p & 0xFF00) | ((p >>> 16) & 0xFF);
    }
    ctx.putImageData(img, 0, 0);
  }

  // --- running it --------------------------------------------------------------
  // `entry` is what we call; `fresh` says whether to start it or rewind into
  // the stack Asyncify saved when the kernel last went idle.
  let fresh = true, timer = 0, raf = 0;

  const stats = window.boltos = { runs: 0, ms: 0, presentMs: 0 };
  function run() {
    pending = false;
    if (halted) return;
    const t0 = performance.now();
    stats.runs++;
    if (!fresh) { ex.asyncify_start_rewind(area); mode = 2; }
    fresh = false;
    try {
      entry();
    } catch (e) {
      mode = 0;
      if (e instanceof Halt) { halted = true; present(); return; }
      if (e instanceof Bail) {
        // an app hit a fatal error: the real kernel longjmps, we restart the loop
        ex.__stack_pointer.value = sp0;
        entry = () => ex.wasm_resume();
        fresh = true;
        wake(true);
        return;
      }
      halted = true;
      status.textContent = "BoltOS crashed: " + e.message + " (reload to boot it again)";
      status.hidden = false;
      throw e;
    }
    if (mode === 1) {
      ex.asyncify_stop_unwind();
      mode = 0;
      const t1 = performance.now();
      present();
      stats.presentMs += performance.now() - t1;
      stats.ms += performance.now() - t0;
      wake(false);
    } else {
      halted = true;             // the kernel returned; nothing left to run
    }
  }

  // next frame, or right away when a key or click is waiting
  function wake(soon) {
    if (halted || mode !== 0) return;
    if (pending && !soon) return;
    if (pending) { cancelAnimationFrame(raf); clearTimeout(timer); }
    pending = true;
    if (soon) timer = setTimeout(run, 0);
    else raf = requestAnimationFrame(run);
  }

  // --- keyboard: KeyboardEvent.code -> PS/2 set 1 ----------------------------
  const SC = {
    Escape: 1, Digit1: 2, Digit2: 3, Digit3: 4, Digit4: 5, Digit5: 6, Digit6: 7, Digit7: 8,
    Digit8: 9, Digit9: 10, Digit0: 11, Minus: 12, Equal: 13, Backspace: 14, Tab: 15,
    KeyQ: 16, KeyW: 17, KeyE: 18, KeyR: 19, KeyT: 20, KeyY: 21, KeyU: 22, KeyI: 23, KeyO: 24,
    KeyP: 25, BracketLeft: 26, BracketRight: 27, Enter: 28, ControlLeft: 29, KeyA: 30,
    KeyS: 31, KeyD: 32, KeyF: 33, KeyG: 34, KeyH: 35, KeyJ: 36, KeyK: 37, KeyL: 38,
    Semicolon: 39, Quote: 40, Backquote: 41, ShiftLeft: 42, Backslash: 43, KeyZ: 44,
    KeyX: 45, KeyC: 46, KeyV: 47, KeyB: 48, KeyN: 49, KeyM: 50, Comma: 51, Period: 52,
    Slash: 53, ShiftRight: 54, NumpadMultiply: 55, AltLeft: 56, Space: 57, CapsLock: 58,
    F1: 59, F2: 60, F3: 61, F4: 62, F5: 63, F6: 64, F7: 65, F8: 66, F9: 67, F10: 68,
    NumLock: 69, ScrollLock: 70, Numpad7: 71, Numpad8: 72, Numpad9: 73, NumpadSubtract: 74,
    Numpad4: 75, Numpad5: 76, Numpad6: 77, NumpadAdd: 78, Numpad1: 79, Numpad2: 80,
    Numpad3: 81, Numpad0: 82, NumpadDecimal: 83, IntlBackslash: 86, F11: 87, F12: 88,
  };
  const EXT = {
    NumpadEnter: 28, ControlRight: 29, NumpadDivide: 53, AltRight: 56, Home: 71, ArrowUp: 72,
    PageUp: 73, ArrowLeft: 75, ArrowRight: 77, End: 79, ArrowDown: 80, PageDown: 81,
    Insert: 82, Delete: 83, MetaLeft: 91, MetaRight: 92, ContextMenu: 93,
  };
  // When a key event has no code (on-screen keyboards, remote desktops,
  // automation), work back from the character on a US layout and tap it.
  const CHARS = {};
  const pairs = [["Backquote", "`~"], ["Minus", "-_"], ["Equal", "=+"], ["BracketLeft", "[{"],
    ["BracketRight", "]}"], ["Backslash", "\\|"], ["Semicolon", ";:"], ["Quote", "'\""],
    ["Comma", ",<"], ["Period", ".>"], ["Slash", "/?"], ["Space", "  "]];
  "1234567890".split("").forEach((c, i) => pairs.push(["Digit" + c, c + "!@#$%^&*()"[i]]));
  "abcdefghijklmnopqrstuvwxyz".split("").forEach((c) => pairs.push(["Key" + c.toUpperCase(), c + c.toUpperCase()]));
  for (const [code, cc] of pairs) { CHARS[cc[0]] = [SC[code], 0]; if (cc[1] !== cc[0]) CHARS[cc[1]] = [SC[code], 1]; }
  const NAMED = { Shift: "ShiftLeft", Control: "ControlLeft", Alt: "AltLeft", Meta: "MetaLeft" };

  const down = new Set();
  function send(sc, ext, press) { ex.wasm_key(press ? sc : sc | 0x80, ext); }
  function key(e, press) {
    if (!ex || halted) return;
    let code = e.code || NAMED[e.key] || ((SC[e.key] || EXT[e.key]) ? e.key : "");
    let sc = SC[code], ext = 0;
    if (sc === undefined && EXT[code] !== undefined) { sc = EXT[code]; ext = 1; }
    if (sc === undefined) {
      const c = CHARS[e.key];
      if (!c) return;
      e.preventDefault();
      if (!press) return;
      const shift = c[1] && !down.has("ShiftLeft") && !down.has("ShiftRight");
      if (shift) send(42, 0, true);
      send(c[0], 0, true); send(c[0], 0, false);
      if (shift) send(42, 0, false);
      wake(true);
      return;
    }
    e.preventDefault();
    if (press) down.add(code); else down.delete(code);
    send(sc, ext, press);
    wake(true);
  }
  canvas.addEventListener("keydown", (e) => key(e, true));
  canvas.addEventListener("keyup", (e) => key(e, false));
  canvas.addEventListener("blur", () => {      // let go of whatever was held
    for (const c of down) key({ code: c, preventDefault() {} }, false);
  });

  // --- mouse: absolute, like a USB tablet ------------------------------------
  let buttons = 0;
  function pointer(e, wheel) {
    if (!ex || halted) return;
    const r = canvas.getBoundingClientRect();
    const x = Math.round((e.clientX - r.left) * W / r.width);
    const y = Math.round((e.clientY - r.top) * H / r.height);
    if (e.buttons !== undefined) buttons = e.buttons & 7;
    // the browser's middle and right are swapped against PS/2's bits
    const b = (buttons & 1) | ((buttons & 2) ? 2 : 0) | ((buttons & 4) ? 4 : 0);
    ex.wasm_mouse(x, y, b, wheel);
    wake(true);
  }
  canvas.addEventListener("mousemove", (e) => pointer(e, 0));
  canvas.addEventListener("mousedown", (e) => { canvas.focus(); e.preventDefault(); pointer(e, 0); });
  canvas.addEventListener("mouseup", (e) => pointer(e, 0));
  canvas.addEventListener("contextmenu", (e) => e.preventDefault());
  canvas.addEventListener("wheel", (e) => {
    e.preventDefault();
    pointer(e, e.deltaY > 0 ? 1 : e.deltaY < 0 ? -1 : 0);
  }, { passive: false });

  // --- boot --------------------------------------------------------------------
  async function boot() {
    status.textContent = "Loading BoltOS…";
    let inst;
    try {
      ({ instance: inst } = await WebAssembly.instantiateStreaming(fetch(WASM), { env }));
    } catch (e) {
      const buf = await (await fetch(WASM)).arrayBuffer();
      ({ instance: inst } = await WebAssembly.instantiate(buf, { env }));
    }
    ex = inst.exports;
    mem = ex.memory;
    area = ex.wasm_async();
    areaSize = ex.wasm_async_size();
    sp0 = ex.__stack_pointer.value;
    status.hidden = true;
    canvas.focus();
    entry = () => ex.wasm_main(W, H);
    run();
  }
  boot().catch((e) => { status.hidden = false; status.textContent = "Could not start BoltOS: " + e.message; });
})();
