// The Meshlyn on-screen keyboard for touch viewers: layers, sticky modifiers, fn, and an
// editor for resizing and moving keys. Ported from the Mesh Android keyboard (KeyboardView.kt),
// which came from https://github.com/franc417/remote-hid. MIT licence: see mesh-keyboard.LICENSE.

import {
  CODE_RIGHT_CLICK, defaultLayout, displayedKey, findLayer, isFnToggle, isModifierLook, isSpacer, isSticky,
  layerTarget, moveKey, parseLayout, resizeKey, resolveTap, rowWeight, serialize, setRowHeight,
} from './mesh-keyboard-layout.js';

const LAYOUT_KEY = 'meshlyn.keyboard.layout';
const HAPTICS_KEY = 'meshlyn.keyboard.haptics';
const MODE_KEY = 'meshlyn.keyboard.mode';
const SIZE_KEY = 'meshlyn.keyboard.size';
const PLACE_KEY = 'meshlyn.keyboard.place';
// A phone held sideways has no room for a docked keyboard, so there it floats over the picture.
const FLOATING_QUERY = '(orientation: landscape) and (max-height: 520px)';
// Sideways sizing copied from the Android app: the full-width keyboard is scaled
// down as one piece. Big is at most half the screen high; small is 70% of big.
const BIG_HEIGHT_SHARE = 0.5;
const SMALL_SHARE_OF_BIG = 0.7;
const MIN_SCALE = 0.3;
const NATURAL_UNIT = 42;
const HAPTICS = [['off', 0], ['light', 8], ['medium', 16], ['strong', 30]];
const REPEATING = new Set(['Backspace', 'ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight']);
const REPEAT_DELAY_MS = 400;
const REPEAT_EVERY_MS = 60;
const WIRE = { shift: 'ShiftLeft', ctrl: 'ControlLeft', alt: 'AltLeft', meta: 'MetaLeft', Meta: 'MetaLeft' };

export const wireCode = (code) => WIRE[code] || code;

function load(name) {
  try { return globalThis.localStorage?.getItem(name) ?? null; } catch { return null; }
}
function store(name, value) {
  try {
    if (value === null) globalThis.localStorage?.removeItem(name);
    else globalThis.localStorage?.setItem(name, value);
  } catch { /* private mode or storage disabled: the setting just isn't kept */ }
}

export const preferredKeyboard = () => (load(MODE_KEY) === 'system' ? 'system' : 'mesh');
export const rememberKeyboard = (mode) => store(MODE_KEY, mode);

/** Sends what a resolved tap means. `input` is the viewer's input controller. */
export function performTap(action, input) {
  if (action.type === 'modifier') input.toggleModifier(wireCode(action.mod));
  else if (action.type === 'unicode') input.typeText(String.fromCodePoint(parseInt(action.hex, 16)));
  else if (action.type === 'key') sendKey(input, action.code, action.mods);
}

function sendKey(input, code, mods) {
  if (code === CODE_RIGHT_CLICK) {
    input.mouseButtonDown(2);
    input.mouseButtonUp(2);
    return;
  }
  const wire = wireCode(code);
  if (mods.length === 1 && mods[0] === 'shift') input.keyTap(wire, true);
  else if (mods.length) input.keyChord(mods.map(wireCode), wire);
  // A latched Ctrl with C, X or V goes through keyCombo so the clipboard is synced as well.
  else if (/^Key[CVX]$/.test(wire) && input.hasModifier('ControlLeft') && !input.hasModifier('AltLeft')) {
    input.keyCombo('ControlLeft', wire);
  } else input.keyTap(wire);
}

