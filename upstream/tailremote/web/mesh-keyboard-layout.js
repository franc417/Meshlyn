// Keyboard layout model for the Meshlyn on-screen keyboard. No DOM in here.
// Ported from the Mesh Android keyboard (android/input-ui, KeyboardLayout.kt), which came from
// https://github.com/franc417/remote-hid. MIT licence: see mesh-keyboard.LICENSE.

export const CODE_SPACER = 'spacer';
export const CODE_FN = 'fn';
export const CODE_UNICODE = 'unicode';
export const CODE_RIGHT_CLICK = 'MouseRight';
export const LAYER_PREFIX = 'layer:';
export const STICKY_MODS = ['shift', 'ctrl', 'alt'];
export const FORCED_MODS = ['shift', 'ctrl', 'alt', 'meta'];
export const MIN_KEY_WEIGHT = 0.5;
export const MAX_KEY_WEIGHT = 12;
export const MIN_ROW_HEIGHT = 0.5;
export const MAX_ROW_HEIGHT = 2.5;
export const HEADER = 'remote-hid keyboard layout v1';

const range = (from, to) => Array.from({ length: to - from + 1 }, (_, i) => from + i);
export const PHYSICAL_CODES = new Set([
  ...'ABCDEFGHIJKLMNOPQRSTUVWXYZ'.split('').map((c) => 'Key' + c),
  ...range(0, 9).map((n) => 'Digit' + n),
  ...range(1, 12).map((n) => 'F' + n),
  'Enter', 'Backspace', 'Space', 'Tab', 'Escape',
  'ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight',
  'Comma', 'Period', 'Minus', 'Equal', 'PrintScreen', 'Home', 'End', 'PageUp', 'PageDown', 'Meta',
  'Semicolon', 'Quote', 'Slash', 'Backslash', 'BracketLeft', 'BracketRight', 'Backquote',
  CODE_RIGHT_CLICK,
]);

const FN_MAP = {
  Digit1: 'F1', Digit2: 'F2', Digit3: 'F3', Digit4: 'F4', Digit5: 'F5',
  Digit6: 'F6', Digit7: 'F7', Digit8: 'F8', Digit9: 'F9', Digit0: 'F10',
  Escape: 'F11', PrintScreen: 'F12',
  ArrowLeft: 'Home', ArrowUp: 'PageUp', ArrowDown: 'PageDown', ArrowRight: 'End',
};
const FN_LABELS = { PageUp: 'PgUp', PageDown: 'PgDn' };

export const key = (label, code, weight = 1, mods = [], unicode = null) =>
  ({ label, code, weight, mods, unicode });
export const layerTarget = (k) => (k.code.startsWith(LAYER_PREFIX) ? k.code.slice(LAYER_PREFIX.length) : null);
export const isSpacer = (k) => k.code === CODE_SPACER;
export const isSticky = (k) => STICKY_MODS.includes(k.code);
export const isFnToggle = (k) => k.code === CODE_FN;
export const isModifierLook = (k) =>
  k.code === 'ctrl' || k.code === 'alt' || k.code === 'Meta' || layerTarget(k) !== null || isFnToggle(k);
export const findLayer = (layout, name) => layout.layers.find((l) => l.name === name) || null;
export const rowWeight = (row) => row.keys.reduce((sum, k) => sum + k.weight, 0);

/** The key as it looks and acts: its function-key version while fn is on. */
export function displayedKey(k, fnActive, editing) {
  if (!fnActive || editing) return k;
  // Keys with forced modifiers ("@" is Shift+2) are left alone.
  if (k.mods.length || isSticky(k) || isSpacer(k) || isFnToggle(k) || layerTarget(k) !== null) return k;
  const code = k.code === CODE_UNICODE ? null : FN_MAP[k.code];
  return code ? key(FN_LABELS[code] || code, code, k.weight) : k;
}

/** What a tap on a key means. */
export function resolveTap(k, { fnActive, editing, currentLayer, defaultLayer }) {
  const shown = displayedKey(k, fnActive, editing);
  const target = layerTarget(k);
  if (isFnToggle(k)) return { type: 'fn' };
  // Tapping the toggle of the layer you are on goes back to the first layer.
  if (target !== null) return { type: 'layer', name: target === currentLayer ? defaultLayer : target };
  if (isSticky(k)) return { type: 'modifier', mod: k.code };
  if (shown.code === CODE_UNICODE && shown.unicode) return { type: 'unicode', hex: shown.unicode };
  return { type: 'key', code: shown.code, mods: shown.mods };
}

// ---------------------------------------------------------------- default layout

