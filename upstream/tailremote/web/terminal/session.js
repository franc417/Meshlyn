// Meshlyn terminal: the connection to one shell on the computer (/api/terminal).
// No DOM here; `term` is an xterm.js Terminal or anything with write/reset/cols/rows.
//
// The shell outlives the connection: after a drop we reattach by id, the computer
// replays what was missed, and input stays off until that replay has been drawn
// (replayed queries must not be answered a second time).

const RETRY_MS = [500, 1000, 2000, 5000, 10000];

export class ShellLink {
  constructor({ term, origin, id = null, onChange = () => {},
                socket = (url) => new WebSocket(url), timers = globalThis }) {
    this.term = term;
    this.origin = origin;
    this.id = id;
    this.onChange = onChange;
    this.makeSocket = socket;
    this.timers = timers;
    this.ws = null;
    this.state = 'idle';
    this.retries = 0;
    this.retry = null;
    this.replaying = false;
    this.ready = false; // hello received on the current connection
  }

  set(state, detail) {
    this.state = state;
    this.onChange(state, detail);
  }

  connect() {
    this.drop();
    const query = new URLSearchParams({ cols: this.term.cols, rows: this.term.rows });
    if (this.id) query.set('id', this.id);
    const ws = this.makeSocket(`${this.origin}/api/terminal?${query}`);
    ws.binaryType = 'arraybuffer';
    this.ws = ws;
    this.ready = false;
    this.replaying = false;
    this.set(this.id ? 'reconnecting' : 'connecting');
    ws.onmessage = (event) => { if (ws === this.ws) this.receive(event.data); };
    ws.onclose = () => { if (ws === this.ws) this.lost(); };
    ws.onerror = () => {}; // a close always follows
  }

  /** Closes the connection without touching the shell. */
  drop() {
    this.timers.clearTimeout(this.retry);
    this.retry = null;
    const ws = this.ws;
    this.ws = null;
    this.ready = false;
    ws?.close();
  }

  /** A fresh connection now, for a page that has been asleep or offline. */
  refresh() {
    if (this.id && (this.ws || this.retry)) {
      this.retries = 0;
      this.connect();
    }
  }

  lost() {
    this.ws = null;
    this.ready = false;
    if (!this.id) {
      this.set('failed'); // the shell was never opened
      return;
    }
    const delay = RETRY_MS[Math.min(this.retries, RETRY_MS.length - 1)];
    this.retries += 1;
    this.set('reconnecting');
    this.retry = this.timers.setTimeout(() => this.connect(), delay);
  }

  receive(data) {
    if (typeof data !== 'string') {
      this.term.write(new Uint8Array(data));
      return;
    }
    let message;
    try {
      message = JSON.parse(data);
    } catch {
      return;
    }
    if (message.type === 'hello') {
      this.id = message.id;
      this.ready = true;
      this.retries = 0;
      if (message.reattached) {
        this.replaying = true;
        this.term.reset();
      } else {
        this.resize();
        this.set('open');
      }
    } else if (message.type === 'replay-end') {
      const ws = this.ws;
      this.term.write('', () => {
        if (ws !== this.ws) return;
        this.replaying = false;
        this.redraw();
        this.set('open');
      });
    } else if (message.type === 'exit' || message.type === 'taken' || message.type === 'gone') {
      this.drop(); // nothing more will come, and we must not reconnect by ourselves
      this.set(message.type === 'exit' ? 'exited' : message.type, message.code);
    }
  }

  get canSend() {
    return this.ready && !this.replaying && this.ws?.readyState === 1;
  }

  send(text) {
    if (this.canSend) this.ws.send(new TextEncoder().encode(text));
  }

  sendBytes(bytes) {
    if (this.canSend) this.ws.send(bytes);
  }

  resize(cols = this.term.cols, rows = this.term.rows) {
    if (this.ready && this.ws?.readyState === 1) {
      this.ws.send(JSON.stringify({ type: 'resize', cols, rows }));
    }
  }

  /** Full-screen programs repaint only when the size changes. */
  redraw() {
    this.resize(this.term.cols, Math.max(1, this.term.rows - 1));
    this.resize();
  }
}
