// Meshlyn terminal screen: shells on the computer, without the desktop stream.
// The shells keep running on the computer; the tabs here only show them.
// Touch behaviour follows Termux: drag to scroll, hold to select, pinch to resize.

import { Terminal } from '../vendor/xterm/xterm.mjs';
import { FitAddon } from '../vendor/xterm/addon-fit.mjs';
import { KEY_ROWS, Modifiers, encodeKey, applyToTyped } from './keys.js';
import { ShellLink } from './session.js';

const FONT = '"JetBrains Mono", "Fira Code", "Cascadia Mono", "DejaVu Sans Mono", "Roboto Mono", "Droid Sans Mono", Menlo, Consolas, monospace';
const THEME = {
  background: '#000000',
  foreground: '#e8e8e8',
  cursor: '#ffffff',
  cursorAccent: '#000000',
  selectionBackground: 'rgba(255, 255, 255, 0.32)',
  scrollbarSliderBackground: 'rgba(255, 255, 255, 0.18)',
  scrollbarSliderHoverBackground: 'rgba(255, 255, 255, 0.3)',
  scrollbarSliderActiveBackground: 'rgba(255, 255, 255, 0.4)',
};
const CLOSE_ICON = '<svg viewBox="0 0 16 16" aria-hidden="true"><path d="M4.5 4.5l7 7M11.5 4.5l-7 7"/></svg>';
const LONG_PRESS_MS = 450;
// A shell at its prompt can be closed at once; anything else asks first.
const IDLE_PROGRAM = /^(shell|-?(ba|da|z|k|tc|c)?sh|-?fish)$/;
const SEPARATORS = /[\s"'`()[\]{}<>|;,]/;

const $ = (id) => document.getElementById(id);
const make = (tag, className, text) => {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  if (tag === 'button') node.type = 'button';
  return node;
};
const remember = {
  get(key) {
    try { return localStorage.getItem(`meshlyn.terminal.${key}`); } catch { return null; }
  },
  set(key, value) {
    try { localStorage.setItem(`meshlyn.terminal.${key}`, value); } catch { /* private window */ }
  },
};

const screens = $('screens');
const modifiers = new Modifiers();
const tabs = [];
const closing = new Set();
const clampFont = (size) => Math.min(28, Math.max(8, size));
let fontSize = clampFont(Number(remember.get('font')) || (matchMedia('(pointer: coarse)').matches ? 12 : 14));
let active = null;
let limit = 8;
let pasting = false;

/* ---- computer ---- */

async function call(path, method = 'GET') {
  const response = await fetch(path, { method, cache: 'no-store' });
  const body = await response.json().catch(() => ({}));
  if (!response.ok) {
    const error = new Error(body.error || `The computer answered ${response.status}.`);
    error.status = response.status;
    throw error;
  }
  return body;
}

const readable = (error) => (error.status ? error.message : "Can't reach the computer.");

/* ---- messages ---- */

let toastTimer = 0;
function toast(message) {
  const node = $('toast');
  node.textContent = message;
  node.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { node.hidden = true; }, 2200);
}

function fillCover(box, message, actions) {
  box.replaceChildren(make('p', '', message));
  actions.forEach(([label, run], index) => {
    const button = make('button', index === 0 ? 'primary' : '', label);
    button.addEventListener('click', run);
    box.append(button);
  });
}

function notice(message, actions) {
  fillCover($('notice'), message, actions);
  $('notice').hidden = false;
}

const hideNotice = () => { $('notice').hidden = true; };
const desktop = () => { location.href = '/'; };

function uncover(tab) {
  tab.screen?.querySelector('.cover')?.remove();
}

function cover(tab, message, label, run) {
  uncover(tab);
  const box = make('div', 'cover');
  fillCover(box, message, [[label, run]]);
  tab.screen.append(box);
}

function updateBadge() {
  $('badge').hidden = active?.link?.state !== 'reconnecting';
}

/* ---- tabs ---- */

function paintTabs() {
  tabs.forEach((tab, index) => {
    const selected = tab === active;
    tab.node.classList.toggle('selected', selected);
    tab.label.setAttribute('aria-selected', String(selected));
    const text = `${index + 1} ${tab.name}`;
    if (tab.label.textContent !== text) tab.label.textContent = text;
    tab.close.hidden = !selected;
  });
}

