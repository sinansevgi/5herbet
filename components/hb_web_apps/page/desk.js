"use strict";
// Web desk (docs/apps/web-apps.md). Text from the Tab5 only ever becomes text
// nodes and values, never HTML (R4).
const $ = (id) => document.getElementById(id);
let meta = null;
let leave = null;  // asks before a view with unsaved work is left

// ---- small helpers ----
function el(tag, props, ...kids) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(props || {})) {
    if (k in e && k !== "list") e[k] = v; else if (v !== false && v != null) e.setAttribute(k, v);
  }
  e.append(...kids.filter((k) => k != null));
  return e;
}
const btn = (text, onclick, cls) => el("button", { type: "button", className: cls || "", onclick }, text);
const say = (t) => { $("msg").textContent = t || ""; $("msg").hidden = !t; };
const pad = (n) => String(n).padStart(2, "0");
// Days are UTC dates in here: no time zone of the browser's can move them.
const day = (s) => new Date(s + "T00:00:00Z");
const iso = (d) => d.toISOString().slice(0, 10);
const plus = (d, n) => new Date(d.getTime() + n * 864e5);
const nice = (s, o) => day(s).toLocaleDateString("en-GB", { timeZone: "UTC", ...o });
const WD = ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"];
const week = () => { const f = [1, 0, 6][meta.weekStart]; return [0, 1, 2, 3, 4, 5, 6].map((i) => (f + i) % 7); };
const today = () => meta.today || iso(new Date());

async function api(method, url, body, raw) {
  let r;
  try {
    r = await fetch(url, { method, credentials: "same-origin", headers: { "X-HB": "1" },
      body: body === undefined || raw ? body : JSON.stringify(body) });
  } catch (e) { throw new Error("The Tab5 does not answer. What you typed is still here."); }
  if (r.ok && raw === "text") return r.text();
  const j = await r.json().catch(() => ({}));
  if (r.status === 401 && url !== "/api/login") { login(); throw new Error("Enter the code"); }
  if (!r.ok) throw new Error(j.error || "The Tab5 refused (" + r.status + ")");
  return j;
}
const item = (o) => api("POST", "/api/item", o);
async function run(fn) { try { say(""); await fn(); } catch (e) { say(e.message); } }

// ---- a form in a dialog ----
// fields: {key, label, type, value, options, max, when}. save(values) may throw.
function form(title, fields, save, extra) {
  const d = $("dlg"), err = el("p", { className: "err", role: "alert" }), rows = [];
  d.replaceChildren();
  const f = el("form", { method: "dialog" }, el("h2", {}, title));
  const val = () => Object.fromEntries(rows.map((r) => [r.key, r.get()]));
  const show = () => { const v = val(); for (const r of rows) r.input.hidden = r.lab.hidden = r.when ? !r.when(v) : false; };
  for (const q of fields) {
    const id = "f_" + q.key;
    let input, get;
    if (q.type === "select") {
      input = el("select", { id }, ...q.options.map(([v, t]) => el("option", { value: v }, t)));
      input.value = q.value;
      get = () => +input.value;
    } else if (q.type === "days") {
      const boxes = week().map((w) => [w, el("input", { type: "checkbox", checked: !!(q.value >> w & 1) })]);
      input = el("div", { id, className: "days" }, ...boxes.map(([w, b]) => el("label", {}, b, WD[w])));
      get = () => boxes.reduce((m, [w, b]) => m | (b.checked ? 1 << w : 0), 0);
    } else if (q.type === "check") {
      input = el("input", { id, type: "checkbox", checked: q.value });
      get = () => input.checked;
    } else {
      input = el(q.type === "long" ? "textarea" : "input", { id, value: q.value });
      if (q.type === "long") input.rows = 5; else input.type = q.type || "text";
      if (q.max) input.maxLength = q.max;
      if (q.min != null) input.min = q.min;
      if (q.hints) { input.setAttribute("list", id + "_l"); f.append(el("datalist", { id: id + "_l", hidden: true }, ...q.hints.map((h) => el("option", { value: h })))); }
      get = () => q.type === "number" ? +input.value : input.value;
    }
    input.addEventListener("change", show);
    const lab = el("label", { htmlFor: id }, q.label);
    rows.push({ key: q.key, when: q.when, lab, input, get });
    f.append(lab, input);
  }
  const go = async (fn) => {
    const bs = f.querySelectorAll(".foot button");
    bs.forEach((b) => { b.disabled = true; });
    try { await fn(); d.close(); await view(); } catch (e) { err.textContent = e.message; bs.forEach((b) => { b.disabled = false; }); }
  };
  const foot = el("div", { className: "foot" });
  if (extra) foot.append(btn(extra.text, () => { if (confirm(extra.ask)) go(extra.run); }, "bad"));
  foot.append(btn("Cancel", () => d.close()), el("button", { className: "primary" }, "Save"));
  f.append(err, foot);
  f.onsubmit = (e) => {
    e.preventDefault();
    const v = val();
    for (const r of rows) if (r.when && !r.when(v)) delete v[r.key];
    go(() => save(v));
  };
  d.append(f);
  show();
  d.showModal();
  const first = f.querySelector("input:not([hidden]), textarea");
  if (first) first.focus();
}
// "Only this one / All of them"
function choose(title, choices) {
  const d = $("dlg");
  d.replaceChildren(el("h2", {}, title), el("div", { className: "foot" },
    btn("Cancel", () => d.close()), ...choices.map(([t, fn]) => btn(t, () => { d.close(); run(fn); }, "primary"))));
  d.showModal();
}