export function createMeshKeyboard({ root, input, onResize, onSystemKeyboard, onHide }) {
  const saved = load(LAYOUT_KEY);
  let layout = (saved && parseLayout(saved).layout) || defaultLayout();
  let layerName = layout.layers[0].name;
  let fnActive = false;
  let editing = false;
  let textOpen = false;
  let selected = null; // { row, key }
  let drag = null;
  let haptics = Math.max(0, HAPTICS.findIndex(([name]) => name === (load(HAPTICS_KEY) || 'light')));
  let rowsHost = null;
  let big = load(SIZE_KEY) === 'big';
  // Where the floating keyboard sits, as a share of the free space: centred at the bottom to start with.
  let spot = (load(PLACE_KEY) || '0.5,1').split(',').map(Number);
  if (spot.length !== 2 || !spot.every((v) => v >= 0 && v <= 1)) spot = [0.5, 1];
  const pressed = new Map(); // pointerId -> { cell, timer }

  const doc = root.ownerDocument;
  const el = (tag, className, text) => {
    const node = doc.createElement(tag);
    if (className) node.className = className;
    if (text !== undefined) node.textContent = text;
    return node;
  };
  const button = (label, onClick, className = 'mkTool') => {
    const node = el('button', className, label);
    node.type = 'button';
    node.addEventListener('pointerdown', (e) => e.preventDefault()); // keep focus where it is
    node.onclick = onClick;
    return node;
  };
  const rows = () => findLayer(layout, layerName).rows;
  const buzz = () => {
    const ms = HAPTICS[haptics][1];
    if (ms) try { globalThis.navigator?.vibrate?.(ms); } catch { /* not supported */ }
  };

  const isFloating = () => Boolean(doc.defaultView?.matchMedia?.(FLOATING_QUERY).matches);

  let scale = 1;
  function moveTo(left, top) {
    const room = [doc.defaultView.innerWidth - root.offsetWidth * scale, doc.defaultView.innerHeight - root.offsetHeight * scale];
    const at = [left, top].map((v, i) => Math.min(Math.max(0, v), Math.max(0, room[i])));
    root.style.left = at[0] + 'px';
    root.style.top = at[1] + 'px';
    return at.map((v, i) => (room[i] > 0 ? v / room[i] : spot[i]));
  }

  /** Docked along the bottom, or floating and sized for a sideways phone. */
  function place() {
    const floating = !root.hidden && isFloating();
    root.classList.toggle('floating', floating);
    if (!floating) {
      for (const name of ['left', 'top', 'width', 'transform']) root.style[name] = '';
      root.style.removeProperty('--mk-unit');
      root.style.removeProperty('--mk-font');
      scale = 1;
      return;
    }
    const { innerWidth, innerHeight } = doc.defaultView;
    root.style.width = innerWidth + 'px';
    root.style.setProperty('--mk-unit', NATURAL_UNIT + 'px');
    root.style.setProperty('--mk-font', '17px');
    const full = Math.min(innerWidth / root.offsetWidth, (innerHeight * BIG_HEIGHT_SHARE) / root.offsetHeight);
    scale = big || editing ? full : Math.max(full * SMALL_SHARE_OF_BIG, Math.min(MIN_SCALE, full));
    root.style.transform = 'scale(' + scale.toFixed(4) + ')';
    moveTo(spot[0] * (innerWidth - root.offsetWidth * scale), spot[1] * (innerHeight - root.offsetHeight * scale));
  }

  function commit(next) {
    if (next === layout) return;
    layout = next;
    store(LAYOUT_KEY, serialize(layout));
  }

  function release(pointerId) {
    const held = pressed.get(pointerId);
    if (!held) return;
    clearTimeout(held.timer);
    held.cell.classList.remove('pressed');
    pressed.delete(pointerId);
  }
  const releaseAll = () => [...pressed.keys()].forEach(release);

  function updateModifiers() {
    for (const cell of root.querySelectorAll('[data-mod]')) {
      cell.setAttribute('aria-pressed', String(input.hasModifier(wireCode(cell.dataset.mod))));
    }
  }

  function renderKey(item, total, r, i) {
    const shown = displayedKey(item, fnActive, editing);
    const cell = el(isSpacer(item) && !editing ? 'span' : 'button', 'mkKey');
    cell.style.width = (item.weight / total) * 100 + '%';
    cell.dataset.r = r;
    cell.dataset.k = i;
    if (cell.tagName === 'SPAN') return cell;
    cell.type = 'button';
    const cap = el('span', 'mkCap', isSpacer(item) ? '\u00B7' : shown.label);
    if (shown.label.length > 1) cap.classList.add('word');
    if (isModifierLook(item)) cell.classList.add('mod');
    cell.append(cap);
    if (isSticky(item) && !editing) cell.dataset.mod = item.code;
    const on = (isFnToggle(item) && fnActive) ||
      (layerTarget(item) === layerName && layerName !== layout.layers[0].name);
    if (on) cell.setAttribute('aria-pressed', 'true');
    if (selected?.row === r && selected.key === i) cell.classList.add('selected');
    return cell;
  }

  /** The handle that drags the floating keyboard around. */
  function renderGrip() {
    const grip = button('\u283F Move', null, 'mkTool mkGrip');
    grip.addEventListener('pointerdown', (e) => {
      drag = {
        id: e.pointerId, kind: 'place', x: e.clientX, y: e.clientY,
        left: root.offsetLeft, top: root.offsetTop,
      };
    });
    // Otherwise the browser reads the drag as a fling and swallows the next tap.
    grip.addEventListener('touchmove', (e) => e.preventDefault(), { passive: false });
    return grip;
  }

  function renderStrip() {
    const strip = el('div', 'mkStrip');
    if (isFloating()) strip.append(renderGrip());
    if (!editing) {
      strip.append(
        button('Phone keyboard', () => onSystemKeyboard?.()),
        button('Layout', () => setEditing(true)),
      );
      if (isFloating()) {
        strip.append(button(big ? 'Smaller' : 'Bigger', () => {
          big = !big;
          store(SIZE_KEY, big ? 'big' : 'small');
          render();
        }));
      }
      strip.append(button('Hide \u2304', () => onHide?.(), 'mkTool mkEnd'));
      return strip;
    }
    const names = layout.layers.map((l) => l.name);
    const nudge = (delta) => {
      const current = selected && rows()[selected.row];
      if (current) commit(setRowHeight(layout, layerName, selected.row, current.height + delta));
      render();
    };
    strip.append(
      button('Page: ' + layerName, () => {
        layerName = names[(names.indexOf(layerName) + 1) % names.length];
        selected = null;
        render();
      }),
      button('Row \u2212', () => nudge(-0.1)),
      button('Row +', () => nudge(0.1)),
      button('Text', () => {
        textOpen = !textOpen;
        render();
      }),
      button('Reset', () => {
        if (globalThis.confirm && !globalThis.confirm('Restore the default keyboard layout?')) return;
        layout = defaultLayout();
        store(LAYOUT_KEY, null);
        layerName = layout.layers[0].name;
        selected = null;
        textOpen = false;
        render();
      }),
      button('Vibrate: ' + HAPTICS[haptics][0], () => {
        haptics = (haptics + 1) % HAPTICS.length;
        store(HAPTICS_KEY, HAPTICS[haptics][0]);
        buzz();
        render();
      }),
      button('Done', () => setEditing(false), 'mkTool mkEnd'),
    );
    return strip;
  }

  /** The layout as text, to copy elsewhere or to paste a layout in. */
  function renderText() {
    const box = el('div', 'mkText');
    const area = el('textarea');
    area.value = serialize(layout);
    area.spellcheck = false;
    area.setAttribute('aria-label', 'Keyboard layout text');
    const problems = el('pre', 'mkErrors');
    const apply = button('Apply', () => {
      const result = parseLayout(area.value);
      if (!result.layout) {
        problems.textContent = result.errors.slice(0, 6).join('\n');
        onResize?.();
        return;
      }
      commit(result.layout);
      layerName = layout.layers[0].name;
      selected = null;
      textOpen = false;
      render();
    });
    box.append(area, problems, apply);
    return box;
  }

  function render() {
    releaseAll();
    rowsHost = el('div', 'mkRows');
    rows().forEach((r, ri) => {
      const line = el('div', 'mkRow');
      line.style.setProperty('--mk-h', String(r.height));
      const total = rowWeight(r);
      r.keys.forEach((item, ki) => line.append(renderKey(item, total, ri, ki)));
      rowsHost.append(line);
    });
    rowsHost.addEventListener('pointerdown', onPointerDown);
    root.classList.toggle('editing', editing);
    root.replaceChildren(renderStrip(), editing && textOpen ? renderText() : rowsHost);
    updateModifiers();
    place();
    onResize?.();
  }

  function setEditing(on) {
    editing = on;
    textOpen = false;
    selected = null;
    drag = null;
    fnActive = false;
    render();
  }

  function tap(item) {
    const action = resolveTap(item, {
      fnActive, editing, currentLayer: layerName, defaultLayer: layout.layers[0].name,
    });
    if (action.type === 'fn') {
      fnActive = !fnActive;
      render();
    } else if (action.type === 'layer') {
      if (!findLayer(layout, action.name)) return;
      layerName = action.name;
      render();
    } else {
      performTap(action, input);
      updateModifiers();
    }
  }

  function onPointerDown(event) {
    event.preventDefault();
    const cell = event.target.closest?.('button.mkKey');
    if (!cell) return;
    const r = Number(cell.dataset.r);
    const i = Number(cell.dataset.k);
    const item = rows()[r]?.keys[i];
    if (!item) return;
    if (editing) {
      const box = cell.getBoundingClientRect();
      selected = { row: r, key: i };
      for (const other of root.querySelectorAll('.selected')) other.classList.remove('selected');
      cell.classList.add('selected');
      drag = {
        id: event.pointerId,
        kind: event.clientX > box.right - Math.min(18, box.width * 0.4) ? 'resize' : 'move',
        x: event.clientX,
        y: event.clientY,
        layout,
        weight: item.weight,
        line: cell.parentElement,
        moved: false,
        target: null,
      };
      return;
    }
    release(event.pointerId);
    cell.classList.add('pressed');
    const held = { cell, timer: 0 };
    pressed.set(event.pointerId, held);
    buzz();
    const shown = displayedKey(item, fnActive, false);
    tap(item);
    if (REPEATING.has(shown.code) && pressed.get(event.pointerId) === held) {
      const again = () => {
        tap(item);
        held.timer = setTimeout(again, REPEAT_EVERY_MS);
      };
      held.timer = setTimeout(again, REPEAT_DELAY_MS);
    }
  }

  function onPointerMove(event) {
    if (!drag || event.pointerId !== drag.id) return;
    const dx = event.clientX - drag.x;
    if (drag.kind === 'place') {
      spot = moveTo(drag.left + dx, drag.top + event.clientY - drag.y);
      return;
    }
    if (!drag.moved && Math.hypot(dx, event.clientY - drag.y) < 8) return;
    drag.moved = true;
    const { row: r, key: i } = selected;
    if (drag.kind === 'resize') {
      const startRow = findLayer(drag.layout, layerName).rows[r];
      const perPx = rowWeight(startRow) / Math.max(1, drag.line.clientWidth);
      layout = resizeKey(drag.layout, layerName, r, i, drag.weight + dx * perPx);
      const current = rows()[r];
      const total = rowWeight(current);
      [...drag.line.children].forEach((node, n) => {
        node.style.width = (current.keys[n].weight / total) * 100 + '%';
      });
      return;
    }
    for (const node of root.querySelectorAll('.drop')) node.classList.remove('drop');
    const over = doc.elementFromPoint(event.clientX, event.clientY)?.closest('.mkKey');
    drag.target = null;
    if (!over || !rowsHost.contains(over)) return;
    const box = over.getBoundingClientRect();
    const toRow = Number(over.dataset.r);
    // Moving into another row drops after the key when the finger is on its right half.
    const after = toRow !== r && event.clientX > box.left + box.width / 2 ? 1 : 0;
    drag.target = { row: toRow, key: Number(over.dataset.k) + after };
    over.classList.add('drop');
  }

  function onPointerUp(event) {
    release(event.pointerId);
    if (!drag || event.pointerId !== drag.id) return;
    const { kind, moved, target, layout: before } = drag;
    drag = null;
    if (kind === 'place') {
      store(PLACE_KEY, spot.map((v) => v.toFixed(3)).join(','));
      return;
    }
    if (!moved || event.type === 'pointercancel') {
      layout = before;
    } else if (kind === 'resize') {
      store(LAYOUT_KEY, serialize(layout));
    } else if (target) {
      const next = moveKey(layout, layerName, selected.row, selected.key, target.row, target.key);
      if (next !== layout) selected = { row: target.row, key: Math.min(target.key, findLayer(next, layerName).rows[target.row].keys.length - 1) };
      commit(next);
    }
    render();
  }

  const view = doc.defaultView;
  view?.addEventListener('pointermove', onPointerMove, true);
  view?.addEventListener('pointerup', onPointerUp, true);
  view?.addEventListener('pointercancel', onPointerUp, true);
  view?.addEventListener('blur', releaseAll);
  root.addEventListener('contextmenu', (e) => e.preventDefault());

  return {
    isOpen: () => !root.hidden,
    isFloating: () => !root.hidden && isFloating(),
    /** Call after the screen changes size or orientation. */
    relayout() {
      if (root.hidden) return;
      if (root.classList.contains('floating') !== isFloating()) render();
      else place();
    },
    open() {
      layerName = layout.layers[0].name;
      fnActive = false;
      editing = false;
      selected = null;
      root.hidden = false;
      render();
    },
    close() {
      releaseAll();
      drag = null;
      editing = false;
      root.hidden = true;
      root.replaceChildren();
    },
    updateModifiers,
  };
}