function addTab({ id = null, name = 'shell' } = {}) {
  const tab = { id, name, listed: Boolean(id), ended: false, armedUntil: 0 };
  tab.node = make('div', 'tab');
  tab.label = make('button', 'tabName');
  tab.label.setAttribute('role', 'tab');
  tab.close = make('button', 'tabClose');
  tab.close.setAttribute('aria-label', 'Close terminal');
  tab.close.innerHTML = CLOSE_ICON;
  tab.label.addEventListener('click', () => select(tab));
  tab.close.addEventListener('click', () => askClose(tab));
  tab.node.append(tab.label, tab.close);
  $('tabs').append(tab.node);
  tabs.push(tab);
  paintTabs();
  return tab;
}

/** Creates the xterm view and attaches it, the first time a tab is looked at. */
function open(tab) {
  if (tab.term) return;
  tab.screen = make('div', 'screen');
  screens.append(tab.screen);
  const term = new Terminal({
    fontFamily: FONT,
    fontSize,
    theme: THEME,
    cursorBlink: true,
    scrollback: 5000,
    macOptionIsMeta: true,
    overviewRuler: { width: matchMedia('(pointer: coarse)').matches ? 4 : 10 }, // the scrollbar
  });
  tab.term = term;
  tab.fit = new FitAddon();
  term.loadAddon(tab.fit);
  term.open(tab.screen);
  tab.fit.fit();
  term.textarea.setAttribute('aria-label', 'Terminal input');
  tab.link = new ShellLink({
    term,
    id: tab.id,
    origin: location.origin.replace(/^http/, 'ws'),
    onChange: (state, detail) => changed(tab, state, detail),
  });
  term.onData((data) => typed(tab, data));
  term.onBinary((data) => tab.link.sendBytes(Uint8Array.from(data, (c) => c.charCodeAt(0))));
  term.onResize(({ cols, rows }) => tab.link.resize(cols, rows));
  term.onSelectionChange(() => { if (tab === active && selection && !term.hasSelection()) endSelection(); });
  term.onScroll(() => { if (tab === active) placeHandles(); });
  term.attachCustomKeyEventHandler(shortcuts);
  tab.link.connect();
}

function select(tab) {
  if (!tab) return;
  const typing = Boolean(active?.term) && document.activeElement === active.term.textarea;
  endSelection();
  hideNotice();
  active = tab;
  for (const other of tabs) if (other.screen) other.screen.hidden = other !== tab;
  open(tab);
  tab.screen.hidden = false;
  refit();
  // On a phone, keep the keyboard as it was; with a mouse, be ready to type.
  if (typing || matchMedia('(pointer: fine)').matches) tab.term.focus();
  if (tab.id) remember.set('active', tab.id);
  paintTabs();
  updateBadge();
  tab.node.scrollIntoView({ block: 'nearest', inline: 'nearest' });
}

function removeTab(tab) {
  const index = tabs.indexOf(tab);
  if (index < 0) return;
  if (tab === active) endSelection();
  tabs.splice(index, 1);
  tab.link?.drop();
  tab.term?.dispose();
  tab.screen?.remove();
  tab.node.remove();
  if (tab !== active) {
    paintTabs();
    return;
  }
  active = null;
  updateBadge();
  if (tabs.length) select(tabs[Math.min(index, tabs.length - 1)]);
  else notice('No terminals open.', [['New terminal', newTerminal], ['Desktop', desktop]]);
}

function newTerminal() {
  if (tabs.length >= limit) {
    toast(`All ${limit} terminals are in use. Close one first.`);
    return;
  }
  select(addTab());
}

function askClose(tab) {
  const busy = !tab.ended && !IDLE_PROGRAM.test(tab.name);
  if (!busy || Date.now() < tab.armedUntil) {
    closeTab(tab);
    return;
  }
  tab.armedUntil = Date.now() + 3000;
  tab.close.textContent = 'Close?';
  tab.close.classList.add('confirm');
  setTimeout(() => {
    tab.close.innerHTML = CLOSE_ICON;
    tab.close.classList.remove('confirm');
  }, 3000);
}

async function closeTab(tab) {
  const id = tab.ended ? null : tab.id;
  if (id) closing.add(id);
  removeTab(tab);
  if (!id) return;
  try {
    await call(`/api/terminal/sessions/${encodeURIComponent(id)}`, 'DELETE');
  } catch (error) {
    if (error.status !== 404) toast(readable(error));
  } finally {
    closing.delete(id);
  }
}

