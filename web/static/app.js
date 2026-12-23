// The browser poker table. It draws whatever the table protocol says
// (see tools/table_server.cpp), sends the player's actions back, and keeps
// every finished hand so it can be replayed.

const $ = (id) => document.getElementById(id);
const SUITS = { s: "♠", h: "♥", d: "♦", c: "♣" };
const COLORS = ["#f2c14e", "#4aa3ff", "#48c78e", "#e5575b", "#b78cf2", "#ff9f5a", "#5ad1d1", "#f27fb2", "#a3d65c"];
const STREET_NAMES = { preflop: "Pre-flop", flop: "Flop", turn: "Turn", river: "River" };

let speed = 1;          // multiplies every animation time
let instant = false;    // apply events with no animation (catching up, seeking in a replay)
const sleep = (ms) => (instant ? Promise.resolve() : new Promise((r) => setTimeout(r, ms * speed)));
const chips = (n) => Math.round(n).toLocaleString("en-US");
// Sound effects (sound.js): silent while catching up or seeking, like the animations.
const sfx = (name) => { if (!instant) sound.play(name); };

const view = { seats: [], hero: -1, n: 0, bigBlind: 100, pot: 0, board: [], button: -1 };
const session = { id: 0, seen: 0 };
const live = { queue: [], pumping: false, applied: [], needDeal: false, pendingAction: null, holdDeal: false, dealTimer: 0 };
const hands = [];       // finished hands: { hand, events, net, hero, holes, board }
const replay = { on: false, hand: null, index: 0, playing: false, token: 0 };
let totalNet = 0;
// Which hole cards a replay shows.
const revealFor = (h) => (h.revealed || $("reveal").checked ? h.holes : null);

// ---------- geometry ----------
function seatAngle(seat) {
  const k = (seat - Math.max(view.hero, 0) + view.n) % view.n;
  const even = Math.PI / 2 + (k * 2 * Math.PI) / view.n;   // the hero sits at the bottom
  // On a table that stands taller than it is wide (a phone held upright),
  // equal angles would bunch the seats at the top and bottom. Space them
  // equally along the rim instead.
  const wrap = $("table-wrap");
  const a = wrap.clientWidth * 0.47, b = wrap.clientHeight * 0.53;
  if (!(b > a * 1.05) || view.n < 3) return even;
  const steps = 720, along = [0];
  for (let i = 1; i <= steps; i++) {
    const t = Math.PI / 2 + ((i - 0.5) * 2 * Math.PI) / steps;
    along.push(along[i - 1] + Math.hypot(a * Math.sin(t), b * Math.cos(t)));
  }
  const target = (k / view.n) * along[steps];
  let i = 0;
  while (i < steps && along[i + 1] < target) i++;
  return Math.PI / 2 + ((i + (target - along[i]) / (along[i + 1] - along[i] || 1)) * 2 * Math.PI) / steps;
}
const placed = new Map();   // element -> where it was put, to put it there again when the table changes shape
function place(el, seat, radius, turn = 0) {
  placed.set(el, [seat, radius, turn]);
  const a = seatAngle(seat) + turn;
  el.style.left = 50 + 47 * radius * Math.cos(a) + "%";
  el.style.top = 50 + 53 * radius * Math.sin(a) + "%";
}
function placeAgain() {
  for (const [el, [seat, radius, turn]] of placed) {
    if (el.isConnected) place(el, seat, radius, turn); else placed.delete(el);
  }
}
function centerOf(el) {
  const wrap = $("table-wrap").getBoundingClientRect(), r = el.getBoundingClientRect();
  return { x: r.left + r.width / 2 - wrap.left, y: r.top + r.height / 2 - wrap.top };
}

// ---------- cards ----------
function makeCard(code, down) {
  const card = document.createElement("div");
  card.className = "card" + (down ? " down" : "");
  card.innerHTML = '<div class="card-inner"><div class="card-face"><span class="rank"></span><span class="suit"></span></div><div class="card-back"></div></div>';
  if (code) setCard(card, code);
  return card;
}
function setCard(card, code) {
  const face = card.querySelector(".card-face");
  face.className = "card-face " + code[1];
  face.querySelector(".rank").textContent = code[0] === "T" ? "10" : code[0];
  face.querySelector(".suit").textContent = SUITS[code[1]];
  card.dataset.code = code;
}
function reveal(card) {
  if (!card.classList.contains("down")) return;
  card.classList.remove("down");
  if (!instant) { card.classList.add("flip"); setTimeout(() => card.classList.remove("flip"), 500 * speed); }
}
function mini(code) { return `<span class="mc ${code[1]}">${code[0] === "T" ? "10" : code[0]}${SUITS[code[1]]}</span>`; }

