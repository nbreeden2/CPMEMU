/* app.js - CPMEMU profile editor UI (PROFILE_EDITOR.md sections 10.2-10.3).
 *
 * Everything about the hardware comes from /api/schema (cpmemu
 * --dump-schema) and every check from /api/validate (cpmemu --dry-run).
 * Edits stay in the browser until Save; each one triggers a debounced
 * validate so the port map and problems are always the real parser's. */
"use strict";

/* ---- Small DOM helper ---------------------------------------------------- */

function h(tag, attrs, ...kids) {
  const el = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs || {})) {
    if (v === undefined || v === null || v === false) continue;
    if (k === "class") el.className = v;
    else if (k === "text") el.textContent = v;
    else if (k.startsWith("on")) el.addEventListener(k.slice(2), v);
    else if (v === true) el.setAttribute(k, "");
    else el.setAttribute(k, v);
  }
  for (const kid of kids.flat()) {
    if (kid === null || kid === undefined || kid === false) continue;
    el.append(kid instanceof Node ? kid : document.createTextNode(String(kid)));
  }
  return el;
}
const $ = (s) => document.querySelector(s);
const hex2 = (n) => n.toString(16).toUpperCase().padStart(2, "0");
const hex4 = (n) => n.toString(16).toUpperCase().padStart(4, "0");
const truthy = (v) => /^(on|yes|true|1)$/i.test(v || "");
const baseName = (p) => (p || "").split(/[\\/]/).pop();

async function api(path, body) {
  const r = await fetch(path, body === undefined ? {} : {
    method: "POST", headers: { "Content-Type": "application/json" },
    body: JSON.stringify(body) });
  let data = null;
  try { data = await r.json(); } catch { data = { error: `HTTP ${r.status}` }; }
  return { status: r.status, data };
}

/* ---- State --------------------------------------------------------------- */

const S = {
  schema: null,
  cardById: new Map(),
  keyIndex: new Map(),     // full key -> {card, inst, def}
  instCard: new Map(),     // instance name -> card
  host: null,
  fileCache: {},           // kind -> files
  profiles: [],
  name: null,
  saved: null,             // profile model as saved on disk
  savedKeys: new Map(),    // key -> {value, file, line}
  edits: new Map(),        // key -> {op, key, value}
  preview: null,           // last /api/validate result
  validating: false,
  seq: 0,
  sel: null,               // {card, inst}
  tab: "ports",
  srcFile: null,
  srcLine: null,
};

/* Cards on the backplane, grouped. Presentation only; every fact about
 * the cards themselves comes from the schema. */
const GROUPS = [
  ["System", ["SYSTEM"]],
  ["Serial", ["SIO2", "SIO88", "TUART", "SIO"]],
  ["Disk", ["FIF", "DCDD", "CFDC", "TARBELL", "WDI", "DISKVIEW"]],
  ["Graphics, sound and I/O", ["DAZZLER", "SDI", "VIO", "VDM", "CUTS", "D7A", "SOUND", "SOUND_MIDI", "APU", "PTR300"]],
  ["Front panel, memory and clock", ["CPA", "CROMEMCO_BANK", "MMU", "RTC"]],
];

const keyName = (tpl, inst) => tpl.includes("@") ? tpl.replace("@", inst) : tpl;

function indexSchema(schema) {
  S.schema = schema;
  for (const c of schema.cards) {
    S.cardById.set(c.id, c);
    for (const i of c.instances) S.instCard.set(i.name, c);
    for (const k of c.keys)
      for (const i of k.per_instance ? c.instances : [c.instances[0]])
        S.keyIndex.set(keyName(k.key, i.name), { card: c, inst: i.name, def: k });
  }
}

/* The value a key has now: a pending edit, else what is saved; undefined
 * = not set (the default applies). */
function value(key) {
  const e = S.edits.get(key);
  if (e) return e.op === "remove" ? undefined : e.value;
  return S.savedKeys.get(key)?.value;
}

function setValue(key, v, quiet) {
  const saved = S.savedKeys.get(key);
  if (v === undefined || v === "") {
    if (saved) S.edits.set(key, { op: "remove", key });
    else S.edits.delete(key);
  } else if (saved && saved.value === v) {
    S.edits.delete(key);
  } else {
    S.edits.set(key, { op: "set", key, value: v });
  }
  if (!quiet) changed();
}

/* ---- Fitting and removing cards ------------------------------------------ */

const OFF = /^(off|no|false|0|none|disabled)$/i;

/* Is a card's enable value "fitted"? A bool key is on when true - or, in
 * the older TU-ART form, when it holds a backend that isn't off. An enum
 * key (FIF) is on unless it says off. */
function isOnValue(def, v) {
  if (v === undefined) return def.type === "bool" ? truthy(def.default) : false;
  return def.type === "bool" ? truthy(v) || !OFF.test(v) : !OFF.test(v);
}

/* How many lines (in any file of the profile, as saved) set this key. */
function definitions(key) {
  let n = 0;
  for (const f of S.saved?.files || [])
    for (const l of f.lines) if (l.key === key) n++;
  return n;
}

const lastOn = new Map();       // FIF's backend before it was switched off

/* Fit or remove card instance `inst`. Fitting writes "on" (FIF: its
 * previous backend, else the first non-off choice) plus the instance's
 * starting values from the schema for keys not yet set. Removing deletes
 * the enable line - all cards default to off - except when another file
 * of the profile also sets the key (then "off", so it can't switch the
 * card back on), or when the file already said off (the edit is dropped). */
function setEnabled(card, inst, on) {
  const ek = enableKeyOf(card);
  const key = keyName(ek.key, inst);
  if (on) {
    const v = ek.type === "enum" ? (lastOn.get(key) || ek.choices.find((c) => !OFF.test(c))) : "on";
    setValue(key, v, true);
    const start = card.instances.find((i) => i.name === inst)?.start || {};
    for (const [k, sv] of Object.entries(start))
      if (value(k) === undefined) setValue(k, sv, true);
  } else {
    const cur = value(key);
    if (ek.type === "enum" && cur !== undefined && !OFF.test(cur)) lastOn.set(key, cur);
    const saved = S.savedKeys.get(key);
    if (saved && !isOnValue(ek, saved.value)) S.edits.delete(key);
    else if (definitions(key) > 1) setValue(key, "off", true);
    else setValue(key, undefined, true);
  }
  changed();
  if (S.sel?.inst === inst) renderCard();
}

function changed() {
  renderBar();
  renderBackplane();
  scheduleValidate();
}

/* ---- Card facts ------------------------------------------------------------ */

/* The key that sets the card's port base: a hex byte named ..._BASE or
 * ..._PORT (VDM_PORT; VDM_BASE and VIO_BASE are memory addresses). */
