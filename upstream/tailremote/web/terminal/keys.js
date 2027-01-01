// Meshlyn terminal: the extra-key row and its CTRL/ALT handling, modelled on Termux.
// Pure logic with no DOM, so it can be tested with `node --test`.

export const KEY_ROWS = [
  [
    { id: 'esc', label: 'ESC', aria: 'Escape' },
    { id: 'slash', label: '/', popup: { id: 'backslash', label: '\\' } },
    { id: 'minus', label: '-', popup: { id: 'pipe', label: '|' } },
    { id: 'home', label: 'HOME', aria: 'Home' },
    { id: 'up', label: '↑', aria: 'Up', repeat: true },
    { id: 'end', label: 'END', aria: 'End' },
    { id: 'pgup', label: 'PGUP', aria: 'Page up', repeat: true },
  ],
  [
    { id: 'tab', label: 'TAB', aria: 'Tab' },
    { id: 'ctrl', label: 'CTRL', aria: 'Control', modifier: true },
    { id: 'alt', label: 'ALT', aria: 'Alt', modifier: true },
    { id: 'left', label: '←', aria: 'Left', repeat: true },
    { id: 'down', label: '↓', aria: 'Down', repeat: true },
    { id: 'right', label: '→', aria: 'Right', repeat: true },
    { id: 'pgdn', label: 'PGDN', aria: 'Page down', repeat: true },
  ],
];

const CURSOR = { up: 'A', down: 'B', right: 'C', left: 'D', home: 'H', end: 'F' };
const TILDE = { pgup: 5, pgdn: 6 };
const CHARS = { slash: '/', backslash: '\\', minus: '-', pipe: '|' };

/** Sticky CTRL and ALT: a tap applies to the next key, a long press locks. */
export class Modifiers {
  constructor() {
    this.ctrl = 'off';
    this.alt = 'off';
  }

  tap(name) {
    this[name] = this[name] === 'off' ? 'once' : 'off';
  }

  lock(name) {
    this[name] = 'locked';
  }

  get active() {
    return { ctrl: this.ctrl !== 'off', alt: this.alt !== 'off' };
  }

  /** Called after a key has used them. */
  consume() {
    if (this.ctrl === 'once') this.ctrl = 'off';
    if (this.alt === 'once') this.alt = 'off';
  }
}

// xterm's modifier parameter: 1 + Alt(2) + Ctrl(4).
const parameter = ({ ctrl, alt }) => 1 + (alt ? 2 : 0) + (ctrl ? 4 : 0);

function controlChar(ch) {
  if (ch === ' ') return '\x00';
  if (ch === '?') return '\x7f';
  if (ch === '/' || ch === '-') return '\x1f';
  if (ch.charCodeAt(0) > 126) return ch;
  const code = ch.toUpperCase().charCodeAt(0);
  return code >= 64 && code <= 95 ? String.fromCharCode(code - 64) : ch;
}

/** CTRL and ALT applied to typed characters (only the first one of a chunk). */
export function withModifiers(text, { ctrl = false, alt = false } = {}) {
  if (!text || (!ctrl && !alt)) return text;
  const [first, ...rest] = Array.from(text);
  return (alt ? '\x1b' : '') + (ctrl ? controlChar(first) : first) + rest.join('');
}

/** What an extra key sends. `appCursor` is the program's cursor-key mode. */
export function encodeKey(id, mods = {}, appCursor = false) {
  const { ctrl = false, alt = false } = mods;
  const modified = ctrl || alt;
  if (id in CURSOR) {
    if (modified) return `\x1b[1;${parameter({ ctrl, alt })}${CURSOR[id]}`;
    return (appCursor ? '\x1bO' : '\x1b[') + CURSOR[id];
  }
  if (id in TILDE) {
    return modified ? `\x1b[${TILDE[id]};${parameter({ ctrl, alt })}~` : `\x1b[${TILDE[id]}~`;
  }
  if (id === 'esc') return alt ? '\x1b\x1b' : '\x1b';
  if (id === 'tab') return alt ? '\x1b\t' : '\t';
  return withModifiers(CHARS[id] ?? id, { ctrl, alt });
}

/**
 * Applies the sticky modifiers to what the terminal reports as typed.
 * Replies the terminal sends by itself (cursor position and the like) start
 * with ESC and are left alone, without using up CTRL or ALT.
 */
export function applyToTyped(data, mods) {
  if (!mods.ctrl && !mods.alt) return { data, used: false };
  const cursor = /^\x1b(?:\[|O)([ABCDHF])$/.exec(data);
  if (cursor) return { data: `\x1b[1;${parameter(mods)}${cursor[1]}`, used: true };
  if (data.startsWith('\x1b')) return { data, used: false };
  return { data: withModifiers(data, mods), used: true };
}