async function flyIn(el, from, ms) {
  if (instant) return;
  const to = centerOf(el);
  el.animate([{ transform: `translate(${from.x - to.x}px, ${from.y - to.y}px) scale(.5)`, opacity: 0.2 }, {}],
    { duration: ms * speed, easing: "cubic-bezier(.2,.8,.3,1)" });
  await sleep(ms);
}
async function flyChip(from, to, ms, color) {
  if (instant) return;
  const chip = document.createElement("span");
  chip.className = "chip-stack fly";
  if (color) chip.style.setProperty("--chip", color);
  chip.style.left = from.x - 9 + "px";
  chip.style.top = from.y - 9 + "px";
  $("fx").appendChild(chip);
  chip.animate([{ transform: "none" }, { transform: `translate(${to.x - from.x}px, ${to.y - from.y}px)` }],
    { duration: ms * speed, easing: "cubic-bezier(.4,0,.2,1)", fill: "forwards" });
  await sleep(ms);
  chip.remove();
}

// ---------- building the table ----------
function buildTable(ev) {
  view.n = ev.seats.length;
  view.bigBlind = ev.big_blind;
  view.hero = ev.seats.findIndex((s) => s.human);
  view.seats = [];
  $("seats").innerHTML = "";
  $("table-wrap").classList.toggle("many", view.n > 2);   // on a phone, room at the sides for the seats there
  $("table-wrap").classList.toggle("crowd", view.n > 6);  // and smaller seats when there are many
  placed.clear();
  for (const s of ev.seats) {
    const root = document.createElement("div");
    root.className = "seat" + (s.seat === view.hero ? " hero" : "");
    root.innerHTML = `<div class="hole"></div><div class="plate"><div class="avatar"></div><div class="who"><span class="name"></span><span class="stack"></span></div></div><div class="bubble"></div>`;
    root.querySelector(".avatar").textContent = s.name.slice(0, 2).toUpperCase();
    root.querySelector(".avatar").style.background = COLORS[s.seat % COLORS.length];
    root.querySelector(".name").textContent = s.name;
    place(root, s.seat, 1);
    const bet = document.createElement("div");
    bet.className = "bet";
    bet.hidden = true;
    bet.innerHTML = '<span class="chip-stack"></span><span class="amount"></span>';
    place(bet, s.seat, 0.56);
    $("seats").append(root, bet);
    view.seats.push({ seat: s.seat, name: s.name, human: s.human, root, bet, stack: ev.starting_stack, betAmount: 0, folded: false });
    setStack(s.seat, ev.starting_stack);
  }
  const dealer = document.createElement("div");
  dealer.className = "dealer";
  dealer.id = "dealer";
  dealer.textContent = "D";
  dealer.hidden = true;
  $("seats").appendChild(dealer);
  $("status").textContent = `Blinds ${chips(ev.small_blind)} / ${chips(ev.big_blind)} · stacks ${ev.carry_stacks ? "carry over" : "reset every hand"}`;
}
function setStack(seat, amount) {
  const s = view.seats[seat];
  s.stack = amount;
  s.root.querySelector(".stack").textContent = chips(amount);
}
function setBet(seat, amount) {
  const s = view.seats[seat];
  s.betAmount = amount;
  s.bet.hidden = amount <= 0;
  s.bet.querySelector(".amount").textContent = chips(amount);
}
function setPot(amount) {
  view.pot = amount;
  $("pot").hidden = amount <= 0;
  $("pot-amount").textContent = chips(amount);
}
function setActing(seat) {
  for (const s of view.seats) s.root.classList.toggle("acting", s.seat === seat);
}
function bubble(seat, text, kind) {
  const b = view.seats[seat].root.querySelector(".bubble");
  b.textContent = text;
  b.className = "bubble show " + kind;
  if (!instant) setTimeout(() => b.classList.remove("show"), 1500 * speed);
  else b.classList.remove("show");
}
function clearHand() {
  for (const s of view.seats) {
    s.root.querySelector(".hole").innerHTML = "";
    s.root.classList.remove("folded", "winner", "acting");
    s.root.querySelectorAll(".net, .hand-name, .tag").forEach((e) => e.remove());
    s.folded = false;
    setBet(s.seat, 0);
  }
  $("board").innerHTML = "";
  $("street-label").textContent = "";
  view.board = [];
  setPot(0);
}
function logLine(html, cls) {
  const li = document.createElement("li");
  if (cls) li.className = cls;
  li.innerHTML = html;
  $("log").appendChild(li);
  li.scrollIntoView({ block: "nearest" });
}