function baseKeyOf(card) {
  return card.keys.find((k) => k.type === "hex8" && /_(BASE|PORT)$/.test(k.key) &&
                               !k.flags.includes("alias"));
}

const isBaseKey = (card, def) => baseKeyOf(card)?.key === def.key;

function baseOf(card, inst) {
  const bk = baseKeyOf(card);
  if (bk) {
    const v = value(keyName(bk.key, inst));
    if (v !== undefined && /^(0x)?[0-9a-f]{1,2}$/i.test(v)) return parseInt(v.replace(/^0x/i, ""), 16);
  }
  const d = card.instances.find((i) => i.name === inst)?.base_default;
  return d ? parseInt(d, 16) : null;
}

function portsOf(card, inst, base) {
  if (base === null || !card.ports.length) return [];
  const out = [];
  for (const r of card.ports) {
    if (r.optional) continue;
    if (r.instances && !r.instances.includes(inst)) continue;
    for (let k = 0; k < r.count; k++) out.push((base + parseInt(r.offset, 16) + k) & 0xff);
  }
  return out.sort((a, b) => a - b);
}

function ranges(ports) {
  const out = [];
  for (let i = 0; i < ports.length; i++) {
    let j = i;
    while (j + 1 < ports.length && ports[j + 1] === ports[j] + 1) j++;
    out.push(j > i ? `${hex2(ports[i])}-${hex2(ports[j])}` : hex2(ports[i]));
    i = j;
  }
  return out.join(" ");
}

function enableKeyOf(card) {
  return card.keys.find((k) => k.flags.includes("enable"));
}

function installed(inst) {
  return !!S.preview?.dryrun?.cards?.some((c) => c.instance === inst);
}

/* Why this profile can't use a card at all (the dry-run's "blocked" list,
 * e.g. DISKVIEW with FIF = fdcserver), or undefined. */
function blockedReason(card) {
  return S.preview?.dryrun?.blocked?.find((b) => b.card === card.id && !b.key)?.reason;
}

/* The same for one switch on a card (FIF_TIMING with FIF = fdcserver). */
function blockedKeyReason(key) {
  return S.preview?.dryrun?.blocked?.find((b) => b.key === key)?.reason;
}

/* ---- Top bar --------------------------------------------------------------- */

function renderBar() {
  const n = S.edits.size;
  $("#btn-save").disabled = !n || !S.name;
  $("#btn-revert").disabled = !n;
  const st = $("#status");
  st.replaceChildren();
  if (n) st.append(h("span", { class: "muted" }, `${n} unsaved change${n > 1 ? "s" : ""}`));
  const d = S.preview?.dryrun;
  if (S.validating) st.append(h("span", { class: "pill busy" }, "Checking..."));
  else if (d) {
    const e = d.errors.length, w = d.warnings.length;
    if (d.exit_code === 0)
      st.append(h("span", { class: `pill ${w ? "warn" : "ok"}` },
        w ? `Starts, ${w} warning${w > 1 ? "s" : ""}` : "Starts OK"));
    else st.append(h("span", { class: "pill bad" }, `${e || 1} error${e > 1 ? "s" : ""}: won't start`));
  }
}

function banner(text, kind, actions) {
  const b = $("#banner");
  if (!text) { b.hidden = true; return; }
  b.className = `banner ${kind || ""}`;
  b.replaceChildren(h("span", {}, text), ...(actions || []),
    h("button", { class: "link", onclick: () => banner(null) }, "Dismiss"));
  b.hidden = false;
}

/* ---- Backplane ----------------------------------------------------------- */

function renderBackplane() {
  const box = $("#slots");
  const onlyOn = $("#only-on").checked;
  box.replaceChildren();
  if (!S.schema || !S.name) return;
  const listed = new Set(GROUPS.flatMap((g) => g[1]));
  const groups = GROUPS.concat([["Other", S.schema.cards.map((c) => c.id).filter((id) => !listed.has(id))]]);
  for (const [title, ids] of groups) {
    const slots = [];
    for (const id of ids) {
      const card = S.cardById.get(id);
      if (!card) continue;
      for (const i of card.instances) {
        const s = slot(card, i.name);
        const isOn = s.dataset.on === "1";
        const isSel = S.sel?.inst === i.name;
        if (onlyOn && !isOn && !isSel && id !== "SYSTEM") continue;
        slots.push(s);
      }
    }
    if (slots.length) box.append(h("div", { class: "group" }, title), ...slots);
  }
}

function slot(card, inst) {
  const ek = enableKeyOf(card);
  const key = ek ? keyName(ek.key, inst) : null;
  const inn = installed(inst);
  let ctl = h("span", { class: `dot ${inn ? "on" : ""}`, title: inn ? "Fitted" : "Not fitted" });
  const on = ek ? isOnValue(ek, value(key)) : false;
  if (ek && (ek.type === "bool" || ek.type === "enum")) {
    const box = h("input", { type: "checkbox", "aria-label": `${inst} fitted`,
      onclick: (e) => e.stopPropagation(),
      onchange: (e) => setEnabled(card, inst, e.target.checked) });
    box.checked = on;
    const why = blockedReason(card);
    box.disabled = !!why && !on;          /* still switchable off */
    ctl = h("label", { class: `switch ${box.disabled ? "disabled" : ""}`,
      title: why ? `Can't be used in this profile: ${why}` : `Fit this card: ${on ? "on" : "off"}` }, box, h("span"));
  }
  const base = baseOf(card, inst);
  const ports = ranges(portsOf(card, inst, base));
  const multi = card.instances.length > 1;
  const sub = card.id === "SYSTEM" ? "CPU, ROM, boot, control port"
    : [card.maker !== "emulator" ? card.maker : null,
       ports ? `ports ${ports}` : (base === null && card.ports.length ? "no address set" : null)]
      .filter(Boolean).join(" · ");
  const unverified = !card.verified && card.maker !== "emulator" && card.id !== "SYSTEM";
  const el = h("div", { class: `slot ${S.sel?.inst === inst ? "sel" : ""}`, tabindex: "0",
      "data-inst": inst,
      role: "button", "data-on": inn || on ? "1" : "0",
      onclick: () => select(card, inst),
      onkeydown: (e) => { if (e.key === "Enter" || e.key === " ") { e.preventDefault(); select(card, inst); } } },
    ctl,
    h("span", { class: "name" }, multi ? inst : card.title,
      unverified ? h("span", { class: "tag", title: "Hardware facts not yet checked against a real board" }, "unverified") : null),
    h("span", { class: "muted small" }, multi
      ? card.title.replace(/ serial$/, "").replace(new RegExp(`^${card.maker} `), "") : ""),
    h("span", { class: "sub" }, sub));
  return el;
}

function select(card, inst) {
  S.sel = { card: card.id, inst };
  renderBackplane();
  renderCard();
}

/* ---- Card panel ------------------------------------------------------------ */