// ---- calendar ----
let cal = { mode: "month", at: null };
function presetOptions(kind, offered, value, custom) {
  const o = offered.map((i) => [i, meta.presets[kind][i]]);
  if (value === custom) o.push([custom, "Custom (kept as it is)"]);
  return o;
}
async function entryForm(id, on) {
  const q = "/api/item?kind=entry" + (id ? "&id=" + encodeURIComponent(id) : "") + (on ? "&on=" + on : "");
  const v = await api("GET", q);
  const one = id && on;
  const P = meta.presets;
  const [sh, sm] = v.start.split(":").map(Number), e = sh * 60 + sm + v.minutes;
  const timed = (x) => x.timed, allDay = (x) => !x.timed;
  const both = [...new Set([...P.remindTimed, ...P.remindDay])];
  const fields = [
    { key: "title", label: "Title", value: v.title, max: 127 },
    { key: "date", label: "Date", type: "date", value: v.date },
    { key: "timed", label: "Has a time", type: "check", value: v.timed },
    { key: "start", label: "Starts", type: "time", value: v.start, when: timed },
    { key: "minutes", label: "Minutes", type: "number", min: 0, value: v.minutes, when: timed },
    { key: "days", label: "Days", type: "number", min: 1, value: v.days, when: allDay },
    { key: "remindT", label: "Reminder", type: "select", value: v.timed ? v.remind : 0, options: presetOptions("remind", P.remindTimed, v.timed ? v.remind : 0, P.remind.length - 1), when: timed },
    { key: "remindD", label: "Reminder", type: "select", value: v.timed ? 0 : v.remind, options: presetOptions("remind", P.remindDay, v.timed ? 0 : v.remind, P.remind.length - 1), when: allDay },
  ];
  if (one) fields.splice(2, 1);  // one occurrence keeps its kind
  if (!one) fields.push(
    { key: "repeat", label: "Repeat", type: "select", value: v.repeat, options: presetOptions("repeat", P.repeat.map((_, i) => i).slice(0, -1), v.repeat, P.repeat.length - 1) },
    { key: "until", label: "Last day", type: "date", value: v.until, when: (x) => x.repeat > 0 && x.repeat < P.repeat.length - 1 },
    { key: "location", label: "Place", value: v.location, max: 127 },
    { key: "note", label: "Note", type: "long", value: v.note, max: 511 });
  if (one) for (const x of fields) if (x.when) { const w = x.when; x.when = () => w(v); }
  form(id ? (one ? "Only this one" : "Entry") : "New entry", fields, (x) => {
    const t = one ? v.timed : x.timed;
    x.remind = t ? x.remindT : x.remindD;
    delete x.remindT; delete x.remindD;
    return item({ op: "save", kind: "entry", id: id || "", on: on || "", fields: x });
  }, id && { text: one ? "Delete this one" : "Delete", ask: one ? "Delete only this one?" : "Delete this entry" + (v.repeat ? " and all its repeats?" : "?"),
    run: () => item({ op: "delete", kind: "entry", id, on: on || "" }) });
}
function openRow(r) {
  if (r.kind === "todo") return todoForm(r.id);
  if (!r.repeating) return entryForm(r.id);
  choose(r.title, [["Only this one", () => entryForm(r.id, r.original)], ["All of them", () => entryForm(r.id)]]);
}
async function calendar(main) {
  if (!cal.at) cal.at = today();
  const wk = week(), at = day(cal.at), month = cal.mode === "month";
  const anchor = month ? new Date(Date.UTC(at.getUTCFullYear(), at.getUTCMonth(), 1)) : at;
  const from = plus(anchor, -wk.indexOf(anchor.getUTCDay()));
  const last = month ? new Date(Date.UTC(at.getUTCFullYear(), at.getUTCMonth() + 1, 0)) : plus(from, 6);
  const n = Math.ceil(((last - from) / 864e5 + 1) / 7) * 7;
  const rows = await api("GET", "/api/days?from=" + iso(from) + "&to=" + iso(plus(from, n - 1)));
  const by = {};
  for (const r of rows) (by[r.day] = by[r.day] || []).push(r);
  const move = (d) => run(async () => {
    cal.at = month ? iso(new Date(Date.UTC(at.getUTCFullYear(), at.getUTCMonth() + d, 1))) : iso(plus(at, 7 * d));
    await view();
  });
  const mode = (m) => btn(m === "month" ? "Month" : "Week", () => { cal.mode = m; run(view); }, cal.mode === m ? "primary" : "");
  const label = month ? nice(cal.at, { month: "long", year: "numeric" })
    : nice(iso(from), { day: "numeric", month: "short" }) + " - " + nice(iso(plus(from, 6)), { day: "numeric", month: "short", year: "numeric" });
  const grid = el("div", { className: "month" + (month ? "" : " week") }, ...wk.map((w) => el("div", { className: "wd" }, WD[w])));
  for (let i = 0; i < n; i++) {
    const d = plus(from, i), s = iso(d);
    const c = el("div", { className: "day" + (month && d.getUTCMonth() !== at.getUTCMonth() ? " out" : "") + (s === meta.today ? " today" : ""),
      onclick: () => run(() => entryForm("", s)) }, el("span", { className: "n" }, month ? String(d.getUTCDate()) : nice(s, { weekday: "short", day: "numeric" })));
    for (const r of by[s] || []) {
      const t = (r.start && !r.continued ? r.start + " " : "") + (r.title || "(no title)");
      c.append(el("button", { type: "button", title: t, className: "ev" + (r.kind === "todo" ? " todo" : "") + (r.done ? " done" : ""),
        onclick: (e) => { e.stopPropagation(); run(() => openRow(r)); } }, t));
    }
    grid.append(c);
  }
  main.append(el("div", { className: "bar" }, el("button", { type: "button", title: "Earlier", onclick: () => move(-1) }, "◀"),
    el("button", { type: "button", title: "Later", onclick: () => move(1) }, "▶"), el("h2", { className: "grow" }, label),
    btn("Today", () => { cal.at = today(); run(view); }), mode("month"), mode("week"),
    btn("New entry", () => run(() => entryForm("", month && cal.at.slice(0, 7) !== today().slice(0, 7) ? cal.at : today())), "primary")), grid);
}