// ---------- applying events ----------
async function collectBets() {
  const target = centerOf($("pot").hidden ? $("board") : $("pot"));
  const moves = [];
  for (const s of view.seats) {
    if (s.betAmount > 0) {
      const from = centerOf(s.bet);
      setBet(s.seat, 0);
      moves.push(flyChip(from, target, 380));
    }
  }
  if (moves.length) sfx("collect");
  await Promise.all(moves);
}

async function applyEvent(ev, opts = {}) {
  switch (ev.type) {
    case "table": buildTable(ev); break;

    case "hand_start": {
      clearHand();
      $("log").innerHTML = "";
      logLine(`Hand ${ev.hand}`, "street");
      view.button = ev.button;
      const dealer = $("dealer");
      dealer.hidden = false;
      place(dealer, ev.button, 0.74, 0.3);
      ev.stacks.forEach((stack, seat) => setStack(seat, stack));
      const shown = {};
      for (const h of ev.holes) shown[h.seat] = h.cards;
      if (opts.reveal) for (const h of opts.reveal) shown[h.seat] = h.cards;
      const deck = centerOf($("board"));
      // Two rounds of one card each, starting left of the button, like a real deal.
      for (let round = 0; round < 2; round++) {
        for (let k = 1; k <= view.n; k++) {
          const seat = (ev.button + k) % view.n;
          const cards = shown[seat];
          const card = makeCard(cards ? cards[round] : null, true);
          view.seats[seat].root.querySelector(".hole").appendChild(card);
          flyIn(card, deck, 260);
          sfx("deal");
          await sleep(70);
        }
      }
      await sleep(260);
      for (const seat in shown) view.seats[seat].root.querySelectorAll(".card").forEach(reveal);
      sfx("flip");
      if (ev.posted.some((p) => p > 0)) sfx("chips");
      for (let seat = 0; seat < view.n; seat++) {
        if (ev.posted[seat] > 0) {
          const s = view.seats[seat];
          flyChip(centerOf(s.root.querySelector(".plate")), centerOf(s.bet.hidden ? s.root : s.bet), 300);
          setStack(seat, ev.stacks[seat] - ev.posted[seat]);
          setBet(seat, ev.posted[seat]);
          logLine(`<span class="who-name">${s.name}</span> ${s.human ? "post" : "posts"} ${chips(ev.posted[seat])}`);
        }
      }
      setPot(ev.pot);
      $("street-label").textContent = STREET_NAMES.preflop;
      await sleep(350);
      setActing(ev.to_act);
      break;
    }

    case "action": {
      const s = view.seats[ev.seat];
      setActing(-1);
      const label = ev.kind === "fold" ? "Fold" : ev.kind === "check" ? "Check"
        : ev.kind === "call" ? `Call ${chips(ev.added)}`
        : ev.kind === "bet" ? `Bet ${chips(ev.to)}` : `Raise to ${chips(ev.to)}`;
      bubble(ev.seat, ev.all_in ? "All-in " + chips(ev.to) : label, ev.all_in ? "allin" : ev.kind);
      const e = s.human ? "" : "s";   // "You raise", "rules raises"
      const verb = ev.kind === "fold" ? `fold${e}` : ev.kind === "check" ? `check${e}` : ev.kind === "call" ? `call${e} ${chips(ev.added)}`
        : ev.kind === "bet" ? `bet${e} ${chips(ev.to)}` : `raise${e} to ${chips(ev.to)}`;
      logLine(`<span class="who-name">${s.name}</span> ${verb}${ev.all_in ? " (all-in)" : ""}${ev.engine ? `<span class="eng">${ev.engine}</span>` : ""}`);
      sfx(ev.all_in ? "allin" : ev.kind === "fold" ? "fold" : ev.kind === "check" ? "check" : ev.kind === "call" ? "chips" : "raise");
      if (ev.kind === "fold") {
        s.folded = true;
        const keep = s.seat === view.hero || opts.reveal;   // your own cards, or a replay with cards shown
        const muck = centerOf($("board"));
        for (const card of s.root.querySelectorAll(".card")) {
          if (keep) { card.classList.add("dim"); continue; }
          if (!instant) {
            const at = centerOf(card);
            card.animate([{}, { transform: `translate(${muck.x - at.x}px, ${muck.y - at.y}px) rotate(40deg) scale(.5)`, opacity: 0 }],
              { duration: 380 * speed, easing: "ease-in", fill: "forwards" });
          } else card.style.visibility = "hidden";
        }
        await sleep(380);
        s.root.classList.add("folded");
      } else if (ev.added > 0) {
        const from = centerOf(s.root.querySelector(".plate"));
        s.bet.hidden = false;
        await flyChip(from, centerOf(s.bet), 280);
        setBet(ev.seat, ev.to);
        setStack(ev.seat, ev.stack);
        if (ev.all_in && !s.root.querySelector(".tag")) {
          const tag = document.createElement("div");
          tag.className = "tag";
          tag.textContent = "ALL-IN";
          s.root.querySelector(".plate").appendChild(tag);
        }
      }
      setPot(ev.pot);
      await sleep(ev.kind === "fold" ? 120 : 420);
      setActing(ev.to_act);
      break;
    }

    case "street": {
      setActing(-1);
      await collectBets();
      setPot(ev.pot);
      $("street-label").textContent = STREET_NAMES[ev.street];
      logLine(`${STREET_NAMES[ev.street]} · ${ev.cards.slice(view.board.length).map(mini).join(" ")}`, "street");
      const deck = centerOf($("pot"));
      for (const code of ev.cards.slice(view.board.length)) {
        const card = makeCard(code, true);
        $("board").appendChild(card);
        view.board.push(code);
        flyIn(card, deck, 240);
        sfx("deal");
        await sleep(160);
        reveal(card);
        sfx("flip");
        await sleep(200);
      }
      await sleep(300);
      setActing(ev.to_act);
      break;
    }

    case "showdown": {
      setActing(-1);
      await collectBets();
      logLine("Showdown", "street");
      for (const h of ev.hands) {
        const s = view.seats[h.seat];
        const cards = s.root.querySelectorAll(".card");
        h.cards.forEach((code, i) => { setCard(cards[i], code); reveal(cards[i]); });
        sfx("flip");
        const name = document.createElement("div");
        name.className = "hand-name";
        name.textContent = h.hand;
        s.root.querySelector(".who").appendChild(name);
        logLine(`<span class="who-name">${s.name}</span> ${s.human ? "show" : "shows"} ${h.cards.map(mini).join(" ")} · ${h.hand}`);
        await sleep(520);
      }
      await sleep(500);
      break;
    }

    case "hand_end": {
      setActing(-1);
      await collectBets();
      const winners = ev.net.map((v, seat) => ({ v, seat })).filter((w) => w.v > 0);
      const potAt = centerOf($("pot").hidden ? $("board") : $("pot"));
      sfx(view.hero >= 0 && ev.net[view.hero] > 0 ? "win" : "collect");
      await Promise.all(winners.map((w) => flyChip(potAt, centerOf(view.seats[w.seat].root.querySelector(".plate")), 520, "#f2c14e")));
      setPot(0);
      ev.net.forEach((v, seat) => {
        const s = view.seats[seat];
        setStack(seat, ev.stacks[seat]);
        if (v > 0) s.root.classList.add("winner");
        if (Math.abs(v) >= 1) {
          const net = document.createElement("div");
          net.className = "net " + (v > 0 ? "up" : "down");
          net.textContent = (v > 0 ? "+" : "−") + chips(Math.abs(v));
          s.root.appendChild(net);
          if (!instant) net.animate([{ transform: "translate(-12px, -50%)", opacity: 0 }, { transform: "translate(0, -50%)", opacity: 1 }],
            { duration: 500 * speed, fill: "forwards", easing: "ease-out" });

        }
        if (v > 0) logLine(`<span class="who-name">${s.name}</span> ${s.human ? "win" : "wins"} ${chips(v)}`);
      });
      await sleep(900);
      break;
    }
  }
}