function renderCard() {
  const box = $("#card");
  box.replaceChildren();
  if (!S.sel) { box.append(h("p", { class: "muted" }, "Pick a card on the backplane.")); return; }
  const card = S.cardById.get(S.sel.card), inst = S.sel.inst;
  const base = baseOf(card, inst);
  const ports = ranges(portsOf(card, inst, base));
  const decodeText = { block16: "decodes a 16-port block", block8: "decodes an 8-port block",
    block4: "decodes a 4-port block", full: "decodes only its own ports", none: "" }[card.decode];
  box.append(
    h("div", { class: "card-title" },
      h("h2", {}, card.instances.length > 1 ? `${inst} - ${card.title}` : card.title),
      h("span", { class: "muted" }, card.maker !== "emulator" ? card.maker : "emulator only")),
    h("p", { class: "facts" }, [ports ? `Ports ${ports}` : null, decodeText,
      card.verified ? `checked: ${card.verified}` : null].filter(Boolean).join(" · ")));
  if (card.notes) box.append(h("p", { class: "note" }, card.notes));
  const why = blockedReason(card);
  if (why) box.append(h("p", { class: "note warn" }, `Can't be used in this profile: ${why}.`));
  for (const c of companionsOf(inst)) box.append(companionBox(c));
  box.dataset.comp = companionSig(inst);

  const rows = h("div", { class: "keys" });
  for (const k of card.keys) {
    if (k.flags.includes("alias")) continue;
    if (k.per_instance || card.instances[0].name === inst) rows.append(keyRow(card, inst, k));
  }
  if (card.id === "SYSTEM") {
    const unknown = [...S.savedKeys.keys()].filter((k) => !S.keyIndex.has(k));
    if (unknown.length) {
      rows.append(h("h2", { style: "margin-top:8px" }, "Keys cpmemu doesn't know"),
        h("p", { class: "key-help" }, "Kept as written. cpmemu reports each as an error, so the profile won't start until they are fixed or removed."));
      for (const u of unknown)
        rows.append(keyRow(card, inst, { key: u, type: "string", default: null, flags: [],
          help: "Unknown key.", per_instance: false }));
    }
  }
  box.append(rows);
}

/* ---- Companion programs (COMPANIONS.md section 9) ------------------------- */

/* The companions of a card instance, from the last dry-run: those whose
 * _AUTOSTART key is the instance's own (DAZZLER_AUTOSTART) or one of its
 * channels' (SIO2_CHB_AUTOSTART). */
function companionsOf(inst) {
  const all = S.preview?.dryrun?.companions || [];
  const re = new RegExp(`^${inst}_(CH[AB]_)?AUTOSTART$`, "i");
  return all.filter((c) => re.test(c.autostart_key || ""));
}

function companionByKey(key) {
  return (S.preview?.dryrun?.companions || []).find((c) => c.autostart_key === key);
}

function companionBox(c) {
  const name = c.program || c.id.toLowerCase();
  const what = c.channel ? `${name} on ${c.channel}` : name;
  const status = !c.startable ? c.reason
    : c.autostart ? "cpmemu starts it"
    : `cpmemu does not start it: start it yourself, or switch "Start ${c.program || c.id.toLowerCase()} with cpmemu" on`;
  const cmdText = c.command && c.args ? c.command : null;
  const kids = [h("div", { class: "comp-head" }, h("b", {}, "Companion: "), what,
    h("span", { class: `muted small` }, ` - ${status}`))];
  if (cmdText) {
    const code = h("code", { class: "comp-cmd", title: "Run this in the folder that holds cpmemu.exe" }, cmdText);
    const copy = h("button", { class: "link", type: "button", "aria-label": `Copy the ${name} command`,
      onclick: async () => {
        try { await navigator.clipboard.writeText(cmdText); copy.textContent = "Copied"; }
        catch { copy.textContent = "Select and copy"; }
        setTimeout(() => { copy.textContent = "Copy"; }, 1500);
      } }, "Copy");
    kids.push(h("div", { class: "ctl" }, code, copy));
  }
  return h("div", { class: "companion", "data-key": c.autostart_key }, kids);
}

function keyRow(card, inst, def) {
  const key = keyName(def.key, inst);
  const saved = S.savedKeys.get(key);
  const top = S.saved?.files[0]?.file;
  const alias = card.keys.filter((k) => k.alias_of === def.key).map((k) => k.key);
  const row = h("div", { class: "key", id: `key-${key}` },
    h("div", { class: "key-head" },
      h("code", {}, key),
      saved && saved.file !== top ? h("span", { class: "where", title: "Set in an INCLUDEd file; saved there" }, `in ${saved.file}`) : null,
      S.edits.has(key) ? h("span", { class: "changed" }, "unsaved") : null),
    h("div", { class: "key-help" }, def.help, alias.length ? ` (also accepted: ${alias.join(", ")})` : ""),
    control(card, inst, def, key));
  return row;
}

/* A key with no default whose absence switches something off (the
 * Dazzler's DAZZLER_DISPLAY, the SDI's SDI_HOST: no display): say it is
 * not set, and offer the value cpmemu's schema suggests. */
function suggestBtn(suggest, commit) {
  return h("span", {},
    h("span", { class: "unset" }, "not set: the card has no display"),
    h("button", { class: "link", type: "button", title: `Set it to ${suggest}`,
      onclick: () => commit(suggest) }, `Use ${suggest}`));
}

function resetBtn(key) {
  return value(key) !== undefined
    ? h("button", { class: "link", type: "button", title: "Remove the key; the default applies",
        onclick: () => { setValue(key, undefined); renderCard(); } }, "Use default")
    : h("span", { class: "unset" }, "default");
}