// ---- to-dos ----
let showDone = false, lists = [];
async function todoForm(id, list) {
  const v = await api("GET", "/api/item?kind=todo" + (id ? "&id=" + encodeURIComponent(id) : ""));
  const P = meta.presets, due = (x) => !!x.due;
  form(id ? "To-do" : "New to-do", [
    { key: "title", label: "Title", value: v.title, max: 127 },
    { key: "list", label: "List", value: id ? v.list : list || "", max: 47, hints: lists },
    { key: "priority", label: "Priority", type: "select", value: v.priority, options: [[1, "High"], [2, "Normal"], [3, "Low"]] },
    { key: "due", label: "Date", type: "date", value: v.due },
    { key: "timeKind", label: "Time", type: "select", value: v.timeKind, options: [[0, "No time"], [1, "Done by"], [2, "At"]], when: due },
    { key: "time", label: "", type: "time", value: v.time, when: (x) => x.due && x.timeKind > 0 },
    { key: "remindT", label: "Reminder", type: "select", value: v.timeKind ? v.remind : 0, options: presetOptions("remind", P.remindTimed, v.timeKind ? v.remind : 0, P.remind.length - 1), when: (x) => x.due && x.timeKind > 0 },
    { key: "remindD", label: "Reminder", type: "select", value: v.timeKind ? 0 : v.remind, options: presetOptions("remind", P.remindDay, v.timeKind ? 0 : v.remind, P.remind.length - 1), when: (x) => x.due && !(x.timeKind > 0) },
    { key: "repeat", label: "Repeat", type: "select", value: v.repeat, options: presetOptions("repeat", P.todoRepeat, v.repeat, P.repeat.length - 1), when: due },
    { key: "note", label: "Note", type: "long", value: v.note, max: 511 },
  ], (x) => {
    if (x.due) x.remind = x.timeKind ? x.remindT : x.remindD;
    else if (v.repeat !== P.repeat.length - 1) x.repeat = 0;
    delete x.remindT; delete x.remindD;
    return item({ op: "save", kind: "todo", id: id || "", fields: x });
  }, id && { text: "Delete", ask: "Delete this to-do?", run: () => item({ op: "delete", kind: "todo", id }) });
}
async function todos(main) {
  const all = await api("GET", "/api/items?kind=todo");
  lists = [...new Set(all.map((t) => t.list))].sort((a, b) => a.localeCompare(b));
  main.append(el("div", { className: "bar" }, el("h2", { className: "grow" }, "To-dos"),
    el("label", {}, el("input", { type: "checkbox", checked: showDone, onchange: (e) => { showDone = e.target.checked; run(view); } }), " Show done"),
    btn("New to-do", () => run(() => todoForm("")), "primary")));
  const seen = all.filter((t) => showDone || !t.done);
  if (!seen.length) main.append(el("p", { className: "muted" }, "Nothing to do."));
  const key = (t) => (t.done ? 1 : 0) + (t.due || "9999") + (t.timeKind ? t.time : "24:00") + t.priority;
  for (const l of lists) {
    const mine = seen.filter((t) => t.list === l).sort((a, b) => key(a) < key(b) ? -1 : 1);
    if (!mine.length) continue;
    main.append(el("div", { className: "bar" }, el("h2", { className: "grow" }, l || "Inbox"), btn("Add", () => run(() => todoForm("", l)))),
      el("ul", { className: "rows" }, ...mine.map((t) => el("li", {},
        el("input", { type: "checkbox", checked: t.done, title: "Done", onchange: (e) => run(async () => {
          try { await item({ op: "tick", kind: "todo", id: t.id, done: e.target.checked }); } finally { await view(); }
        }) }),
        el("button", { type: "button", className: "link" + (t.done ? " done" : ""), onclick: () => run(() => todoForm(t.id)) }, (t.priority === 1 ? "! " : "") + (t.title || "(no title)")),
        el("span", { className: !t.done && t.due && t.due < today() ? "late" : "muted" },
          t.due ? nice(t.due, { day: "numeric", month: "short" }) + (t.timeKind ? (t.timeKind === 1 ? " by " : " at ") + t.time : "") + (t.repeat ? " (repeats)" : "") : "")))));
  }
}