// ---------- the live table ----------
function finishLiveHand(ev) {
  const events = live.applied.filter((e) => e.type !== "action_required" && e.type !== "waiting");
  const hero = Math.max(view.hero, 0);
  const net = ev.net[hero];
  // Cards are hidden when some seat's hand was never shown: not yours, and not turned over at a showdown.
  const showdown = events.find((e) => e.type === "showdown");
  const seen = new Set([hero, ...(showdown ? showdown.hands.map((x) => x.seat) : [])]);
  hands.push({ hand: ev.hand, events, net, holes: ev.holes, board: ev.board, shown: ev.board_shown, hidden: seen.size < view.n, revealed: false });
  totalNet += net;
  const mine = ev.holes.find((h) => h.seat === hero);
  const li = document.createElement("li");
  li.className = "hand-item";
  li.dataset.hand = ev.hand;
  const bb = net / view.bigBlind;
  li.innerHTML = `<span class="num">#${ev.hand}</span><span class="mini">${mine.cards.map(mini).join("")}<span class="sep">|</span>${ev.board.slice(0, ev.board_shown).map(mini).join("") || '<span class="sep">no flop</span>'}</span><span class="result ${bb > 0 ? "up" : bb < 0 ? "down" : "flat"}">${bb > 0 ? "+" : ""}${bb.toFixed(1)}</span>`;
  li.onclick = () => enterReplay(hands.find((h) => h.hand === ev.hand));
  $("hand-list").prepend(li);
  $("hands-empty").hidden = true;
  const total = totalNet / view.bigBlind;
  $("stat-hands").textContent = hands.length;
  $("stat-net").textContent = (total > 0 ? "+" : "") + total.toFixed(1) + " bb";
  $("stat-net").className = "stat-value " + (total > 0 ? "up" : total < 0 ? "down" : "");
  $("stat-rate").textContent = ((100 * total) / hands.length).toFixed(1) + " bb";
}