function control(card, inst, def, key) {
  const v = value(key);
  const dflt = def.default ?? (def.per_instance && isBaseKey(card, def)
    ? card.instances.find((i) => i.name === inst)?.base_default : null);
  const commit = (x) => { setValue(key, x); renderCard(); };
  const wrap = (...els) => h("div", { class: "ctl" }, ...els,
    def.suggest && dflt == null && v === undefined ? suggestBtn(def.suggest, commit) : resetBtn(key));

  switch (def.type) {
    case "bool": {
      if (/_AUTOSTART$/.test(key)) return autostartControl(card, inst, key, v, dflt, commit, wrap);
      const fit = def.flags.includes("enable");
      const on = fit ? isOnValue(def, v) : truthy(v ?? dflt);
      const box = h("input", { type: "checkbox", "aria-label": fit ? `Fit this card (${key})` : key,
        onchange: (e) => fit ? setEnabled(card, inst, e.target.checked)
                             : commit(e.target.checked ? "on" : "off") });
      box.checked = on;
      const why = fit ? blockedReason(card) : blockedKeyReason(key);
      const blocked = !!why && !on;         /* still switchable off */
      box.disabled = blocked;
      return wrap(switchRow(fit ? "Fit this card" : `Turn ${key} on`, box, on, blocked),
        !fit && why ? h("span", { class: "muted small" }, ` (not used: ${why})`) : null,
        fit && v !== undefined && !/^(on|off|yes|no|true|false|1|0)$/i.test(v)
          ? h("span", { class: "muted small" }, ` (older form: ${v})`) : null);
    }
    case "enum":
      return wrap(selectOf(def.choices, v, dflt, commit));
    case "hex8":
    case "hex16":
      if (isBaseKey(card, def) && card.base_choices)
        return wrap(selectOf(card.base_choices, v && v.toUpperCase().replace(/^0X/, "").padStart(2, "0"), dflt, commit));
      return wrap(hexInput(def, v, dflt, card, commit));
    case "int": {
      const inp = h("input", { type: "number", class: "short", min: def.min, max: def.max,
        value: v ?? "", placeholder: dflt ?? "", "aria-label": key,
        list: /_BAUD$/.test(key) ? "bauds" : null,
        onchange: (e) => { if (e.target.checkValidity()) commit(e.target.value.trim()); } });
      return wrap(inp, h("span", { class: "muted small" }, `${def.min}-${def.max}`));
    }
    case "hostport": {
      const [hh, pp] = (v || "").split(/:(?=\d+$)/);
      const [dh, dp] = (dflt ?? def.suggest ?? "").split(/:(?=\d+$)/);
      const host = h("input", { value: hh || "", placeholder: dh || "host", "aria-label": `${key} host` });
      const port = h("input", { type: "number", class: "short", min: 1, max: 65535,
        value: pp || "", placeholder: dp || "port", "aria-label": `${key} port` });
      const go = () => {
        if (!host.value.trim() && !port.value) return commit(undefined);
        if (host.value.trim() && port.value && port.checkValidity()) commit(`${host.value.trim()}:${port.value}`);
      };
      host.onchange = go; port.onchange = go;
      return wrap(host, h("span", {}, ":"), port);
    }
    case "drives": {
      const set = new Set((v || "").toUpperCase().split(/[\s,]+/).filter(Boolean));
      const boxes = ["A", "B", "C", "D"].map((d) => {
        const b = h("input", { type: "checkbox", "aria-label": `drive ${d}` });
        b.checked = set.has(d);
        b.onchange = () => {
          const on = boxes.filter((x) => x.firstChild.checked).map((x) => x.lastChild.textContent);
          commit(on.length ? on.join(",") : undefined);
        };
        return h("label", {}, b, h("span", {}, d));
      });
      return wrap(h("span", { class: "drives" }, boxes));
    }
    case "backend":
      return backendControl(key, v, dflt, commit);
    default:
      return wrap(textInput(key, v, dflt ?? def.suggest, commit), pickerFor(key, commit));
  }
}

/* Every switch reads the same way: a fixed label saying what the switch
 * does (it never changes), the switch, then its state, "on" or "off".
 * Green = on = the label happens. */
function switchRow(label, box, on, disabled) {
  return h("span", { class: "switch-row" },
    h("span", { class: "switch-label" }, label),
    h("label", { class: `switch ${disabled ? "disabled" : ""}` }, box, h("span")),
    h("span", { class: "switch-state" }, on ? "on" : "off"));
}

/* "Start <program> with cpmemu": greyed out with the reason when cpmemu
 * couldn't start the companion - unless it is already on, so it can be
 * switched off (cpmemu's dry-run warns about it meanwhile). */
function autostartControl(card, inst, key, v, dflt, commit, wrap) {
  const on = truthy(v ?? dflt);
  const c = companionByKey(key);
  /* The one thing stopping it may be an unset key the schema has a
   * suggestion for (DAZZLER_DISPLAY): then switching on sets that too. */
  const fix = c && !c.startable ? card.keys
    .filter((k) => k.suggest && k.default == null && !k.flags.includes("alias"))
    .map((k) => ({ key: keyName(k.key, inst), value: k.suggest }))
    .find((k) => value(k.key) === undefined && c.reason.includes(k.key)) : null;
  const blocked = c && !c.startable && !fix;
  const prog = c ? (c.program || c.id.toLowerCase()) : "its companion program";
  const label = `Start ${prog} with cpmemu`;
  const box = h("input", { type: "checkbox", "aria-label": label, disabled: blocked && !on,
    onchange: (e) => {
      if (e.target.checked && fix) setValue(fix.key, fix.value, true);
      commit(e.target.checked ? "on" : "off");
    } });
  box.checked = on;
  return wrap(switchRow(label, box, on, blocked && !on),
    blocked ? h("span", { class: "muted small" }, ` (can't start: ${c.reason})`)
    : fix && !on ? h("span", { class: "muted small" }, ` (switching it on also sets ${fix.key} = ${fix.value})`)
    : null);
}

function selectOf(choices, v, dflt, commit) {
  const sel = h("select", { onchange: (e) => commit(e.target.value || undefined) },
    h("option", { value: "" }, dflt ? `(default: ${dflt})` : "(not set)"),
    choices.map((c) => h("option", { value: c }, c)));
  if (v !== undefined && !choices.includes(v)) sel.append(h("option", { value: v }, `${v} (as written)`));
  sel.value = v ?? "";
  return sel;
}

function hexInput(def, v, dflt, card, commit) {
  const inp = h("input", { class: "short mono", value: v ?? "", placeholder: dflt ?? "",
    pattern: "(0[xX])?[0-9A-Fa-f]{1,4}", "aria-label": def.key });
  inp.onchange = () => {
    const t = inp.value.trim();
    if (!t) return commit(undefined);
    const n = parseInt(t.replace(/^0x/i, ""), 16);
    let bad = !/^(0x)?[0-9a-f]{1,4}$/i.test(t) || n < def.min || n > def.max;
    if (!bad && isBaseKey(card, def) && card.base_step > 1 && n % card.base_step) bad = true;
    inp.setCustomValidity(bad ? "Not a value this setting can take" : "");
    if (bad) inp.reportValidity(); else commit(t.toUpperCase().replace(/^0X/, ""));
  };
  return h("span", {}, inp, h("span", { class: "muted small" },
    ` hex ${def.type === "hex8" ? `${hex2(def.min)}-${hex2(def.max)}` : "0000-FFFF"}` +
    (isBaseKey(card, def) && card.base_step > 1 ? `, multiple of ${hex2(card.base_step)}` : "")));
}

function textInput(key, v, dflt, commit) {
  return h("input", { value: v ?? "", placeholder: dflt ?? "", "aria-label": key, spellcheck: "false",
    onchange: (e) => commit(e.target.value.trim() || undefined) });
}

/* File pickers for the keys that name files (10.3): ROMs, diskmaps, disk
 * images. CFDC drive keys take a bare file name in CFDC_DISKS_DIR. */