const k = key;
const s = (label, code, w = 1) => key(label, code, w, ['shift']);
const u = (label, hex) => key(label, CODE_UNICODE, 1, [], hex);
const gap = (w) => key('', CODE_SPACER, w);
const row = (keys, height = 1) => ({ keys, height });
const letters = (chars) => chars.split('').map((c) => k(c, 'Key' + c.toUpperCase()));
const digits = () => '1234567890'.split('').map((c) => k(c, 'Digit' + c));
const esc = () => k('esc', 'Escape');
const prtsc = () => k('prtsc', 'PrintScreen');
const modifiers = () => [k('win', 'Meta'), k('ctrl', 'ctrl'), k('alt', 'alt'), k('fn', CODE_FN)];
const bottom = (back, layer, height = 1, comma = k(',', 'Comma'), stop = k('.', 'Period')) =>
  row([k(back, LAYER_PREFIX + layer, 1.5), comma, k('space', 'Space', 5), stop, k('enter', 'Enter', 1.5)], height);
const TALL = 1.34;

export function defaultLayout() {
  return {
    layers: [
      {
        name: 'letters',
        rows: [
          row([esc(), s('_', 'Minus'), gap(5), k('rclick', CODE_RIGHT_CLICK), k('-', 'Minus'), prtsc()], 0.7),
          row(digits()),
          row(letters('qwertyuiop')),
          row([gap(0.5), ...letters('asdfghjkl'), gap(0.5)]),
          row([k('\u21E7', 'shift', 1.5), ...letters('zxcvbnm'), k('\u232B', 'Backspace', 1.5)]),
          row([k('tab', 'Tab'), ...modifiers()]),
          bottom('123', 'symbols1'),
        ],
      },
      {
        name: 'symbols1',
        rows: [
          row(digits(), TALL),
          row([
            s('@', 'Digit2'), s('#', 'Digit3'), s('$', 'Digit4'), s('%', 'Digit5'), s('&', 'Digit7'),
            k('-', 'Minus'), s('+', 'Equal'), s('(', 'Digit9'), s(')', 'Digit0'), k('/', 'Slash'),
          ], TALL),
          row([
            k('=\\<', LAYER_PREFIX + 'symbols2', 1.5),
            s('*', 'Digit8'), s('"', 'Quote'), k("'", 'Quote'), s(':', 'Semicolon'),
            k(';', 'Semicolon'), s('!', 'Digit1'), s('?', 'Slash'),
            k('\u25B2', 'ArrowUp', 1.21), k('\u232B', 'Backspace', 1.21),
          ], TALL),
          row([
            esc(), prtsc(), ...modifiers(),
            k('\u25C0', 'ArrowLeft'), k('\u25BC', 'ArrowDown'), k('\u25B6', 'ArrowRight'),
          ], TALL),
          bottom('ABC', 'letters', TALL),
        ],
      },
      {
        name: 'symbols2',
        rows: [
          row(digits(), TALL),
          row([
            s('~', 'Backquote'), k('`', 'Backquote'), s('|', 'Backslash'), u('\u2022', '2022'), u('\u221A', '221a'),
            u('\u03C0', '3c0'), u('\u00F7', 'f7'), u('\u00D7', 'd7'), u('\u00B6', 'b6'), u('\u2206', '2206'),
          ], TALL),
          row([
            u('\u00A3', 'a3'), u('\u00A2', 'a2'), u('\u20AC', '20ac'), u('\u00A5', 'a5'), s('^', 'Digit6'),
            u('\u00B0', 'b0'), k('=', 'Equal'), s('{', 'BracketLeft'), s('}', 'BracketRight'), k('\\', 'Backslash'),
          ], TALL),
          row([
            k('?123', LAYER_PREFIX + 'symbols1', 1.5),
            s('%', 'Digit5'), u('\u00A9', 'a9'), u('\u00AE', 'ae'), u('\u2122', '2122'), u('\u2713', '2713'),
            k('[', 'BracketLeft'), k(']', 'BracketRight'),
            k('\u232B', 'Backspace', 1.5),
          ], TALL),
          bottom('ABC', 'letters', TALL, s('<', 'Comma'), s('>', 'Period')),
        ],
      },
    ],
  };
}

// ---------------------------------------------------------------- editing
// Every function returns a new layout; an invalid request returns the input unchanged.

const round2 = (v) => Math.round(v * 100) / 100;
const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));

function withRows(layout, layerName, change) {
  const layer = findLayer(layout, layerName);
  if (!layer) return layout;
  const rows = change(layer.rows);
  if (rows === layer.rows) return layout;
  return { layers: layout.layers.map((l) => (l === layer ? { name: l.name, rows } : l)) };
}

