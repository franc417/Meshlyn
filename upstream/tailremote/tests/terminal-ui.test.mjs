// The terminal screen's key handling and its connection to a shell.
import test from 'node:test';
import assert from 'node:assert/strict';
import { KEY_ROWS, Modifiers, applyToTyped, encodeKey, withModifiers } from '../web/terminal/keys.js';
import { ShellLink } from '../web/terminal/session.js';

test('the extra keys are the two Termux rows', () => {
  assert.deepEqual(KEY_ROWS.map((row) => row.map((key) => key.label).join(' ')), [
    'ESC / - HOME ↑ END PGUP',
    'TAB CTRL ALT ← ↓ → PGDN',
  ]);
});

test('arrows follow the program\'s cursor mode', () => {
  assert.equal(encodeKey('up'), '\x1b[A');
  assert.equal(encodeKey('up', {}, true), '\x1bOA');
  assert.equal(encodeKey('home', {}, true), '\x1bOH');
  assert.equal(encodeKey('pgdn'), '\x1b[6~');
});

test('CTRL and ALT change what the keys send', () => {
  assert.equal(encodeKey('up', { ctrl: true }, true), '\x1b[1;5A');
  assert.equal(encodeKey('left', { alt: true }), '\x1b[1;3D');
  assert.equal(encodeKey('pgup', { ctrl: true, alt: true }), '\x1b[5;7~');
  assert.equal(encodeKey('tab', { alt: true }), '\x1b\t');
  assert.equal(encodeKey('pipe'), '|');
  assert.equal(encodeKey('slash', { alt: true }), '\x1b/');
});

test('CTRL and ALT apply to typed characters', () => {
  assert.equal(withModifiers('c', { ctrl: true }), '\x03');
  assert.equal(withModifiers('C', { ctrl: true }), '\x03');
  assert.equal(withModifiers(' ', { ctrl: true }), '\x00');
  assert.equal(withModifiers('[', { ctrl: true }), '\x1b');
  assert.equal(withModifiers('b', { alt: true }), '\x1bb');
  assert.equal(withModifiers('ab', { ctrl: true }), '\x01b');
  assert.equal(withModifiers('é', { ctrl: true }), 'é');
  assert.equal(withModifiers('ß', { ctrl: true }), 'ß');
});

test('the terminal\'s own replies do not use up CTRL', () => {
  const mods = { ctrl: true, alt: false };
  assert.deepEqual(applyToTyped('\x1b[12;40R', mods), { data: '\x1b[12;40R', used: false });
  assert.deepEqual(applyToTyped('\x1b[A', mods), { data: '\x1b[1;5A', used: true });
  assert.deepEqual(applyToTyped('z', mods), { data: '\x1a', used: true });
});

test('a tap applies to one key, a long press stays', () => {
  const modifiers = new Modifiers();
  modifiers.tap('ctrl');
  modifiers.consume();
  assert.equal(modifiers.ctrl, 'off');
  modifiers.lock('alt');
  modifiers.consume();
  assert.equal(modifiers.alt, 'locked');
  modifiers.tap('alt');
  assert.equal(modifiers.alt, 'off');
});

/* ---- the connection ---- */

class FakeSocket {
  constructor(url) {
    this.url = url;
    this.readyState = 1;
    this.sent = [];
  }
  send(data) { this.sent.push(typeof data === 'string' ? data : new TextDecoder().decode(data)); }
  close() { this.readyState = 3; }
  say(message) { this.onmessage({ data: typeof message === 'object' ? JSON.stringify(message) : message }); }
}

function setup({ id = null } = {}) {
  const sockets = [];
  const timers = [];
  const states = [];
  const term = {
    cols: 80,
    rows: 24,
    resets: 0,
    pending: [],
    reset() { this.resets += 1; },
    write(data, done) { if (done) this.pending.push(done); },
  };
  const link = new ShellLink({
    term,
    id,
    origin: 'wss://pc.example',
    onChange: (state, detail) => states.push(detail === undefined ? state : `${state}:${detail}`),
    socket: (url) => { const socket = new FakeSocket(url); sockets.push(socket); return socket; },
    timers: {
      setTimeout: (run, ms) => timers.push({ run, ms }),
      clearTimeout: (handle) => { if (handle) timers[handle - 1].cancelled = true; },
    },
  });
  return { link, sockets, timers, states, term };
}

test('a new shell opens, takes input and follows the size', () => {
  const { link, sockets, states } = setup();
  link.connect();
  assert.equal(sockets[0].url, 'wss://pc.example/api/terminal?cols=80&rows=24');
  link.send('too early');
  sockets[0].say({ type: 'hello', id: 'abc', reattached: false });
  link.send('ls\r');
  link.resize(100, 30);
  assert.deepEqual(sockets[0].sent, [
    '{"type":"resize","cols":80,"rows":24}', 'ls\r', '{"type":"resize","cols":100,"rows":30}',
  ]);
  assert.deepEqual(states, ['connecting', 'open']);
});

test('after a drop it returns to the same shell and replays first', () => {
  const { link, sockets, timers, states, term } = setup();
  link.connect();
  sockets[0].say({ type: 'hello', id: 'abc', reattached: false });
  sockets[0].onclose();
  assert.equal(timers.at(-1).ms, 500);
  timers.at(-1).run();
  assert.match(sockets[1].url, /&id=abc$/);
  sockets[1].say({ type: 'hello', id: 'abc', reattached: true });
  assert.equal(term.resets, 1);
  sockets[1].say(new ArrayBuffer(3));
  sockets[1].say({ type: 'replay-end' });
  link.send('\x1b[?1;2c'); // a reply to a replayed question must not reach the shell
  assert.deepEqual(sockets[1].sent, []);
  term.pending.shift()(); // the replay has been drawn
  assert.deepEqual(sockets[1].sent, [
    '{"type":"resize","cols":80,"rows":23}', '{"type":"resize","cols":80,"rows":24}',
  ]);
  link.send('a');
  assert.equal(sockets[1].sent.at(-1), 'a');
  assert.deepEqual(states, ['connecting', 'open', 'reconnecting', 'reconnecting', 'open']);
});

test('taken, ended and gone shells are not reconnected', () => {
  for (const [message, state] of [
    [{ type: 'taken' }, 'taken'], [{ type: 'exit', code: 3 }, 'exited:3'], [{ type: 'gone' }, 'gone'],
  ]) {
    const { link, sockets, timers, states } = setup({ id: 'abc' });
    link.connect();
    sockets[0].say(message);
    sockets[0].onclose?.(); // the close that follows belongs to a dropped socket
    assert.equal(states.at(-1), state);
    assert.equal(timers.length, 0);
    assert.equal(sockets[0].readyState, 3);
  }
});

test('a shell that could not be opened is reported, not retried', () => {
  const { link, sockets, timers, states } = setup();
  link.connect();
  sockets[0].onclose();
  assert.deepEqual(states, ['connecting', 'failed']);
  assert.equal(timers.length, 0);
});

test('a refresh replaces the connection and ignores the old one', () => {
  const { link, sockets, states } = setup();
  link.connect();
  sockets[0].say({ type: 'hello', id: 'abc', reattached: false });
  link.refresh();
  assert.equal(sockets[0].readyState, 3);
  sockets[0].say({ type: 'taken' }); // the computer's goodbye to the old connection
  assert.equal(states.at(-1), 'reconnecting');
  assert.equal(sockets.length, 2);
});