/* ---- connection ---- */

async function explainFailure(tab) {
  tab.ended = true;
  let message = 'Could not open a terminal.';
  try {
    const { sessions, max } = await call('/api/terminal/sessions');
    if (sessions.length >= max) message = `All ${max} terminals are in use. Close one first.`;
  } catch (error) {
    message = readable(error);
  }
  if (!tabs.includes(tab)) return;
  cover(tab, message, 'Try again', () => {
    uncover(tab);
    tab.ended = false;
    tab.link.connect();
  });
}

function changed(tab, state, detail) {
  if (state === 'open') {
    tab.id = tab.link.id;
    uncover(tab);
    setTimeout(refresh, 700); // so the tab soon says what is running
    if (tab === active) remember.set('active', tab.id);
  } else if (state === 'exited') {
    if (detail === 0) {
      removeTab(tab);
      return;
    }
    tab.ended = true;
    tab.id = null;
    tab.term.write(`\r\n\x1b[90m[ended with code ${detail} · Enter closes]\x1b[0m`);
  } else if (state === 'gone') {
    removeTab(tab);
    toast('That terminal had already ended.');
    return;
  } else if (state === 'taken') {
    cover(tab, 'Open on another screen.', 'Use it here', () => {
      uncover(tab);
      tab.link.connect();
    });
  } else if (state === 'failed') {
    explainFailure(tab);
  }
  updateBadge();
}

/** Keeps the tabs in step with shells opened, closed or renamed elsewhere. */
async function refresh() {
  let list;
  try { list = await call('/api/terminal/sessions'); } catch { return; }
  limit = list.max;
  const found = new Map(list.sessions.map((session) => [session.id, session]));
  for (const tab of [...tabs]) {
    const session = tab.id && found.get(tab.id);
    if (session) {
      tab.name = session.name || 'shell';
      tab.listed = true;
      found.delete(tab.id);
    } else if (tab.id && tab.listed && !tab.link?.ready) {
      removeTab(tab);
    }
  }
  // A shell this page is still opening must not be listed a second time.
  if (!tabs.some((tab) => tab.link && !tab.id && !tab.ended)) {
    for (const session of found.values()) {
      if (!closing.has(session.id)) addTab(session);
    }
  }
  if (!active && tabs.length) select(tabs[0]);
  paintTabs();
}

/* ---- typing, copy and paste ---- */

function typed(tab, data) {
  if (tab.ended) {
    if (data === '\r') removeTab(tab);
    return;
  }
  if (!pasting) {
    const result = applyToTyped(data, modifiers.active);
    if (result.used) {
      modifiers.consume();
      paintModifiers();
    }
    data = result.data;
  }
  tab.link.send(data);
}

function press(id) {
  const tab = active;
  if (!tab?.term) return;
  if (tab.ended) return;
  const data = encodeKey(id, modifiers.active, tab.term.modes.applicationCursorKeysMode);
  modifiers.consume();
  paintModifiers();
  endSelection();
  tab.term.scrollToBottom();
  tab.link.send(data);
}

/** The visible screen as text, with wrapped lines joined. */
function screenText(term) {
  const buffer = term.buffer.active;
  let text = '';
  for (let y = buffer.viewportY; y < buffer.viewportY + term.rows; y++) {
    const line = buffer.getLine(y);
    if (!line) continue;
    const continues = buffer.getLine(y + 1)?.isWrapped;
    text += line.translateToString(!continues);
    if (!continues) text += '\n';
  }
  return text;
}

async function writeClipboard(text) {
  try {
    await navigator.clipboard.writeText(text);
    return true;
  } catch {
    const area = make('textarea', 'offscreen');
    area.value = text;
    document.body.append(area);
    area.select();
    const copied = document.execCommand('copy');
    area.remove();
    return copied;
  }
}

async function copy() {
  const term = active?.term;
  if (!term) return;
  const selected = term.hasSelection();
  const text = (selected ? term.getSelection() : screenText(term)).replace(/\n+$/, '');
  if (!text) {
    toast('Nothing to copy.');
    return;
  }
  const copied = await writeClipboard(text);
  endSelection();
  term.clearSelection();
  if (!copied) toast('The browser did not allow copying.');
  else toast(selected ? 'Copied' : 'Screen copied');
}