async function pump() {
  if (live.pumping) return;
  live.pumping = true;
  while (live.queue.length && !replay.on) {
    const ev = live.queue.shift();
    if (ev.type === "hand_start") live.applied = [];
    live.applied.push(ev);
    // Only the newest request still wants an answer; older ones in a backlog were answered long ago.
    if (ev.type === "action_required") { if (!live.queue.length) { live.pendingAction = ev; showActionBar(); } continue; }
    if (ev.type === "waiting") { if (!live.queue.length) { live.needDeal = true; maybeDeal(); } continue; }
    if (ev.type === "error") { $("status").textContent = ev.message; continue; }
    await applyEvent(ev);
    if (ev.type === "hand_end") finishLiveHand(ev);
  }
  live.pumping = false;
}

// A finished hand still has cards nobody saw, and this table lets them be turned over.
function canReveal(h) {
  return !!h && !h.revealed && h.hidden;
}
function revealHand(h) {
  h.revealed = true;
  // Turn the cards over where they sit, if the table is showing this hand at its end.
  const showing = replay.on ? replay.hand === h && replay.index >= h.events.length : hands[hands.length - 1] === h && live.needDeal;
  if (showing) {
    for (const x of h.holes) {
      const cards = view.seats[x.seat].root.querySelectorAll(".card");
      x.cards.forEach((code, i) => {
        if (!cards[i]) return;
        cards[i].getAnimations().forEach((a) => a.cancel());
        cards[i].style.visibility = "";
        setCard(cards[i], code);
        reveal(cards[i]);
      });
      view.seats[x.seat].root.classList.remove("folded");
    }
  }
  refreshRevealButtons();
}
function refreshRevealButtons() {
  $("reveal-now").hidden = !(live.needDeal && canReveal(hands[hands.length - 1]));
  $("replay-reveal").hidden = !(replay.on && canReveal(replay.hand));
}

function maybeDeal() {
  if (!live.needDeal || replay.on) return;
  const first = hands.length === 0;
  refreshRevealButtons();
  $("deal-bar").hidden = first;
  if (first) return dealNext();
  if ($("auto-deal").checked && !live.holdDeal) {
    // Leave a little longer when there are cards that could be turned over.
    const wait = instant ? 0 : ($("reveal-now").hidden ? 1600 : 4000) * speed;
    clearTimeout(live.dealTimer);
    live.dealTimer = setTimeout(() => { if (live.needDeal && !replay.on && !live.holdDeal) dealNext(); }, wait);
  }
}
function dealNext() {
  if (!live.needDeal) return;
  live.needDeal = false;
  live.holdDeal = false;
  clearTimeout(live.dealTimer);
  $("deal-bar").hidden = true;
  post("/api/next", {});
}

