import test from 'node:test';
import assert from 'node:assert/strict';
import {
  defaultLayout, displayedKey, findLayer, moveKey, parseLayout, resizeKey, resolveTap, rowWeight, serialize,
  setRowHeight,
} from '../web/mesh-keyboard-layout.js';
import { performTap } from '../web/mesh-keyboard.js';

const rowsOf = (layout, name) => findLayer(layout, name).rows;
const labels = (row) => row.keys.map((k) => k.label).join('');
const state = { fnActive: false, editing: false, currentLayer: 'letters', defaultLayer: 'letters' };

function fakeInput(latched = []) {
  const calls = [];
  const record = (name) => (...args) => calls.push([name, ...args]);
  return {
    calls,
    hasModifier: (code) => latched.includes(code),
    keyTap: record('keyTap'),
    keyChord: record('keyChord'),
    keyCombo: record('keyCombo'),
    typeText: record('typeText'),
    toggleModifier: record('toggleModifier'),
    mouseButtonDown: record('down'),
    mouseButtonUp: record('up'),
  };
}

test('the default layout survives a round trip through the text format', () => {
  const layout = defaultLayout();
  const parsed = parseLayout(serialize(layout));
  assert.deepEqual(parsed.errors, []);
  assert.deepEqual(parsed.layout, layout);
});

test('a layout copied from the Android app parses', () => {
  const text = 'remote-hid keyboard layout v1\n\nlayer letters\nrow 1.0  q|KeyQ  \\||Backslash|1.5|shift  e\\sf|layer:letters\n';
  const { layout, errors } = parseLayout(text);
  assert.deepEqual(errors, []);
  assert.deepEqual(layout.layers[0].rows[0].keys.map((k) => k.label), ['q', '|', 'e f']);
});

test('bad layout text is reported and not applied', () => {
  for (const body of [
    'nonsense',
    'remote-hid keyboard layout v1\nlayer a\nrow 1.0 x|Nope',
    'remote-hid keyboard layout v1\nlayer a\nrow 1.0 x|layer:missing',
    'remote-hid keyboard layout v1\nlayer a\nrow 9 x|KeyX',
    'remote-hid keyboard layout v1\nlayer a\nrow 1.0 x|unicode|1||d800',
  ]) {
    const { layout, errors } = parseLayout(body);
    assert.equal(layout, null, body);
    assert.ok(errors.length, body);
  }
});

test('fn changes plain keys and leaves shifted ones alone', () => {
  const layout = defaultLayout();
  const one = rowsOf(layout, 'letters')[1].keys[0];
  const at = rowsOf(layout, 'symbols1')[1].keys[0];
  assert.equal(displayedKey(one, true, false).code, 'F1');
  assert.equal(displayedKey(one, true, true).code, 'Digit1');
  assert.equal(displayedKey(at, true, false).code, 'Digit2');
});

test('tapping the toggle of the current layer goes back to the first layer', () => {
  const toggle = rowsOf(defaultLayout(), 'letters').at(-1).keys[0];
  assert.deepEqual(resolveTap(toggle, state), { type: 'layer', name: 'symbols1' });
  assert.deepEqual(resolveTap(toggle, { ...state, currentLayer: 'symbols1' }), { type: 'layer', name: 'letters' });
});

test('resizing keeps the row total and the minimum width', () => {
  const layout = defaultLayout();
  const before = rowsOf(layout, 'letters')[2];
  const after = rowsOf(resizeKey(layout, 'letters', 2, 0, 50), 'letters')[2];
  assert.ok(Math.abs(rowWeight(after) - rowWeight(before)) < 0.1);
  assert.ok(after.keys.every((k) => k.weight >= 0.5));
  assert.equal(rowsOf(layout, 'letters')[2], before, 'the input layout is not changed');
});

test('keys move within and across rows, and a row is never emptied', () => {
  const layout = defaultLayout();
  assert.equal(labels(rowsOf(moveKey(layout, 'letters', 2, 0, 2, 2), 'letters')[2]).slice(0, 3), 'weq');
  const across = rowsOf(moveKey(layout, 'letters', 2, 0, 1, 0), 'letters');
  assert.equal(labels(across[1]).slice(0, 2), 'q1');
  assert.equal(labels(across[2])[0], 'w');
  const single = parseLayout('remote-hid keyboard layout v1\nlayer a\nrow 1 x|KeyX\nrow 1 y|KeyY').layout;
  assert.equal(moveKey(single, 'a', 0, 0, 1, 0), single);
  assert.equal(setRowHeight(single, 'a', 0, 99).layers[0].rows[0].height, 2.5);
});

test('taps are sent through the viewer input controller', () => {
  const send = (action, latched) => {
    const input = fakeInput(latched);
    performTap(action, input);
    return input.calls;
  };
  const press = (code, mods = []) => ({ type: 'key', code, mods });
  assert.deepEqual(send(press('KeyA')), [['keyTap', 'KeyA']]);
  assert.deepEqual(send(press('Digit2', ['shift'])), [['keyTap', 'Digit2', true]]);
  assert.deepEqual(send(press('Tab', ['ctrl', 'alt'])), [['keyChord', ['ControlLeft', 'AltLeft'], 'Tab']]);
  assert.deepEqual(send(press('Meta')), [['keyTap', 'MetaLeft']]);
  assert.deepEqual(send(press('KeyV'), ['ControlLeft']), [['keyCombo', 'ControlLeft', 'KeyV']]);
  assert.deepEqual(send(press('MouseRight')), [['down', 2], ['up', 2]]);
  assert.deepEqual(send({ type: 'unicode', hex: '20ac' }), [['typeText', '\u20ac']]);
  assert.deepEqual(send({ type: 'modifier', mod: 'shift' }), [['toggleModifier', 'ShiftLeft']]);
});