function pickerFor(key, commit) {
  let kind = null, cfdc = false;
  if (key === "ROM") kind = "rom";
  else if (key === "FIF_DISKMAP") kind = "diskmap";
  else if (/^DCDD_DRIVE_[A-D]$/.test(key)) kind = "disk";
  else if (/^CFDC_DRIVE_[A-D]$/.test(key)) { kind = "disk"; cfdc = true; }
  else if (key === "SOUND_CART") kind = "cart";
  if (!kind) return null;
  const sel = h("select", { "aria-label": `Pick a file for ${key}` }, h("option", { value: "" }, "Pick..."));
  /* Filled as soon as it is drawn, not on focus: a click opens the list
   * at once, and Chrome doesn't redraw an open list when options arrive
   * later, so a focus-time fetch showed an empty "Pick...". */
  filesOf(kind).then((files) => {
    const dir = (value("CFDC_DISKS_DIR") || "").replace(/\\/g, "/").replace(/\/+$/, "").toLowerCase();
    for (const f of files) {
      let label = f.path, val = f.path;
      if (cfdc) {
        const fp = f.path.replace(/\\/g, "/");
        const d = fp.slice(0, fp.lastIndexOf("/")).toLowerCase();
        if (dir && d !== dir) continue;
        val = baseName(f.path);
        label = val;
      }
      if (f.first) label += `  (${f.first}-${f.last})`;
      if (f.format) label += `  - ${f.format}`;
      sel.append(h("option", { value: val }, label));
    }
    if (sel.options.length === 1) sel.append(h("option", { value: "", disabled: true }, "(none found)"));
  });
  sel.onchange = () => { if (sel.value) commit(sel.value); };
  return sel;
}

/* One fetch per kind: the cache holds the promise, so the four
 * CFDC_DRIVE pickers drawn together share it. */
function filesOf(kind) {
  if (!S.fileCache[kind])
    S.fileCache[kind] = api(`/api/files?kind=${kind}`)
      .then(({ status, data }) => status === 200 ? data.files : [])
      .catch(() => { delete S.fileCache[kind]; return []; });
  return S.fileCache[kind];
}

/* ---- Serial backend form (10.3) --------------------------------------------- */

function parseBackend(s) {
  if (s === undefined || s === "") return { kind: "" };
  if (/^(off|none|disabled)$/i.test(s)) return { kind: "off" };
  if (/^cmd$/i.test(s)) return { kind: "cmd" };
  let m;
  if ((m = /^tcp-listen:(\d+)$/i.exec(s))) return { kind: "tcp-listen", port: m[1] };
  if ((m = /^tcp:(.+):(\d+)$/i.exec(s))) return { kind: "tcp", host: m[1], port: m[2] };
  if ((m = /^com:(COM\d+|\/dev\/[^:,]+)(?::(\d+)(?:,([5-8][NEOMS][12]))?)?$/i.exec(s)))
    return { kind: "com", com: m[1].startsWith("/") ? m[1] : m[1].toUpperCase(), baud: m[2] || "", dps: m[3] || "" };
  if ((m = /^modem:(.*)$/i.exec(s))) return { kind: "modem", opts: m[1] };
  if ((m = /^file:(.+)$/i.exec(s))) return { kind: "file", path: m[1] };
  if ((m = /^midi:(\d*)$/i.exec(s))) return { kind: "midi", index: m[1] };
  return { kind: "raw", raw: s };
}

function buildBackend(b) {
  switch (b.kind) {
    case "": return undefined;
    case "off": case "cmd": return b.kind;
    case "tcp-listen": return b.port ? `tcp-listen:${b.port}` : null;
    case "tcp": return b.host && b.port ? `tcp:${b.host}:${b.port}` : null;
    case "com": return b.com ? `com:${b.com}${b.baud ? `:${b.baud}${b.dps ? `,${b.dps}` : ""}` : ""}` : null;
    case "modem": return `modem:${b.opts || ""}`;
    case "file": return b.path ? `file:${b.path}` : null;
    case "midi": return `midi:${b.index || ""}`;
    default: return b.raw || null;
  }
}

const BACKENDS = [["cmd", "the cpmemu window"], ["tcp-listen", "listen on a TCP port"],
  ["tcp", "connect to host:port"], ["com", "a host serial port"], ["modem", "Hayes modem"],
  ["file", "write to a file"], ["midi", "a host MIDI device"], ["off", "nothing"],
  ["raw", "as written"]];

function backendControl(key, v, dflt, commit) {
  const b = parseBackend(v);
  const box = h("div", { class: "ctl" });
  const push = () => { const s = buildBackend(b); if (s !== null) commit(s); };
  const field = (prop, attrs) => {
    const inp = h("input", Object.assign({ value: b[prop] || "", spellcheck: "false" }, attrs));
    inp.onchange = () => { if (!inp.checkValidity()) return inp.reportValidity(); b[prop] = inp.value.trim(); push(); };
    return inp;
  };
  const kind = h("select", { "aria-label": `${key} backend` },
    h("option", { value: "" }, dflt ? `(default: ${dflt})` : "(not set)"),
    BACKENDS.filter(([k]) => k !== "raw" || b.kind === "raw").map(([k, t]) => h("option", { value: k }, `${k} - ${t}`)));
  kind.value = b.kind;
  kind.onchange = () => {
    const k = kind.value;
    Object.keys(b).forEach((p) => delete b[p]);
    b.kind = k;
    if (k === "" || k === "cmd" || k === "off" || k === "modem" || k === "midi") push();
    else renderBackendFields();
  };
  const fields = h("span", { class: "ctl" });
  function renderBackendFields() {
    fields.replaceChildren();
    if (b.kind === "tcp-listen") fields.append(field("port", { type: "number", class: "short", min: 1, max: 65535, placeholder: "port", "aria-label": "TCP port" }));
    if (b.kind === "tcp") fields.append(field("host", { placeholder: "host", "aria-label": "host" }), ":",
      field("port", { type: "number", class: "short", min: 1, max: 65535, placeholder: "port", "aria-label": "TCP port" }));
    if (b.kind === "com") {
      const portWord = S.host?.platform === "linux" ? "Serial port" : "COM port";
      const com = h("select", { "aria-label": portWord }, h("option", { value: "" }, `${portWord}...`),
        (S.host?.com_ports || []).map((c) => h("option", { value: c }, c)));
      if (b.com && !(S.host?.com_ports || []).includes(b.com)) com.append(h("option", { value: b.com }, `${b.com} (not present)`));
      com.value = b.com || "";
      com.onchange = () => { b.com = com.value; push(); };
      fields.append(com, field("baud", { type: "number", class: "short", min: 50, max: 921600, placeholder: "baud", list: "bauds", "aria-label": "baud" }),
        field("dps", { class: "short mono", pattern: "[5-8][NEOMSneoms][12]", placeholder: "8N1", "aria-label": "data, parity, stop" }));
    }
    if (b.kind === "modem") fields.append(field("opts", { placeholder: "listen=2323,rate=2400", "aria-label": "modem options" }));
    if (b.kind === "file") fields.append(field("path", { placeholder: "out.txt", "aria-label": "file" }));
    if (b.kind === "midi") {
      const m = h("select", { "aria-label": "MIDI device" }, h("option", { value: "" }, "default device"),
        (S.host?.midi_out || []).map((d) => h("option", { value: String(d.index) }, `${d.index}: ${d.name}`)));
      m.value = b.index || "";
      m.onchange = () => { b.index = m.value; push(); };
      fields.append(m);
    }
    if (b.kind === "raw") fields.append(field("raw", { "aria-label": "backend spec" }));
  }
  renderBackendFields();
  box.append(kind, fields, resetBtn(key));
  return box;
}