// ---------- the action bar ----------
function showActionBar() {
  const ev = live.pendingAction;
  if (!ev || replay.on) return;
  setActing(ev.seat);
  if ($("action-bar").hidden) { sfx("turn"); if (navigator.vibrate) navigator.vibrate(25); }
  $("action-bar").hidden = false;
  $("act-fold").disabled = ev.can_check;
  $("act-call").firstChild.textContent = ev.can_check ? "Check " : `Call ${chips(ev.to_call)} `;
  $("raise-group").hidden = !ev.can_raise;
  $("act-raise").hidden = !ev.can_raise;
  if (!ev.can_raise) return;
  const opening = ev.street_bet === 0;
  const slider = $("raise-slider"), amount = $("raise-amount");
  $("raise-word").textContent = opening ? "Bet" : "Raise to";
  slider.min = amount.min = ev.min_to;
  slider.max = amount.max = ev.max_to;
  slider.step = 1;
  const clamp = (to) => Math.max(ev.min_to, Math.min(ev.max_to, Math.round(to)));
  // A pot-sized raise: call first, then raise by the pot as it stands after the call.
  const sizes = [["Min", ev.min_to], ["⅓ pot", 1 / 3], ["½ pot", 0.5], ["⅔ pot", 2 / 3], ["Pot", 1], ["All-in", ev.max_to]]
    .map(([label, v]) => [label, clamp(v > 1 ? v : ev.street_bet + v * (ev.pot + ev.to_call))]);
  sizes[4][1] = clamp(ev.street_bet + ev.pot + ev.to_call);
  const setTo = (to, typed) => {
    to = clamp(to);
    slider.value = to;
    if (!typed) amount.value = to;
    $("act-raise").firstChild.textContent = to >= ev.max_to ? `All-in ${chips(to)} ` : `${opening ? "Bet" : "Raise to"} ${chips(to)} `;
    $("presets").querySelectorAll(".btn").forEach((b, i) => b.classList.toggle("on", sizes[i][1] === to));
  };
  $("presets").innerHTML = "";
  for (const [label, to] of sizes) {
    const b = document.createElement("button");
    b.className = "btn";
    b.innerHTML = `<span class="p-label">${label}</span><span class="p-amount">${chips(to)}</span>`;
    b.onclick = () => setTo(to);
    $("presets").appendChild(b);
  }
  slider.oninput = () => setTo(+slider.value);
  amount.oninput = () => setTo(+amount.value || ev.min_to, true);
  amount.onblur = () => setTo(+amount.value || ev.min_to);
  $("raise-less").onclick = () => setTo(+slider.value - view.bigBlind);
  $("raise-more").onclick = () => setTo(+slider.value + view.bigBlind);
  setTo(opening ? ev.pot * 0.5 : ev.street_bet + 0.75 * (ev.pot + ev.to_call));
}
function act(action, to) {
  if (!live.pendingAction || replay.on) return;
  live.pendingAction = null;
  $("action-bar").hidden = true;
  post("/api/action", action === "raise" ? { action, to } : { action });
}

// ---------- replays ----------
async function seekReplay(index) {
  const h = replay.hand;
  replay.token++;   // anything still animating from an earlier play is now stale
  instant = true;
  const reveal = revealFor(h);
  for (let i = 0; i < index; i++) await applyEvent(h.events[i], { reveal });
  if (index === 0) { clearHand(); $("log").innerHTML = ""; }
  instant = false;
  replay.index = index;
  $("replay-scrub").value = index;
}
async function enterReplay(h) {
  if (!h) return;
  replay.playing = false;
  replay.on = true;
  while (live.pumping) await new Promise((r) => setTimeout(r, 30));
  replay.hand = h;
  $("action-bar").hidden = true;
  $("deal-bar").hidden = true;
  $("replay-banner").hidden = false;
  $("replay-title").textContent = `Replay · hand ${h.hand}`;
  refreshRevealButtons();
  $("replay-scrub").max = h.events.length;
  document.querySelectorAll(".hand-item").forEach((li) => li.classList.toggle("active", +li.dataset.hand === h.hand));
  await seekReplay(0);
  playReplay();
}
async function playReplay() {
  if (replay.playing) return;
  const h = replay.hand;
  if (replay.index >= h.events.length) await seekReplay(0);
  replay.playing = true;
  $("replay-play").textContent = "⏸";
  const reveal = revealFor(h);
  const token = replay.token;
  while (replay.playing && replay.on && replay.token === token && replay.index < h.events.length) {
    await applyEvent(h.events[replay.index], { reveal });
    if (replay.token !== token) break;
    replay.index++;
    $("replay-scrub").value = replay.index;
  }
  if (replay.token === token) replay.playing = false;
  $("replay-play").textContent = replay.playing ? "⏸" : "▶";
}
async function stepReplay(delta) {
  replay.playing = false;
  $("replay-play").textContent = "▶";
  const target = Math.max(0, Math.min(replay.hand.events.length, replay.index + delta));
  await seekReplay(target);
}
async function exitReplay(dealNow) {
  replay.playing = false;
  replay.token++;
  replay.hand = null;
  $("replay-banner").hidden = true;
  document.querySelectorAll(".hand-item").forEach((li) => li.classList.remove("active"));
  // Put the live table back exactly as it was.
  instant = true;
  for (const ev of live.applied) {
    if (ev.type !== "action_required" && ev.type !== "waiting") await applyEvent(ev);
  }
  if (live.applied.length === 0) clearHand();
  instant = false;
  replay.on = false;
  refreshRevealButtons();
  showActionBar();
  if (dealNow && live.needDeal) dealNext(); else maybeDeal();
  pump();
}