function pasteText(tab, text) {
  if (!tab?.term || tab.ended) return;
  pasting = true;
  try { tab.term.paste(text); } finally { pasting = false; }
}

function closePasteBox() {
  $('pasteBox').hidden = true;
  $('pasteBox').querySelector('textarea').value = '';
  active?.term?.focus();
}

async function paste() {
  const tab = active;
  if (!tab?.term || tab.ended) return;
  endSelection();
  let text = null;
  try { text = await navigator.clipboard.readText(); } catch { /* not allowed: paste by hand */ }
  if (text === null) {
    $('pasteBox').hidden = false;
    $('pasteBox').querySelector('textarea').focus();
  } else if (!text) {
    toast('The clipboard is empty.');
  } else {
    pasteText(tab, text);
  }
}

function shortcuts(event) {
  if (event.type === 'keydown' && event.ctrlKey && event.shiftKey && !event.altKey && event.code === 'KeyC') {
    event.preventDefault(); // or the browser opens its inspector
    copy();
    return false;
  }
  return true;
}

/* ---- extra keys ---- */

function paintModifiers() {
  for (const name of ['ctrl', 'alt']) {
    const button = document.querySelector(`.key[data-key="${name}"]`);
    button.dataset.state = modifiers[name];
    button.setAttribute('aria-pressed', String(modifiers[name] !== 'off'));
  }
}

function wireKey(button, key) {
  let timer = 0;
  let repeat = 0;
  let startY = 0;
  let held = false;
  let popup = null;
  const stop = () => {
    clearTimeout(timer);
    clearInterval(repeat);
    button.classList.remove('pressed');
    popup?.remove();
    popup = null;
  };
  const showPopup = () => {
    if (popup) return;
    popup = make('span', 'popup', key.popup.label);
    button.append(popup);
  };
  button.addEventListener('pointerdown', (event) => {
    event.preventDefault(); // keep the phone keyboard open
    stop();
    button.setPointerCapture?.(event.pointerId);
    startY = event.clientY;
    held = false;
    button.classList.add('pressed');
    navigator.vibrate?.(8);
    if (key.modifier) {
      timer = setTimeout(() => {
        held = true;
        modifiers.lock(key.id);
        paintModifiers();
      }, LONG_PRESS_MS);
    } else if (key.popup) {
      timer = setTimeout(showPopup, LONG_PRESS_MS);
    } else {
      press(key.id);
      if (key.repeat) timer = setTimeout(() => { repeat = setInterval(() => press(key.id), 60); }, 400);
    }
  });
  button.addEventListener('pointermove', (event) => {
    // As in Termux, swiping up from a key gives its second character.
    if (key.popup && button.classList.contains('pressed') && startY - event.clientY > 24) showPopup();
  });
  button.addEventListener('pointerup', () => {
    if (!button.classList.contains('pressed')) return;
    if (key.modifier) {
      if (!held) {
        modifiers.tap(key.id);
        paintModifiers();
      }
    } else if (key.popup) {
      press(popup ? key.popup.id : key.id);
    }
    stop();
  });
  button.addEventListener('pointercancel', stop);
  button.addEventListener('contextmenu', (event) => event.preventDefault());
}

function buildKeys() {
  for (const key of KEY_ROWS.flat()) {
    const button = make('button', 'key', key.label);
    button.dataset.key = key.id;
    button.setAttribute('aria-label', key.aria || key.label);
    if (key.modifier) button.setAttribute('aria-pressed', 'false');
    wireKey(button, key);
    $('extraKeys').append(button);
  }
}

/* ---- selection ---- */

// Positions are cell numbers counted through the whole scrollback.
let selection = null;

function cellSize(term) {
  const box = term.element.querySelector('.xterm-screen').getBoundingClientRect();
  return { box, width: box.width / term.cols, height: box.height / term.rows };
}

function cellAt(term, x, y) {
  const { box, width, height } = cellSize(term);
  const col = Math.min(term.cols - 1, Math.max(0, Math.floor((x - box.left) / width)));
  const row = Math.min(term.rows - 1, Math.max(0, Math.floor((y - box.top) / height)));
  return (row + term.buffer.active.viewportY) * term.cols + col;
}

function charAt(term, index) {
  const cell = term.buffer.active.getLine(Math.floor(index / term.cols))?.getCell(index % term.cols);
  if (!cell) return ' ';
  return cell.getWidth() === 0 ? 'x' : cell.getChars() || ' '; // width 0: right half of a wide character
}

