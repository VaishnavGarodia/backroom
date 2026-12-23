// Sound effects for the table. Every sound is made in the browser as it is
// needed (short bursts of filtered noise and a few tones), so there are no
// audio files to load. Nothing plays until the player has clicked or pressed
// a key once: browsers do not allow sound before that.

const sound = (() => {
  let ctx = null, master = null, noise = null;
  let on = true;
  try { on = localStorage.getItem("sound") !== "off"; } catch (e) { /* no storage: sound stays on */ }

  function ready() {
    if (!on) return false;
    if (!ctx) {
      const Ctx = window.AudioContext || window.webkitAudioContext;
      if (!Ctx) return false;
      ctx = new Ctx();
      master = ctx.createGain();
      master.gain.value = 0.5;
      master.connect(ctx.destination);
      // One second of white noise, reused by every noise burst.
      noise = ctx.createBuffer(1, ctx.sampleRate, ctx.sampleRate);
      const data = noise.getChannelData(0);
      for (let i = 0; i < data.length; i++) data[i] = Math.random() * 2 - 1;
    }
    if (ctx.state === "suspended") ctx.resume();
    return ctx.state === "running";
  }

  // A burst of noise through a filter: `type` and `freq` shape it, `ms` is its length.
  function burst(at, { type = "bandpass", freq = 2000, q = 1, ms = 60, gain = 0.5, sweep = 0 }) {
    const src = ctx.createBufferSource();
    src.buffer = noise;
    const filter = ctx.createBiquadFilter();
    filter.type = type;
    filter.frequency.setValueAtTime(freq, at);
    if (sweep) filter.frequency.exponentialRampToValueAtTime(Math.max(60, freq + sweep), at + ms / 1000);
    filter.Q.value = q;
    const g = ctx.createGain();
    g.gain.setValueAtTime(0.0001, at);
    g.gain.exponentialRampToValueAtTime(gain, at + 0.004);
    g.gain.exponentialRampToValueAtTime(0.0001, at + ms / 1000);
    src.connect(filter).connect(g).connect(master);
    src.start(at, Math.random() * 0.8, ms / 1000 + 0.02);
  }

  // A short tone that dies away.
  function tone(at, { freq = 880, ms = 120, gain = 0.2, type = "sine" }) {
    const osc = ctx.createOscillator();
    osc.type = type;
    osc.frequency.setValueAtTime(freq, at);
    const g = ctx.createGain();
    g.gain.setValueAtTime(0.0001, at);
    g.gain.exponentialRampToValueAtTime(gain, at + 0.006);
    g.gain.exponentialRampToValueAtTime(0.0001, at + ms / 1000);
    osc.connect(g).connect(master);
    osc.start(at);
    osc.stop(at + ms / 1000 + 0.02);
  }

  // One chip landing on another: a bright click with a little ring to it.
  function chip(at, gain = 0.35) {
    const pitch = 3800 + Math.random() * 1400;
    burst(at, { freq: pitch, q: 7, ms: 34, gain });
    tone(at, { freq: pitch * 0.62, ms: 45, gain: gain * 0.16, type: "triangle" });
  }

  const sounds = {
    // A card sliding off the deck.
    deal(t) { burst(t, { type: "highpass", freq: 2600, ms: 70, gain: 0.22, sweep: 2400 }); },
    // A card turned face up.
    flip(t) {
      burst(t, { type: "highpass", freq: 1800, ms: 45, gain: 0.2, sweep: 1500 });
      burst(t + 0.05, { freq: 900, q: 1.5, ms: 40, gain: 0.3 });
    },
    // A knock on the felt, twice.
    check(t) {
      for (const dt of [0, 0.11]) {
        burst(t + dt, { type: "lowpass", freq: 420, ms: 55, gain: 0.7 });
        tone(t + dt, { freq: 150, ms: 60, gain: 0.25 });
      }
    },
    // Cards pushed away.
    fold(t) { burst(t, { type: "bandpass", freq: 1400, q: 0.6, ms: 220, gain: 0.18, sweep: -900 }); },
    // A few chips put in.
    chips(t) { for (let i = 0; i < 3; i++) chip(t + i * 0.045 + Math.random() * 0.012); },
    // A larger bet.
    raise(t) { for (let i = 0; i < 5; i++) chip(t + i * 0.04 + Math.random() * 0.012); },
    // A whole stack pushed forward.
    allin(t) {
      burst(t, { type: "lowpass", freq: 300, ms: 160, gain: 0.5 });
      for (let i = 0; i < 11; i++) chip(t + 0.03 + i * 0.03 + Math.random() * 0.012, 0.3);
    },
    // Bets swept into the pot, or a pot pushed to its winner.
    collect(t) {
      burst(t, { freq: 2200, q: 0.7, ms: 260, gain: 0.12, sweep: -1200 });
      for (let i = 0; i < 6; i++) chip(t + 0.02 + i * 0.038 + Math.random() * 0.015, 0.22);
    },
    // It is your turn.
    turn(t) {
      tone(t, { freq: 784, ms: 160, gain: 0.16 });
      tone(t + 0.11, { freq: 1047, ms: 260, gain: 0.16 });
    },
    // You won the hand.
    win(t) {
      [523, 659, 784, 1047].forEach((freq, i) => tone(t + i * 0.085, { freq, ms: 320, gain: 0.15, type: "triangle" }));
    },
    // A button pressed.
    click(t) { burst(t, { freq: 2400, q: 3, ms: 22, gain: 0.18 }); },
  };

  return {
    play(name) {
      if (!ready()) return;
      sounds[name](ctx.currentTime + 0.005);
    },
    get on() { return on; },
    set(value) {
      on = value;
      try { localStorage.setItem("sound", on ? "on" : "off"); } catch (e) { /* not remembered, still applied */ }
      if (on) ready();
    },
    // Called on the first click or key press, which is when a browser lets sound start.
    unlock() { ready(); },
  };
})();