// ---------- talking to the server ----------
async function post(path, body) {
  const response = await fetch(path, { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(body) });
  return response.json();
}
function resetEverything() {
  live.queue = []; live.applied = []; live.needDeal = false; live.pendingAction = null; live.holdDeal = false; clearTimeout(live.dealTimer);
  hands.length = 0; totalNet = 0;
  $("hand-list").innerHTML = ""; $("log").innerHTML = ""; $("hands-empty").hidden = false;
  $("stat-hands").textContent = "0"; $("stat-net").textContent = "0 bb"; $("stat-net").className = "stat-value"; $("stat-rate").textContent = "–";
  $("action-bar").hidden = true; $("deal-bar").hidden = true; $("replay-banner").hidden = true;
  replay.on = false; replay.playing = false; replay.hand = null;
}
async function poll() {
  for (;;) {
    try {
      const response = await fetch(`/api/events?session=${session.id}&after=${session.seen}`);
      const data = await response.json();
      if (data.reset) {
        session.id = data.session;
        session.seen = 0;
        while (live.pumping) await new Promise((r) => setTimeout(r, 30));
        resetEverything();
        // Catch up on everything that already happened without animating it.
        instant = true;
        live.queue.push(...data.events);
        session.seen = data.events.length;
        await pump();
        instant = false;
        if (live.pendingAction) showActionBar();
        continue;
      }
      if (data.events.length) {
        session.seen += data.events.length;
        live.queue.push(...data.events);
        pump();
      }
    } catch (error) {
      $("status").textContent = "Lost the connection to the table. Retrying…";
      await new Promise((r) => setTimeout(r, 1500));
    }
  }
}

// ---------- the new-table dialog ----------
let playerChoices = { engine_players: [], simple_players: [] };
const choiceNamed = (name) => playerChoices.engine_players.find((p) => p.name === name);
// The engine player to suggest at a table of n: one that searches, and whose strategy is here.
function suggested(n) {
  const fits = playerChoices.engine_players.filter((p) => p.ready && p.players.length === 1 && p.players[0] === n);
  return (fits.find((p) => p.name.endsWith("-search")) || fits[0] || { name: "rules" }).name;
}
function fillSeatPicks() {
  const n = +$("seat-count").value;
  const picks = $("seat-picks");
  // A change in the number of seats changes which engine fits, so only the simple players are kept.
  const before = [...picks.querySelectorAll("select")].map((s) => s.value).map((v) => (choiceNamed(v) ? "" : v));
  picks.innerHTML = "";
  for (let seat = 0; seat < n; seat++) {
    const wrap = document.createElement("label");
    wrap.className = "seat-pick";
    wrap.textContent = `Seat ${seat + 1}`;
    const select = document.createElement("select");
    const add = (value, label, group, disabled = false) => {
      const o = document.createElement("option");
      o.value = value; o.textContent = label; o.disabled = disabled;
      (group || select).appendChild(o);
    };
    if (seat === 0) add("human", "You");
    const engines = document.createElement("optgroup");
    engines.label = "Trained strategies";
    playerChoices.engine_players.forEach((p) => add(p.name, p.ready ? p.name : `${p.name} (not downloaded)`, engines, !p.ready));
    const simple = document.createElement("optgroup");
    simple.label = "Simple players";
    const names = { call: "Always calls", fold: "Folds to any bet", random: "Random", rules: "Simple rules" };
    playerChoices.simple_players.forEach((p) => add(p, names[p] || p, simple));
    select.append(engines, simple);
    const fallback = seat === 0 ? "human" : suggested(n);
    select.value = before[seat] && [...select.options].some((o) => o.value === before[seat]) ? before[seat] : fallback;
    select.onchange = matchStack;
    wrap.appendChild(select);
    picks.appendChild(wrap);
  }
  matchStack();
}
// A strategy is trained for one depth: start the table there.
function matchStack() {
  const seated = [...$("seat-picks").querySelectorAll("select")].map((s) => choiceNamed(s.value)).filter((p) => p && p.stack);
  if (seated.length) $("stack-bb").value = seated[0].stack / 100;
  const n = +$("seat-count").value;
  const wrong = seated.find((p) => !p.players.includes(n));
  $("setup-hint").textContent = wrong ? `${wrong.name} was trained for ${wrong.players[0]} players and will not play its strategy at a table of ${n}.`
    : seated.length ? "Stacks are set to the depth the strategy was trained at."
    : playerChoices.engine_players.some((p) => p.ready) ? "" : "No trained strategy is here yet. The README says how to download one.";
}
async function openSetup() {
  playerChoices = await (await fetch("/api/players")).json();
  if (!$("seat-count").options.length) {
    for (let n = 2; n <= 9; n++) $("seat-count").add(new Option(`${n} players`, n));
    $("seat-count").value = 6;
  }
  fillSeatPicks();
  $("setup").hidden = false;
}
async function startTable() {
  const players = [...$("seat-picks").querySelectorAll("select")].map((s) => s.value);
  const stacks = document.querySelector('input[name="stacks"]:checked').value;
  $("setup").hidden = true;
  $("status").textContent = players.some(choiceNamed) ? "Loading the strategy. The full one can take a minute or more…" : "Starting the table…";
  const result = await post("/api/table", { players, stacks, stack: Math.round(100 * +$("stack-bb").value) || 10000 });
  if (result.error) { $("status").textContent = result.error; $("setup").hidden = false; }
}