/* ---- Inspector: ports, memory, problems, source ------------------------------ */

function renderInspector() {
  for (const b of document.querySelectorAll(".tabs button"))
    b.setAttribute("aria-selected", String(b.dataset.tab === S.tab));
  for (const t of ["ports", "memory", "problems", "source"]) $(`#tab-${t}`).hidden = t !== S.tab;
  const d = S.preview?.dryrun;
  const n = d ? d.errors.length + d.warnings.length : 0;
  $("#prob-count").textContent = n ? `(${n})` : "";
  if (!d) {
    for (const t of ["ports", "memory", "problems"]) $(`#tab-${t}`).replaceChildren(h("p", { class: "muted" }, "Checking..."));
  } else {
    renderPorts(d);
    renderMemory(d);
    renderProblems(d);
  }
  renderSource();
}

function portClass(p) {
  const impl = p.users.filter((u) => u.implemented);
  if (impl.length > 1) {
    const groups = new Set();
    const allShared = impl.every((u) => {
      const c = S.instCard.get(u.instance);
      const r = c?.ports.find((x) => x.role === u.role);
      if (r?.shared && c.share_group) { groups.add(c.share_group); return true; }
      return false;
    });
    return allShared && groups.size === 1 ? "share" : "over";
  }
  return impl.length ? "impl" : "dec";
}

function renderPorts(d) {
  const box = $("#tab-ports");
  const byPort = new Map(d.ports.map((p) => [parseInt(p.port, 16), p]));
  const grid = h("div", { class: "grid", role: "grid", "aria-label": "I/O port map 00-FF" },
    h("span", { class: "hd" }));
  for (let c = 0; c < 16; c++) grid.append(h("span", { class: "hd" }, c.toString(16).toUpperCase()));
  const info = h("div", { class: "port-info muted" }, "Click a port to see which cards answer it.");
  for (let r = 0; r < 16; r++) {
    grid.append(h("span", { class: "hd" }, `${r.toString(16).toUpperCase()}x`));
    for (let c = 0; c < 16; c++) {
      const port = r * 16 + c, p = byPort.get(port);
      if (!p) { grid.append(h("span", { class: "cell", title: `${hex2(port)}: free (reads FF)` })); continue; }
      const cls = portClass(p);
      const first = p.users.find((u) => u.implemented) || p.users[0];
      const cell = h("span", { class: `cell ${cls}`, tabindex: "0",
        title: `${hex2(port)}: ${p.users.map((u) => u.instance).join(", ")}` },
        cls === "dec" ? "" : first.instance.replace(/^CROMEMCO_/, "C").slice(0, 5));
      const show = () => {
        for (const x of grid.querySelectorAll(".hl")) x.classList.remove("hl");
        cell.classList.add("hl");
        info.className = "port-info";
        info.replaceChildren(h("b", {}, `Port ${hex2(port)}: `),
          { over: "overlap - reads are the AND of every card, writes reach all of them. ",
            share: "shared by design. ", dec: "decoded but unused (reads FF). ", impl: "" }[cls],
          h("ul", {}, p.users.map((u) => h("li", {}, h("code", {}, u.instance), ` - ${u.role}`))));
      };
      cell.onclick = show;
      cell.onkeydown = (e) => { if (e.key === "Enter") show(); };
      grid.append(cell);
    }
  }
  const sw = (cls, t) => h("span", {}, h("i", { class: `cell ${cls}`, style: "display:inline-block" }), t);
  box.replaceChildren(grid,
    h("div", { class: "legend" }, sw("impl", "one card"), sw("share", "shared by design"),
      sw("over", "overlap"), sw("dec", "decoded, unused"), sw("", "free")),
    info);
}

function renderMemory(d) {
  const box = $("#tab-memory");
  const segs = h("div", { class: "mem-bar", "aria-hidden": "true" });
  const notes = [];
  const pct = (a) => `${(a / 65536) * 100}%`;
  for (const m of d.memory) {
    const s = parseInt(m.start, 16), e = parseInt(m.end, 16);
    if (s === 0 && e === 0xffff) { notes.push(m.what); continue; }
    const cls = /ROM/.test(m.what) && !/overlay/.test(m.what) ? "rom" : /48KTP/.test(m.what) ? "ktp" : "bank";
    /* Drawn the traditional way up: 0000 at the bottom, FFFF at the top.
     * Small regions (a 2K ROM) still get a readable band inside the bar. */
    segs.append(h("div", { class: `mem-seg ${cls}`,
      style: `bottom:min(${pct(s)}, calc(100% - 20px));height:max(${pct(e - s + 1)}, 20px)`,
      title: m.file || `${m.start}-${m.end}: ${m.what}` }, `${m.start}-${m.end}  ${m.what}`));
  }
  const axis = h("div", { class: "mem-axis", "aria-hidden": "true" },
    [0, 0x4000, 0x8000, 0xc000, 0x10000].map((a) =>
      h("span", { style: `bottom:${pct(a)}` }, hex4(Math.min(a, 0xffff)))));
  box.replaceChildren(
    h("p", { class: "muted small" }, "64K address space, FFFF at the top. Unmarked memory is RAM."),
    h("div", { class: "mem" }, axis, segs),
    h("ul", {}, [...d.memory].sort((x, y) => parseInt(y.start, 16) - parseInt(x.start, 16))
      .map((m) => h("li", { title: m.file || null }, h("code", {}, `${m.start}-${m.end}`), ` ${m.what}`))));
}

function renderProblems(d) {
  const box = $("#tab-problems");
  const items = [];
  for (const [list, cls] of [[d.errors, "e"], [d.warnings, "w"]])
    for (const p of list) {
      const loc = p.line ? `${baseName(p.file)} line ${p.line}` : (p.file ? baseName(p.file) : "");
      const li = h("li", { class: `${cls} ${p.line ? "jump" : ""}`, tabindex: p.line ? "0" : null },
        h("div", {}, p.message), loc ? h("div", { class: "loc" }, loc) : null);
      if (p.line) {
        li.onclick = () => jumpTo(p.file, p.line);
        li.onkeydown = (e) => { if (e.key === "Enter") jumpTo(p.file, p.line); };
      }
      items.push(li);
    }
  box.replaceChildren(items.length ? h("ul", { class: "probs" }, items)
    : h("p", { class: "muted" }, "No errors or warnings: cpmemu would start this machine."));
}