/** Whether cell `index` belongs to the same line of text as the one before it. */
const joined = (term, index) => index % term.cols !== 0
  || Boolean(term.buffer.active.getLine(index / term.cols)?.isWrapped);

function wordAt(term, index) {
  let start = index;
  let end = index;
  if (!SEPARATORS.test(charAt(term, index))) {
    while (start > 0 && joined(term, start) && !SEPARATORS.test(charAt(term, start - 1))) start -= 1;
    while (joined(term, end + 1) && !SEPARATORS.test(charAt(term, end + 1))) end += 1;
  }
  return { anchor: start, focus: end };
}

function placeHandles() {
  const screen = active?.screen;
  if (!screen) return;
  screen.querySelectorAll('.handle').forEach((handle) => handle.remove());
  if (!selection) return;
  const { term } = active;
  const { box, width, height } = cellSize(term);
  const origin = screen.getBoundingClientRect();
  const from = Math.min(selection.anchor, selection.focus);
  const to = Math.max(selection.anchor, selection.focus);
  for (const [which, index] of [['start', from], ['end', to]]) {
    const row = Math.floor(index / term.cols) - term.buffer.active.viewportY;
    if (row < 0 || row >= term.rows) continue;
    const handle = make('div', `handle ${which}`);
    handle.dataset.end = which;
    const col = (index % term.cols) + (which === 'end' ? 1 : 0);
    handle.style.left = `${box.left - origin.left + col * width}px`;
    handle.style.top = `${box.top - origin.top + (row + 1) * height}px`;
    screen.append(handle);
    // Near a side edge the handle hangs the other way, so it stays on the screen.
    const x = box.left - origin.left + col * width;
    const room = handle.offsetWidth;
    handle.classList.toggle('flipped', which === 'start' ? x < room : x > origin.width - room);
  }
}

function applySelection() {
  const { term } = active;
  const from = Math.min(selection.anchor, selection.focus);
  const to = Math.max(selection.anchor, selection.focus);
  term.select(from % term.cols, Math.floor(from / term.cols), to - from + 1);
  $('selectionBar').hidden = false;
  placeHandles();
}

function endSelection() {
  if (!selection) return;
  selection = null;
  active?.term?.clearSelection();
  $('selectionBar').hidden = true;
  document.querySelectorAll('.handle').forEach((handle) => handle.remove());
}

/* ---- touch ---- */

let gesture = null;
let fling = 0;

const span = (a, b) => Math.hypot(a.clientX - b.clientX, a.clientY - b.clientY) || 1;

/** Moves through the history, or hands a full-screen program its scroll steps. */
function scroll(lines, x, y) {
  const { term } = active;
  if (term.buffer.active.type === 'normal' && term.modes.mouseTrackingMode === 'none') {
    term.scrollLines(lines);
    return;
  }
  // xterm turns each wheel step into the arrow key or mouse report the program asked for.
  const target = term.element.querySelector('.xterm-screen');
  for (let i = 0; i < Math.abs(lines); i++) {
    target.dispatchEvent(new WheelEvent('wheel', {
      deltaY: Math.sign(lines), deltaMode: WheelEvent.DOM_DELTA_LINE,
      clientX: x, clientY: y, bubbles: true, cancelable: true,
    }));
  }
}

/** Selecting past the top or bottom brings more of the history into reach. */
function scrollAtEdge(y) {
  const { box, height } = cellSize(active.term);
  if (y < box.top + height) active.term.scrollLines(-1);
  else if (y > box.bottom - height) active.term.scrollLines(1);
}

function momentum(velocity, x, y) {
  let rest = 0;
  let last = performance.now();
  const step = (now) => {
    if (!active?.term) return;
    const elapsed = Math.min(40, Math.max(0, now - last));
    last = now;
    velocity *= 0.95 ** (elapsed / 16);
    rest += velocity * elapsed;
    const { height } = cellSize(active.term);
    const lines = Math.trunc(rest / height);
    if (lines) {
      rest -= lines * height;
      scroll(-lines, x, y);
    }
    if (Math.abs(velocity) > 0.05) fling = requestAnimationFrame(step);
  };
  fling = requestAnimationFrame(step);
}