// ---------- wiring ----------
$("act-fold").onclick = () => act("fold");
$("act-call").onclick = () => act("call");
$("act-raise").onclick = () => act("raise", +$("raise-amount").value);
$("deal-next").onclick = dealNext;
$("new-table").onclick = openSetup;
$("setup-cancel").onclick = () => { if (session.id) $("setup").hidden = true; };
$("setup-start").onclick = startTable;
$("seat-count").onchange = fillSeatPicks;
$("sound").checked = sound.on;
$("sound").onchange = (e) => { sound.set(e.target.checked); sfx("click"); };
// A browser only lets sound start after a click or a key press.
for (const kind of ["pointerdown", "keydown"]) document.addEventListener(kind, () => sound.unlock(), { once: true });
$("speed").onchange = (e) => { speed = +e.target.value; document.documentElement.style.setProperty("--speed", speed); };
$("replay-exit").onclick = () => exitReplay(false);
$("replay-next").onclick = () => exitReplay(true);
$("replay-reveal").onclick = () => { revealHand(replay.hand); seekReplay(replay.index); };
$("reveal-now").onclick = () => { live.holdDeal = true; clearTimeout(live.dealTimer); revealHand(hands[hands.length - 1]); };
$("replay-play").onclick = () => (replay.playing ? (replay.playing = false) : playReplay());
$("replay-start").onclick = () => stepReplay(-1e9);
$("replay-back").onclick = () => stepReplay(-1);
$("replay-forward").onclick = () => stepReplay(1);
$("replay-scrub").oninput = (e) => { replay.playing = false; $("replay-play").textContent = "▶"; seekReplay(+e.target.value); };
document.querySelectorAll(".tab").forEach((tab) => (tab.onclick = () => {
  document.querySelectorAll(".tab").forEach((t) => t.classList.toggle("active", t === tab));
  $("panel-hands").hidden = tab.dataset.tab !== "hands";
  $("panel-log").hidden = tab.dataset.tab !== "log";
}));
document.addEventListener("keydown", (e) => {
  if (e.target.tagName === "INPUT" && e.target.type === "number") { if (e.key === "Enter") $("act-raise").click(); return; }
  if (!$("setup").hidden) return;
  const key = e.key.toLowerCase();
  if (replay.on) {
    if (key === "escape") exitReplay(false);
    else if (key === "n") exitReplay(true);
    else if (key === "arrowright") stepReplay(1);
    else if (key === "arrowleft") stepReplay(-1);
    else if (key === " ") { e.preventDefault(); $("replay-play").click(); }
    return;
  }
  if (key === " " && !$("deal-bar").hidden) { e.preventDefault(); dealNext(); }
  if ($("action-bar").hidden) return;
  if (key === "f" && !$("act-fold").disabled) act("fold");
  else if (key === "c") act("call");
  else if (key === "r" && !$("raise-group").hidden) $("act-raise").click();
});

// ---------- small screens ----------
// On a phone the settings fold into a menu and the hand list into a sheet
// that slides up; both close on a tap outside.
function closeSheets() {
  $("top-actions").classList.remove("open");
  $("side").classList.remove("open");
  $("more-toggle").setAttribute("aria-expanded", "false");
  $("shade").hidden = true;
}
$("more-toggle").onclick = () => {
  const open = !$("top-actions").classList.contains("open");
  closeSheets();
  $("top-actions").classList.toggle("open", open);
  $("more-toggle").setAttribute("aria-expanded", String(open));
  $("shade").hidden = !open;
};
$("hands-toggle").onclick = () => {
  const open = !$("side").classList.contains("open");
  closeSheets();
  $("side").classList.toggle("open", open);
  $("shade").hidden = !open;
};
// Turning the phone, or the keyboard opening, changes the table's shape.
let reshape = 0;
window.addEventListener("resize", () => { clearTimeout(reshape); reshape = setTimeout(placeAgain, 80); });
$("shade").onclick = closeSheets;
$("side-close").onclick = closeSheets;
$("hand-list").addEventListener("click", closeSheets);   // a hand was picked for replay
$("new-table").addEventListener("click", closeSheets);

(async function start() {
  const state = await (await fetch("/api/state")).json();
  if (!state.session) await openSetup();
  poll();
})();