// ---- notes, habits ----
function noteForm(n) {
  form(n ? "Note" : "New note", [
    { key: "text", label: "Note", type: "long", value: n ? n.text : "", max: 255 },
    { key: "pinned", label: "On the dashboard", type: "check", value: n ? n.pinned : true },
  ], (x) => item({ op: "save", kind: "note", id: n ? n.id : "", fields: x }),
  n && { text: "Delete", ask: "Delete this note?", run: () => item({ op: "delete", kind: "note", id: n.id }) });
}
async function notes(main) {
  const all = await api("GET", "/api/items?kind=note");
  main.append(el("div", { className: "bar" }, el("h2", { className: "grow" }, "Notes"), btn("New note", () => noteForm(null), "primary")));
  if (!all.length) { main.append(el("p", { className: "muted" }, "No notes yet.")); return; }
  main.append(el("ul", { className: "rows" }, ...all.map((n) => el("li", {},
    btn(n.text, () => noteForm(n), "link"), el("span", { className: "muted" }, n.pinned ? "on the dashboard" : "")))));
}
function habitForm(h) {
  form(h ? "Habit" : "New habit", [
    { key: "name", label: "Name", value: h ? h.name : "", max: 63 },
    { key: "days", label: "Days", type: "days", value: h ? h.days : 127 },
  ], (x) => item({ op: "save", kind: "habit", id: h ? h.id : "", fields: x }),
  h && { text: "Delete", ask: "Delete this habit and its history?", run: () => item({ op: "delete", kind: "habit", id: h.id }) });
}
async function habits(main) {
  const all = await api("GET", "/api/items?kind=habit");
  main.append(el("div", { className: "bar" }, el("h2", { className: "grow" }, "Habits"), btn("New habit", () => habitForm(null), "primary")));
  if (!all.length) { main.append(el("p", { className: "muted" }, "No habits yet.")); return; }
  main.append(el("div", { className: "scroll" }, el("table", { className: "habits" },
    el("thead", {}, el("tr", {}, el("th", {}, "Habit"), ...all[0].last.map(([d]) => el("th", {}, nice(d, { weekday: "short", day: "numeric" }))), el("th", {}, "In a row"))),
    el("tbody", {}, ...all.map((h) => el("tr", {}, el("td", {}, btn(h.name, () => habitForm(h))),
      ...h.last.map(([d, due, done]) => el("td", {}, due || done ? el("input", { type: "checkbox", checked: done, title: h.name + ", " + d, onchange: (e) => run(async () => {
        try { await item({ op: "tick", kind: "habit", id: h.id, on: d, done: e.target.checked }); } finally { await view(); }
      }) }) : "")), el("td", {}, String(h.streak))))))));
}