function tap() {
  if (selection) {
    endSelection();
    return;
  }
  const { textarea } = active.term;
  if (document.activeElement === textarea) textarea.blur(); // brings a dismissed keyboard back
  active.term.focus();
}

/**
 * A finger's events stay with the element it first touched, and xterm replaces
 * that element whenever it redraws the text. Listening on the element itself
 * keeps the gesture going after that.
 */
function follow(target) {
  target.addEventListener('touchmove', touchMove, { passive: false });
  target.addEventListener('touchend', touchEnd, { passive: false });
  target.addEventListener('touchcancel', touchCancel);
}

function touchCancel() {
  clearTimeout(gesture?.timer);
  gesture = null;
}

function touchStart(event) {
  cancelAnimationFrame(fling);
  if (!active?.term || event.target.closest('button, .cover, #selectionBar')) return;
  event.preventDefault(); // no imitation mouse: xterm must not start its own selection
  event.stopPropagation();
  follow(event.target);
  const [first, second] = event.touches;
  clearTimeout(gesture?.timer);
  if (second) {
    gesture = { mode: 'pinch', distance: span(first, second), size: fontSize };
    return;
  }
  const handle = event.target.closest('.handle');
  if (handle && selection) {
    // Drag one end and leave the other.
    const from = Math.min(selection.anchor, selection.focus);
    const to = Math.max(selection.anchor, selection.focus);
    selection = handle.dataset.end === 'start' ? { anchor: to, focus: from } : { anchor: from, focus: to };
    // The finger is below the text: remember how far, so the end moves as the finger does.
    const { term } = active;
    const { box, width, height } = cellSize(term);
    const col = selection.focus % term.cols;
    const row = Math.floor(selection.focus / term.cols) - term.buffer.active.viewportY;
    gesture = {
      mode: 'handle',
      dx: box.left + (col + 0.5) * width - first.clientX,
      dy: box.top + (row + 0.5) * height - first.clientY,
    };
    return;
  }
  const { clientX: x, clientY: y } = first;
  gesture = { mode: 'wait', x, y, lastY: y, rest: 0, velocity: 0, time: performance.now() };
  gesture.timer = setTimeout(() => {
    if (gesture?.mode !== 'wait' || !active?.term) return;
    gesture.mode = 'select';
    selection = wordAt(active.term, cellAt(active.term, x, y));
    gesture.word = { ...selection };
    navigator.vibrate?.(15);
    applySelection();
  }, LONG_PRESS_MS);
}

function touchMove(event) {
  if (!gesture || !active?.term) return;
  event.preventDefault();
  event.stopPropagation();
  const [first, second] = event.touches;
  if (gesture.mode === 'pinch') {
    if (second) setFontSize(Math.round(gesture.size * span(first, second) / gesture.distance));
    return;
  }
  const { clientX: x, clientY: y } = first;
  if (gesture.mode === 'wait') {
    if (Math.hypot(x - gesture.x, y - gesture.y) < 10) return;
    clearTimeout(gesture.timer);
    gesture.mode = 'scroll';
  }
  if (gesture.mode === 'scroll') {
    const now = performance.now();
    const moved = y - gesture.lastY;
    gesture.velocity = moved / Math.max(1, now - gesture.time);
    gesture.time = now;
    gesture.lastY = y;
    gesture.rest += moved;
    const { height } = cellSize(active.term);
    const lines = Math.trunc(gesture.rest / height);
    if (lines) {
      gesture.rest -= lines * height;
      scroll(-lines, x, y);
    }
  } else if (selection && gesture.mode === 'select') {
    scrollAtEdge(y);
    // Grows from the whole word that was pressed.
    const index = cellAt(active.term, x, y);
    selection = index < gesture.word.anchor
      ? { anchor: gesture.word.focus, focus: index }
      : { anchor: gesture.word.anchor, focus: Math.max(index, gesture.word.focus) };
    applySelection();
  } else if (selection && gesture.mode === 'handle') {
    scrollAtEdge(y + gesture.dy);
    selection.focus = cellAt(active.term, x + gesture.dx, y + gesture.dy);
    applySelection();
  }
}

function touchEnd(event) {
  if (!gesture) return;
  event.preventDefault();
  event.stopPropagation();
  if (event.touches.length) return; // a finger is still down
  const done = gesture;
  gesture = null;
  clearTimeout(done.timer);
  if (!active?.term) return;
  if (done.mode === 'wait') tap();
  else if (done.mode === 'scroll' && performance.now() - done.time < 80) momentum(done.velocity, done.x, done.y);
}