function withRow(layout, layerName, rowIndex, change) {
  return withRows(layout, layerName, (rows) => {
    if (!rows[rowIndex]) return rows;
    const next = change(rows[rowIndex]);
    return next === rows[rowIndex] ? rows : rows.map((r, i) => (i === rowIndex ? next : r));
  });
}

/** Sets one key's width and rescales the rest of the row so the row total stays the same. */
export function resizeKey(layout, layerName, rowIndex, keyIndex, newWeight) {
  return withRow(layout, layerName, rowIndex, (r) => {
    const n = r.keys.length;
    if (n < 2 || !r.keys[keyIndex]) return r;
    const total = rowWeight(r);
    const maxW = total - MIN_KEY_WEIGHT * (n - 1);
    if (maxW < MIN_KEY_WEIGHT) return r;
    const w = round2(clamp(newWeight, MIN_KEY_WEIGHT, maxW));
    const others = r.keys.map((_, i) => i).filter((i) => i !== keyIndex);
    const pinned = new Set();
    let scale = 1;
    for (let pass = 0; pass <= others.length; pass++) {
      const free = others.filter((i) => !pinned.has(i));
      if (!free.length) break;
      const original = free.reduce((sum, i) => sum + r.keys[i].weight, 0);
      const remaining = total - w - MIN_KEY_WEIGHT * pinned.size;
      scale = original > 0 ? remaining / original : 1;
      for (const i of free) if (r.keys[i].weight * scale < MIN_KEY_WEIGHT) pinned.add(i);
    }
    const keys = r.keys.map((item, i) => {
      if (i === keyIndex) return { ...item, weight: w };
      if (pinned.has(i)) return { ...item, weight: MIN_KEY_WEIGHT };
      return { ...item, weight: round2(Math.max(MIN_KEY_WEIGHT, item.weight * scale)) };
    });
    return { ...r, keys };
  });
}

export function moveKey(layout, layerName, fromRow, keyIndex, toRow, toIndex) {
  return withRows(layout, layerName, (rows) => {
    const source = rows[fromRow];
    const target = rows[toRow];
    if (!source || !target || !source.keys[keyIndex]) return rows;
    if (fromRow === toRow) {
      if (!source.keys[toIndex] || toIndex === keyIndex) return rows;
      const keys = source.keys.slice();
      keys.splice(toIndex, 0, ...keys.splice(keyIndex, 1));
      return rows.map((r, i) => (i === fromRow ? { ...r, keys } : r));
    }
    if (source.keys.length < 2) return rows;
    const moved = source.keys[keyIndex];
    const targetKeys = target.keys.slice();
    targetKeys.splice(clamp(toIndex, 0, targetKeys.length), 0, moved);
    return rows.map((r, i) => {
      if (i === fromRow) return { ...r, keys: r.keys.filter((_, j) => j !== keyIndex) };
      return i === toRow ? { ...r, keys: targetKeys } : r;
    });
  });
}

export const setRowHeight = (layout, layerName, rowIndex, height) =>
  withRow(layout, layerName, rowIndex, (r) => ({ ...r, height: round2(clamp(height, MIN_ROW_HEIGHT, MAX_ROW_HEIGHT)) }));

// ---------------------------------------------------------------- text format
// Same format as the Android app, so a layout copied from there can be pasted here.

const fmt = (v) => (Number.isInteger(round2(v)) ? round2(v) + '.0' : String(round2(v)));
const escapeLabel = (label) => label.replace(/\\/g, '\\\\').replace(/\|/g, '\\|').replace(/ /g, '\\s');

function serializeKey(item) {
  const parts = [escapeLabel(item.label), item.code, fmt(item.weight), item.mods.join(','), item.unicode || ''];
  while (parts.length > 2 && (parts.at(-1) === '' || (parts.length === 3 && parts.at(-1) === '1.0'))) parts.pop();
  return parts.join('|');
}

export function serialize(layout) {
  let out = HEADER + '\n# row <height> then keys:  label|code|weight|mods|unicode\n';
  for (const layer of layout.layers) {
    out += '\nlayer ' + layer.name + '\n';
    for (const r of layer.rows) out += 'row ' + fmt(r.height) + r.keys.map((item) => '  ' + serializeKey(item)).join('') + '\n';
  }
  return out;
}

function splitFields(token) {
  const fields = [''];
  for (let i = 0; i < token.length; i++) {
    const c = token[i];
    if (c === '\\' && i + 1 < token.length) fields[fields.length - 1] += c + token[++i];
    else if (c === '|') fields.push('');
    else fields[fields.length - 1] += c;
  }
  return fields;
}