/* A problem's file/line -> the key's row in its card panel, else the source. */
function jumpTo(file, line) {
  const model = S.preview?.profile || S.saved;
  const f = model.files.find((x) => file.toLowerCase().replace(/\\/g, "/").endsWith(`/${x.file.toLowerCase().replace(/\\/g, "/")}`) ||
                                    file.toLowerCase() === x.file.toLowerCase());
  const l = f?.lines[line - 1];
  const ki = l?.key ? S.keyIndex.get(l.key) : null;
  if (ki) {
    select(ki.card, ki.inst);
    const row = document.getElementById(`key-${l.key}`);
    if (row) {
      row.scrollIntoView({ block: "center", behavior: "smooth" });
      row.classList.remove("flash"); void row.offsetWidth; row.classList.add("flash");
      row.querySelector("input, select")?.focus({ preventScroll: true });
    }
    return;
  }
  if (l?.key) select(S.cardById.get("SYSTEM"), "SYSTEM");
  S.srcFile = f?.file || null;
  S.srcLine = line;
  setTab("source");
}

/* Line diff (LCS) between the saved file and the edited preview. */
function diff(a, b) {
  const n = a.length, m = b.length;
  const t = Array.from({ length: n + 1 }, () => new Uint16Array(m + 1));
  for (let i = n - 1; i >= 0; i--)
    for (let j = m - 1; j >= 0; j--)
      t[i][j] = a[i] === b[j] ? t[i + 1][j + 1] + 1 : Math.max(t[i + 1][j], t[i][j + 1]);
  const out = [];
  let i = 0, j = 0;
  while (i < n || j < m) {
    if (i < n && j < m && a[i] === b[j]) { out.push({ t: "=", s: b[j], n: j + 1 }); i++; j++; }
    else if (j < m && (i >= n || t[i][j + 1] >= t[i + 1][j])) { out.push({ t: "+", s: b[j], n: j + 1 }); j++; }
    else { out.push({ t: "-", s: a[i] }); i++; }
  }
  return out;
}

function renderSource() {
  const box = $("#tab-source");
  const model = S.preview?.profile || S.saved;
  if (!model) { box.replaceChildren(); return; }
  if (!model.files.some((f) => f.file === S.srcFile)) S.srcFile = model.files[0].file;
  const f = model.files.find((x) => x.file === S.srcFile);
  const savedF = S.saved?.files.find((x) => x.file === S.srcFile);
  const rows = diff(savedF ? savedF.lines.map((l) => l.text) : [], f.lines.map((l) => l.text));
  const src = h("div", { class: "src", role: "region", "aria-label": `${f.file} (read-only)` },
    rows.map((r) => h("div", { class: r.t === "+" ? "add" : r.t === "-" ? "del" : "",
        id: r.n && r.n === S.srcLine ? "src-hit" : null },
      h("span", { class: "ln" }, r.n || ""), h("span", {}, r.s || " "))));
  const changedN = rows.filter((r) => r.t !== "=").length;
  box.replaceChildren(
    h("div", { class: "files" }, model.files.map((x) => h("button", { type: "button",
      class: x.file === S.srcFile ? "on" : "", onclick: () => { S.srcFile = x.file; S.srcLine = null; renderSource(); } },
      x.file, x.writable ? "" : " (read-only)"))),
    h("p", { class: "muted small" }, changedN
      ? "Read-only view. Highlighted lines are unsaved edits; struck-out lines will be removed."
      : "Read-only view of the file as saved."),
    src);
  const hit = document.getElementById("src-hit");
  if (hit) { hit.classList.add("add"); hit.scrollIntoView({ block: "center" }); }
}

function setTab(t) {
  S.tab = t;
  renderInspector();
}

/* ---- Validate / save / load ---------------------------------------------------- */

let vtimer = null;
function scheduleValidate() {
  clearTimeout(vtimer);
  S.validating = true;
  renderBar();
  vtimer = setTimeout(validate, 350);
}

async function validate() {
  if (!S.name) return;
  const seq = ++S.seq;
  S.validating = true;
  renderBar();
  const { status, data } = await api("/api/validate", { name: S.name, edits: [...S.edits.values()] });
  if (seq !== S.seq) return;                       /* a newer edit is pending */
  S.validating = false;
  if (status === 200) {
    S.preview = data;
    if ($("#banner").dataset.kind === "apply") banner(null);
  } else {
    banner(`Can't apply that edit: ${data.error}`, "bad");
    $("#banner").dataset.kind = "apply";
  }
  renderBar();
  renderBackplane();
  renderInspector();
  refreshCompanions();
}

/* The companion boxes, autostart switches and greyed (blocked) switches
 * come from the dry-run, so redraw the card panel when they change - but
 * not under a text field being typed in. */
const companionSig = (inst) =>
  JSON.stringify([companionsOf(inst), S.preview?.dryrun?.blocked ?? []]);

function refreshCompanions() {
  const box = $("#card");
  if (!S.sel || box.dataset.comp === companionSig(S.sel.inst)) return;
  const active = document.activeElement;
  if (active && box.contains(active) && active.matches("input:not([type=checkbox]), select")) return;
  renderCard();
}

function adopt(model) {
  S.saved = model;
  S.savedKeys = new Map(model.keys.map((k) => [k.key, k]));
}

async function openProfile(name) {
  if (S.edits.size && !confirm("Discard unsaved changes?")) {
    $("#profile").value = S.name;
    return;
  }
  const { status, data } = await api(`/api/profile?name=${encodeURIComponent(name)}`);
  if (status !== 200) { banner(data.error, "bad"); return; }
  S.name = name;
  adopt(data.profile);
  S.edits.clear();
  S.preview = null;
  S.srcFile = null;
  S.srcLine = null;
  $("#profile").value = name;
  try { localStorage.setItem("pe.profile", name); } catch { /* storage may be off */ }
  history.replaceState(null, "", `#${encodeURIComponent(name)}`);
  banner(null);
  if (!S.sel || !S.cardById.has(S.sel.card)) S.sel = { card: "SYSTEM", inst: "SYSTEM" };
  renderBar();
  renderBackplane();
  renderCard();
  renderInspector();
  validate();
}