/* ---- size and life cycle ---- */

let fitFrame = 0;
function refit() {
  cancelAnimationFrame(fitFrame);
  fitFrame = requestAnimationFrame(() => {
    if (!active?.term || active.screen.hidden) return;
    active.fit.fit();
    placeHandles();
  });
}

function setFontSize(size) {
  const next = clampFont(size);
  if (next === fontSize) return;
  fontSize = next;
  remember.set('font', String(fontSize));
  for (const tab of tabs) if (tab.term) tab.term.options.fontSize = fontSize;
  refit();
}

/** Follows the space left above the phone keyboard. */
function layout() {
  const height = window.visualViewport?.height ?? window.innerHeight;
  document.documentElement.style.setProperty('--app-height', `${height}px`);
  window.scrollTo(0, 0);
  refit();
}

function wire() {
  // A tap on a button must not take focus away, or the phone keyboard closes.
  for (const bar of [$('bar'), $('selectionBar')]) {
    bar.addEventListener('pointerdown', (event) => {
      if (event.target.closest('button')) event.preventDefault();
    });
  }
  $('newTab').addEventListener('click', newTerminal);
  $('copy').addEventListener('click', copy);
  $('paste').addEventListener('click', paste);
  $('smaller').addEventListener('click', () => setFontSize(fontSize - 1));
  $('larger').addEventListener('click', () => setFontSize(fontSize + 1));
  $('selectionBar').addEventListener('click', (event) => {
    const action = event.target.closest('button')?.dataset.act;
    if (action === 'copy') copy();
    else if (action === 'paste') paste();
    else if (action === 'done') endSelection();
    else if (action === 'all' && active?.term) {
      selection = { anchor: 0, focus: active.term.buffer.active.length * active.term.cols - 1 };
      applySelection();
    }
  });

  const area = $('pasteBox').querySelector('textarea');
  const send = () => {
    const text = area.value;
    closePasteBox();
    if (text) pasteText(active, text);
  };
  area.addEventListener('paste', () => setTimeout(send, 0)); // pasted by hand: send at once
  $('pasteSend').addEventListener('click', send);
  $('pasteCancel').addEventListener('click', closePasteBox);

  screens.addEventListener('touchstart', touchStart, { capture: true, passive: false });
  screens.addEventListener('touchmove', touchMove, { capture: true, passive: false });
  screens.addEventListener('touchend', touchEnd, { capture: true, passive: false });
  screens.addEventListener('touchcancel', touchCancel, { capture: true });
  screens.addEventListener('contextmenu', (event) => {
    if (gesture) event.preventDefault(); // the browser's own long-press menu
  });

  window.visualViewport?.addEventListener('resize', layout);
  window.visualViewport?.addEventListener('scroll', () => window.scrollTo(0, 0));
  window.addEventListener('resize', layout);
  new ResizeObserver(refit).observe(screens);

  // A phone that slept or changed network gets fresh connections at once.
  let hiddenAt = 0;
  const reconnect = () => { for (const tab of tabs) tab.link?.refresh(); };
  document.addEventListener('visibilitychange', () => {
    if (document.visibilityState === 'hidden') {
      hiddenAt = Date.now();
      return;
    }
    if (hiddenAt && Date.now() - hiddenAt > 30000) reconnect();
    refresh();
  });
  window.addEventListener('online', reconnect);
  setInterval(() => { if (document.visibilityState === 'visible') refresh(); }, 4000);
}

async function start() {
  hideNotice();
  let list;
  try {
    list = await call('/api/terminal/sessions');
  } catch (error) {
    notice(readable(error), [['Try again', start], ['Desktop', desktop]]);
    return;
  }
  limit = list.max;
  for (const session of list.sessions) {
    if (!tabs.some((tab) => tab.id === session.id)) addTab(session);
  }
  if (!tabs.length) {
    newTerminal();
    return;
  }
  // The one used here last, or else one that no other screen is showing.
  const last = remember.get('active');
  const spare = list.sessions.find((session) => !session.attached);
  select(tabs.find((tab) => tab.id === last)
    || tabs.find((tab) => tab.id === spare?.id)
    || tabs[0]);
}

buildKeys();
wire();
layout();
start();