// ---- documents and sheets: a list of files, one open ----
const path = (p) => "path=" + encodeURIComponent(p);
async function files(dirs, ends) {
  const out = [];
  for (const d of dirs) {
    let j;
    try { j = await api("GET", "/api/list?" + path(d)); } catch (e) { if (dirs[0] === d) throw e; continue; }
    for (const e of j.entries) if (!e.d && ends.some((x) => e.n.toLowerCase().endsWith(x))) out.push({ p: d + "/" + e.n, n: e.n, d, s: e.s, t: e.t });
  }
  return out.sort((a, b) => a.d === b.d ? (a.d === "Journal" ? b.n.localeCompare(a.n) : a.n.localeCompare(b.n)) : dirs.indexOf(a.d) - dirs.indexOf(b.d));
}
const goodName = (n) => /^[^.\s\/\\:*?"<>|][^\/\\:*?"<>|]*$/.test(n) && !/[.\s]$/.test(n) && n.length < 80;
function newName(what, end) {
  const n = (prompt("Name of the new " + what + ":") || "").trim().replace(new RegExp("\\" + end + "$", "i"), "");
  if (!n) return null;
  if (!goodName(n)) { say("That name cannot be used: no / \\ : * ? \" < > |"); return null; }
  return n + end;
}
function fileList(all, open, pick) {
  if (!all.length) return el("p", { className: "muted" }, "Nothing here yet.");
  return el("ul", { className: "rows" }, ...all.map((f) => el("li", { "aria-current": f.p === open ? "true" : null }, btn((f.d === "Journal" ? "Journal: " : "") + f.n, () => pick(f.p), "link"))));
}
// Markdown as far as Word shows it: headings, lists, tasks, quotes, code, bold, italic.
function inline(to, s) {
  for (const p of s.split(/(\*\*[^*]+\*\*|\*[^*\s][^*]*\*|`[^`]+`)/)) {
    if (/^\*\*.+\*\*$/.test(p)) to.append(el("b", {}, p.slice(2, -2)));
    else if (/^\*.+\*$/.test(p)) to.append(el("i", {}, p.slice(1, -1)));
    else if (/^`.+`$/.test(p)) to.append(el("code", {}, p.slice(1, -1)));
    else to.append(p);
  }
  return to;
}
function markdown(text) {
  const out = el("div", { className: "pre" });
  let code = null, list = null, para = null;
  for (const l of text.split(/\r?\n/)) {
    if (/^```/.test(l)) { code = code ? null : out.appendChild(el("pre", {})); list = para = null; continue; }
    if (code) { code.append(l + "\n"); continue; }
    let m;
    if ((m = l.match(/^(#{1,6})\s+(.*)/))) { out.append(inline(el("h" + m[1].length), m[2])); list = para = null; }
    else if ((m = l.match(/^\s*(?:[-*+]|(\d+)[.)])\s+(?:\[([ xX])\]\s+)?(.*)/))) {
      const tag = m[1] ? "ol" : "ul";
      if (!list || list.localName !== tag) list = out.appendChild(el(tag));
      const li = el("li");
      if (m[2] !== undefined) li.append(el("input", { type: "checkbox", checked: m[2] !== " ", disabled: true }), " ");
      list.append(inline(li, m[3]));
      para = null;
    } else if ((m = l.match(/^>\s?(.*)/))) { out.append(inline(el("blockquote"), m[1])); list = para = null; }
    else if (!l.trim()) list = para = null;
    else { if (para) para.append(el("br")); else para = out.appendChild(el("p")); inline(para, l); list = null; }
  }
  return out;
}
let doc = { p: "", preview: false };
async function documents(main) {
  const all = await files(["Documents", "Journal"], [".md", ".markdown", ".txt"]);
  const pick = (p) => run(async () => { if (leave && !leave()) return; doc.p = p; await view(); });
  const right = el("div", { className: "edit" });
  main.append(el("div", { className: "bar" }, el("h2", { className: "grow" }, "Documents"), btn("New document", () => run(async () => {
    if (leave && !leave()) return;
    const n = newName("document", ".md");
    if (!n) return;
    await api("PUT", "/api/file?" + path("Documents/" + n), "\n", true);
    doc.p = "Documents/" + n;
    await view();
  }), "primary")), el("div", { className: "split" }, fileList(all, doc.p, pick), right));
  const f = all.find((x) => x.p === doc.p);
  if (!f) { right.append(el("p", { className: "muted" }, "Choose a document.")); return; }
  if (f.s > 1048576) { right.append(el("p", {}, "This one is over 1 MB: download it with Files.")); return; }
  const was = await api("GET", "/api/file?" + path(f.p), undefined, "text");
  // The browser turns CRLF into LF in a text box: put back what the file had.
  const crlf = /\r\n/.test(was);
  const text = el("textarea", { value: was, spellcheck: true, "aria-label": f.n });
  let saved = text.value;
  const state = el("span", { className: "muted" });
  const save = () => run(async () => {
    const now = text.value;
    await api("PUT", "/api/file?" + path(f.p) + "&replace=1", crlf ? now.replace(/\n/g, "\r\n") : now, true);
    saved = now;
    text.oninput();
  });
  text.oninput = () => { state.textContent = text.value === saved ? "Saved" : "Not saved"; };
  text.oninput();
  let shown = null;
  const flip = btn("Preview", () => {
    if (shown) { shown.replaceWith(text); shown = null; } else { shown = markdown(text.value); text.replaceWith(shown); }
    flip.textContent = shown ? "Edit" : "Preview";
  });
  leave = () => text.value === saved || confirm("Leave without saving " + f.n + "?");
  leave.dirty = () => text.value !== saved;
  leave.save = save;
  right.append(el("div", { className: "bar" }, el("h2", { className: "grow" }, f.n), state, flip, btn("Save", save, "primary")), text);
}
let sheet = "";
async function sheets(main) {
  const all = await files(["Sheets"], [".csv"]);
  const right = el("div", { className: "edit" });
  main.append(el("div", { className: "bar" }, el("h2", { className: "grow" }, "Sheets"), btn("New sheet", () => run(async () => {
    const n = newName("sheet", ".csv");
    if (!n) return;
    await api("POST", "/api/sheet", { path: "Sheets/" + n, new: true });
    sheet = "Sheets/" + n;
    await view();
  }), "primary")), el("div", { className: "split" }, fileList(all, sheet, (p) => { sheet = p; run(view); }), right));
  const f = all.find((x) => x.p === sheet);
  if (!f) { right.append(el("p", { className: "muted" }, "Choose a sheet.")); return; }
  let data = await api("GET", "/api/sheet?" + path(f.p));
  const name = (c) => String.fromCharCode(65 + c);
  const state = el("span", { className: "muted" }, data.readOnly ? "Larger than a sheet: shown, not changed" : "Each cell is saved as you leave it");
  const inputs = new Map();
  let cells = new Map();
  const take = (j) => { data = j; cells = new Map(j.cells.map((x) => [x[0] * 26 + x[1], x])); };
  take(data);
  const paint = (k) => {
    const i = inputs.get(k), c = cells.get(k);
    if (document.activeElement === i) return;
    i.value = c ? c[3] : "";
    i.className = c && c[4] ? "num" : "";
  };
  // One save at a time, in order; what was typed meanwhile goes in the next.
  let waiting = [], busy = false;
  const send = async () => {
    if (busy) return;
    busy = true;
    while (waiting.length) {
      const now = waiting;
      waiting = [];
      state.textContent = "Saving ...";
      try {
        take({ ...data, ...await api("POST", "/api/sheet", { path: f.p, cells: now }) });
        state.textContent = "Saved";
        say("");
        for (const k of inputs.keys()) paint(k);
      } catch (e) { waiting = now.concat(waiting); state.textContent = "Not saved"; say(e.message); break; }
    }
    busy = false;
  };
  const cols = Math.min(26, Math.max(8, data.cols + 2));
  let rows = 0;
  const body = el("tbody");
  const more = (n) => {
    for (n = Math.min(999, n); rows < n; rows++) {
      const r = rows, tr = el("tr", {}, el("th", {}, String(r + 1)));
      for (let c = 0; c < cols; c++) {
        const k = r * 26 + c, i = el("input", { "aria-label": name(c) + (r + 1), readOnly: !!data.readOnly, maxLength: 500 });
        i.onfocus = () => { const x = cells.get(k); i.value = x ? x[2] : ""; };
        i.onblur = () => {
          const x = cells.get(k), v = i.value;
          if (!data.readOnly && v !== (x ? x[2] : "")) {
            cells.set(k, [r, c, v, v, false]);
            waiting.push([r, c, v]);
            send();
          }
          paint(k);
        };
        i.onkeydown = (e) => {
          const go = (dr) => { const t = inputs.get(k + dr * 26); if (t) { e.preventDefault(); t.focus(); } };
          if (e.key === "Enter" || e.key === "ArrowDown") go(1);
          else if (e.key === "ArrowUp") go(-1);
          else if (e.key === "Escape") { const x = cells.get(k); i.value = x ? x[2] : ""; }
        };
        inputs.set(k, i);
        tr.append(el("td", {}, i));
        paint(k);
      }
      body.append(tr);
    }
  };
  more(Math.max(30, data.rows + 10));
  const widths = el("colgroup", {}, el("col", { style: "width:46px" }), ...Array.from({ length: cols }, (_, c) => el("col", { style: "width:" + data.widths[c] + "px" })));
  leave = () => (!waiting.length && !busy) || confirm("The last change is not saved. Leave?");
  leave.dirty = () => waiting.length > 0 || busy;
  leave.save = () => { if (document.activeElement) document.activeElement.blur(); send(); };
  right.append(el("div", { className: "bar" }, el("h2", { className: "grow" }, f.n), state, btn("More rows", () => more(rows + 50))),
    el("div", { className: "scroll grid" }, el("table", {}, widths,
      el("thead", {}, el("tr", {}, el("th"), ...Array.from({ length: cols }, (_, c) => el("th", {}, name(c))))), body)));
}

// ---- backup ----
async function backup(main) {
  const pick = el("input", { type: "file", accept: ".tar", id: "tar" }), info = el("p", { role: "status" });
  const bar = el("progress", { max: 1, value: 0, hidden: true });
  const start = btn("Restore ...", () => {
    const f = pick.files[0];
    if (!f) { info.textContent = "Choose a backup file first."; return; }
    if (!confirm("Replace the calendar, to-dos, notes, habits, other app data, documents, journal, sheets and tracks on the Tab5 with those in " + f.name +
      "?\n\nWhat is there now is kept on the card in folders named \"before restore\". The Tab5 restarts.")) return;
    bar.hidden = false;
    start.disabled = pick.disabled = true;
    const x = new XMLHttpRequest();
    x.open("PUT", "/api/restore");
    x.setRequestHeader("X-HB", "1");
    x.upload.onprogress = (e) => { bar.value = e.loaded / (f.size || 1); info.textContent = e.loaded < f.size ? "Sending ..." : "Checking ..."; };
    const over = (t) => { info.textContent = t; bar.hidden = true; start.disabled = pick.disabled = false; };
    x.onload = () => {
      let j = {};
      try { j = JSON.parse(x.responseText); } catch (e) { }
      if (x.status === 200) { over("Restored. The Tab5 restarts now: start Web desk there again to go on."); start.disabled = true; }
      else over("Nothing was changed. " + (j.error || "The Tab5 refused (" + x.status + ")"));
    };
    x.onerror = () => over("Nothing was changed: the connection broke.");
    x.send(f);
  });
  main.append(el("div", { className: "bar" }, el("h2", {}, "Backup")),
    el("p", {}, "One file with the calendar, to-dos, notes, habits and other app data, documents, journal, sheets and tracks. Maps, music, pictures and recordings are not in it: copy those with Files. Wi-Fi passwords are not in it either."),
    el("div", { className: "bar" }, el("a", { href: "/api/backup", className: "button" }, "Download a backup")),
    el("div", { className: "bar" }, el("h2", {}, "Restore")),
    el("p", {}, "Puts a backup in the place of what is on the Tab5. Nothing is deleted: what was there is kept in folders named \"before restore\"."),
    el("div", { className: "bar" }, el("label", { htmlFor: "tar" }, "Backup file"), pick, start), bar, info);
}

// ---- the frame ----
const VIEWS = { calendar: ["Calendar", calendar], todos: ["To-dos", todos], notes: ["Notes", notes], habits: ["Habits", habits],
  documents: ["Documents", documents], sheets: ["Sheets", sheets], backup: ["Backup", backup] };
let current = "calendar", turn = 0;
async function view() {
  const mine = ++turn;  // a slower answer for a view already left is dropped
  const main = el("main", { id: "main" });
  const before = leave;
  leave = null;
  try { await VIEWS[current][1](main); } catch (e) { if (mine === turn) leave = before; throw e; }
  if (mine !== turn) return;
  $("main").replaceWith(main);
  for (const a of $("tabs").children) if (a.hash === "#" + current) a.setAttribute("aria-current", "page"); else a.removeAttribute("aria-current");
}
function go(name) {
  if (leave && !leave()) return;
  leave = null;
  current = name;
  history.replaceState(null, "", "#" + name);
  run(view);
}
function login() {
  $("desk").hidden = true;
  if ($("dlg").open) $("dlg").close();
  $("login").hidden = false;
  $("code").focus();
}
async function start() {
  meta = await api("GET", "/api/meta");
  $("login").hidden = true;
  $("desk").hidden = false;
  current = VIEWS[location.hash.slice(1)] ? location.hash.slice(1) : "calendar";
  await run(view);
  if (!meta.card) say("There is no card in the Tab5: nothing can be saved.");
  else if (meta.readOnly) say("Some data is from a newer firmware: it is shown, not changed.");
}
for (const [k, [name]] of Object.entries(VIEWS)) $("tabs").append(el("a", { href: "#" + k, onclick: (e) => { e.preventDefault(); go(k); } }, name));
$("tabs").append(el("a", { href: "/files" }, "Files"));
$("lock").onclick = () => run(async () => {
  if (leave && !leave()) return;
  leave = null;
  await api("POST", "/api/lock");
  $("main").replaceChildren();
  login();
});
$("loginForm").onsubmit = async (e) => {
  e.preventDefault();
  $("loginErr").textContent = "";
  try {
    await api("POST", "/api/login", "code=" + encodeURIComponent($("code").value), true);
    $("code").value = "";
    await start();
  } catch (err) { $("loginErr").textContent = err.message; }
};
window.onbeforeunload = () => leave && leave.dirty && leave.dirty() ? "Not saved" : undefined;
document.addEventListener("keydown", (e) => {
  if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "s") {
    e.preventDefault();
    const f = $("dlg").open && $("dlg").querySelector("form");
    if (f) f.requestSubmit(); else if (leave && leave.save) leave.save();
  }
});
start().catch((e) => { if ($("login").hidden) { login(); $("loginErr").textContent = e.message; } });