async function save() {
  if (!S.edits.size) return;
  const mtimes = Object.fromEntries(S.saved.files.map((f) => [f.file, f.mtime]));
  $("#btn-save").disabled = true;
  const { status, data } = await api("/api/save", { name: S.name, mtimes, edits: [...S.edits.values()] });
  if (status === 200) {
    adopt(data.profile);
    S.edits.clear();
    S.preview = { exit_code: data.dryrun.exit_code, dryrun: data.dryrun, profile: data.profile, changed: [] };
    banner(`Saved ${data.saved.join(", ") || "(no changes)"}.`, "");
    renderBar(); renderBackplane(); renderCard(); renderInspector();
  } else if (status === 409) {
    banner(`${data.conflicts.join(", ")} changed on disk since you opened it (cpmemu may have saved a disk mount). Reload it to see the change - your unsaved edits will be lost.`,
      "bad", [h("button", { onclick: () => { S.edits.clear(); openProfile(S.name); } }, "Reload")]);
  } else if (status === 422) {
    S.preview = Object.assign({}, S.preview, { dryrun: data.dryrun });
    banner("Not saved: cpmemu would refuse to start this profile. Fix the problems first.", "bad");
    setTab("problems");
  } else {
    banner(`Not saved: ${data.error}`, "bad");
  }
  renderBar();
}

async function loadProfiles(pick) {
  const { data } = await api("/api/profiles");
  S.profiles = data.profiles;
  const main = S.profiles.filter((p) => !p.included_by.length);
  const frag = S.profiles.filter((p) => p.included_by.length);
  const sel = $("#profile");
  sel.replaceChildren(h("optgroup", { label: "Profiles" }, main.map((p) => h("option", { value: p.name }, p.name))),
    frag.length ? h("optgroup", { label: "Include files" }, frag.map((p) => h("option", { value: p.name }, p.name))) : null);
  if (pick) sel.value = pick;
}

/* ---- New profile dialog ------------------------------------------------------------ */

function openNew() {
  const from = $("#new-from");
  from.replaceChildren(...S.profiles.filter((p) => !p.included_by.length)
    .map((p) => h("option", { value: p.name }, p.name === "default" ? "default (every setting, commented)" : p.name)));
  from.value = S.profiles.some((p) => p.name === "default") ? "default" : (S.name || "");
  $("#new-name").value = "";
  $("#new-err").hidden = true;
  $("#dlg-new").showModal();
}

async function createNew(e) {
  if (e.submitter?.value !== "ok") return;
  e.preventDefault();
  const name = $("#new-name").value.trim();
  if (!/^[A-Za-z0-9_-]{1,64}$/.test(name) || /^(con|prn|aux|nul|com\d|lpt\d)$/i.test(name)) {
    $("#new-err").textContent = "Use letters, digits, _ and - (not a Windows device name like CON).";
    $("#new-err").hidden = false;
    return;
  }
  const { status, data } = await api("/api/new", { name, from: $("#new-from").value });
  if (status !== 200) { $("#new-err").textContent = data.error; $("#new-err").hidden = false; return; }
  $("#dlg-new").close();
  await loadProfiles();
  openProfile(name);
}

/* ---- Editor gone ------------------------------------------------------------------- */

/* The tab outlives profile-editor.exe (Ctrl-C, console closed, crash), so
 * ask it every 2 s whether it is still there. Two failed asks in a row and
 * the tab closes itself; the browser allows that because the editor opened
 * it and openProfile keeps its history at one entry. If the browser
 * refuses, or there are unsaved edits, a notice says so instead and the
 * page keeps asking, so an editor started again on the same port picks the
 * tab back up. A slow answer (a validate in progress) is not a miss. */
const PING_MS = 2000, PING_MISSES = 2;
let pingMisses = 0, gone = false;

async function ping() {
  const ctl = new AbortController();
  const t = setTimeout(() => ctl.abort(), 5000);
  let alive = null;                                  // null = no verdict (timed out)
  try { alive = (await fetch("/api/ping", { cache: "no-store", signal: ctl.signal })).ok; }
  catch (e) { if (e.name !== "AbortError") alive = false; }
  clearTimeout(t);
  if (alive === true) { pingMisses = 0; if (gone) editorBack(); }
  else if (alive === false && ++pingMisses >= PING_MISSES && !gone) editorGone();
  setTimeout(ping, PING_MS);
}

function editorGone() {
  gone = true;
  if (!S.edits.size) {
    window.close();
    // Still here: the browser refused (more than one history entry, or Firefox).
  }
  document.body.classList.add("gone");
  $("#gone").textContent = S.edits.size
    ? "The profile editor has stopped. Your unsaved changes can't be saved until it is started again; they are still shown here."
    : "The profile editor has stopped. You can close this tab.";
  $("#gone").hidden = false;
}

function editorBack() {
  gone = false;
  document.body.classList.remove("gone");
  $("#gone").hidden = true;
}

/* ---- Start ------------------------------------------------------------------------- */

async function start() {
  document.body.append(h("datalist", { id: "bauds" },
    [110, 150, 300, 600, 1200, 2400, 4800, 9600, 19200, 38400, 31250].map((b) => h("option", { value: b }))));
  const { status, data } = await api("/api/schema");
  if (status !== 200) { banner("The editor backend did not answer.", "bad"); return; }
  indexSchema(data);
  api("/api/host").then(({ data: hostData }) => { S.host = hostData; });
  await loadProfiles();
  let want = decodeURIComponent(location.hash.slice(1));
  if (!want) try { want = localStorage.getItem("pe.profile") || ""; } catch { want = ""; }
  if (!S.profiles.some((p) => p.name === want))
    want = S.profiles.some((p) => p.name === "default") ? "default" : S.profiles[0]?.name;
  if (want) openProfile(want);

  $("#profile").onchange = (e) => openProfile(e.target.value);
  window.addEventListener("hashchange", () => {
    const n = decodeURIComponent(location.hash.slice(1));
    if (n && n !== S.name && S.profiles.some((p) => p.name === n)) openProfile(n);
  });
  $("#btn-save").onclick = save;
  $("#btn-revert").onclick = () => {
    S.edits.clear();
    banner(null);
    renderBar(); renderBackplane(); renderCard();
    scheduleValidate();
  };
  $("#btn-new").onclick = openNew;
  $("#btn-docs").onclick = async () => {      // the editor opens them: http pages can't link file://
    const { status, data } = await api("/api/docs", {});
    if (status !== 200) banner(data?.error || "Couldn't open the docs.", "bad");
  };
  $("#form-new").addEventListener("submit", createNew);
  $("#only-on").onchange = renderBackplane;
  for (const b of document.querySelectorAll(".tabs button")) b.onclick = () => setTab(b.dataset.tab);
  window.addEventListener("keydown", (e) => {
    if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "s") { e.preventDefault(); save(); }
  });
  window.addEventListener("beforeunload", (e) => { if (S.edits.size) { e.preventDefault(); e.returnValue = ""; } });
  setTimeout(ping, PING_MS);
}

start();