const unescapeLabel = (text) =>
  text.replace(/\\(.)/g, (whole, c) => (c === '\\' || c === '|' ? c : c === 's' ? ' ' : whole));

function parseKey(token, lineNo, errors) {
  const f = splitFields(token);
  const fail = (message) => {
    errors.push(`line ${lineNo}: ${message}`);
    return null;
  };
  if (f.length < 2 || !f[1]) return fail(`key "${token}" needs at least label|code`);
  if (f.length > 5) return fail(`too many fields in "${token}"; escape a pipe in the label as \\|`);
  const code = f[1] === 'layer:fn' ? CODE_FN : f[1];
  const known = PHYSICAL_CODES.has(code) || STICKY_MODS.includes(code) || code === CODE_SPACER ||
    code === CODE_UNICODE || code === CODE_FN || (code.startsWith(LAYER_PREFIX) && code.length > LAYER_PREFIX.length);
  if (!known) return fail(`unknown key code "${code}" in "${token}"`);
  let weight = 1;
  if (f[2]) {
    weight = Number(f[2]);
    if (!(weight > 0 && weight <= MAX_KEY_WEIGHT)) return fail(`bad width "${f[2]}" in "${token}"`);
  }
  const mods = (f[3] || '').split(',').filter(Boolean);
  if (mods.some((m) => !FORCED_MODS.includes(m))) return fail(`unknown modifier in "${token}" (use shift, ctrl, alt, meta)`);
  const unicode = f[4] ? f[4].toLowerCase() : null;
  if (code === CODE_UNICODE) {
    const point = /^[0-9a-f]{1,6}$/.test(unicode || '') ? parseInt(unicode, 16) : NaN;
    if (!(point <= 0x10ffff) || (point >= 0xd800 && point <= 0xdfff)) {
      return fail('a unicode key needs a hex codepoint as the 5th field, e.g. \u20AC|unicode|1||20ac');
    }
  }
  return key(unescapeLabel(f[0]), code, weight, mods, unicode);
}

/** Returns { layout, errors }; layout is null when there are errors. */
export function parseLayout(text) {
  const errors = [];
  let layers = [];
  let sawHeader = false;
  String(text).split('\n').forEach((raw, index) => {
    const lineNo = index + 1;
    const line = raw.trim();
    if (!line || line.startsWith('#')) return;
    if (!sawHeader) {
      if (line !== HEADER) errors.push(`line ${lineNo}: first line must be "${HEADER}"`);
      sawHeader = true;
      return;
    }
    const words = line.split(/\s+/);
    if (words[0] === 'layer') {
      if (words.length !== 2) errors.push(`line ${lineNo}: write "layer <name>"`);
      else if (layers.some((l) => l.name === words[1])) errors.push(`line ${lineNo}: layer "${words[1]}" is defined twice`);
      else layers.push({ name: words[1], rows: [], rowLines: 0 });
    } else if (words[0] === 'row') {
      const current = layers.at(-1);
      const height = Number(words[1]);
      if (current) current.rowLines++;
      if (!current) errors.push(`line ${lineNo}: a row must come after a "layer <name>" line`);
      else if (!(height >= MIN_ROW_HEIGHT && height <= MAX_ROW_HEIGHT)) {
        errors.push(`line ${lineNo}: row height must be between ${MIN_ROW_HEIGHT} and ${MAX_ROW_HEIGHT}`);
      } else if (words.length < 3) errors.push(`line ${lineNo}: this row has no keys`);
      else {
        const keys = words.slice(2).map((token) => parseKey(token, lineNo, errors));
        if (keys.every(Boolean)) current.rows.push(row(keys, height));
      }
    } else errors.push(`line ${lineNo}: unknown line "${words[0]}" (expected layer or row)`);
  });
  layers = layers.filter((l) => l.name !== 'fn'); // the old separate fn page no longer exists
  if (!sawHeader) errors.push(`empty: expected "${HEADER}" on the first line`);
  if (sawHeader && !layers.length && !errors.length) errors.push('no layers: add a "layer <name>" line');
  for (const layer of layers) if (!layer.rowLines) errors.push(`layer "${layer.name}" has no rows`);
  const names = new Set(layers.map((l) => l.name));
  for (const layer of layers) {
    for (const r of layer.rows) {
      for (const item of r.keys) {
        const target = layerTarget(item);
        if (target !== null && !names.has(target)) errors.push(`layer "${layer.name}": key "${item.label}" points to missing layer "${target}"`);
      }
    }
  }
  if (errors.length) return { layout: null, errors };
  return { layout: { layers: layers.map(({ name, rows }) => ({ name, rows })) }, errors };
}
