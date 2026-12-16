// Unit test for Studio's Liquid Glass bridge (app/resources/res/overlay/lgm-studio-bridge.js).
//
//   node tests/overlay/bridge.test.mjs
//
// Runs the bridge in a sandbox with a stand-in for window.LiquidGlassChat that
// records calls, a minimal DOM and controllable timers. No overlay code from
// the owner's folder is used. Exits non-zero on the first failure.
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';
import vm from 'node:vm';
import assert from 'node:assert/strict';

const here = dirname(fileURLToPath(import.meta.url));
const bridgeSource = readFileSync(join(here, '..', '..', 'app', 'resources', 'res', 'overlay', 'lgm-studio-bridge.js'), 'utf8');

const CDN = 'https://static-cdn.jtvnw.net/jtv_user_pictures/abc-profile_image-70x70.png';

function makePage({ decorate = false } = {}) {
  const calls = [];
  let now = 1_000_000;
  const timers = [];
  let nextTimer = 1;
  const rows = [];
  const api = {
    pushMessage(m) { calls.push(['push', m.id, m]); return m.id; },
    removeMessage(id) { calls.push(['remove', id]); },
    removeUser(u) { calls.push(['removeUser', u]); },
    clear() { calls.push(['clear']); },
    configure(c) { calls.push(['configure', c]); },
    config: {},
  };
  if (decorate) api.decorateMessage = (id, x) => calls.push(['decorate', id, x.avatar]);
  class EventTarget {
    addEventListener(name, fn) { (this.__listeners ||= {})[name] = fn; }
  }
  class Image {
    set src(v) { this._src = v; if (this.onload) this.onload(); }
    get src() { return this._src; }
  }
  const document = {
    readyState: 'complete',
    body: {},
    addEventListener() {},
    querySelectorAll(sel) { return sel === '.lgm-msg' ? rows.slice() : []; },
  };
  const ctx = {
    LiquidGlassChat: api,
    document,
    Image,
    EventTarget,
    setTimeout(fn, ms) { const id = nextTimer++; timers.push({ id, at: now + (ms || 0), fn }); return id; },
    clearTimeout(id) { const i = timers.findIndex((t) => t.id === id); if (i >= 0) timers.splice(i, 1); },
    Date: { now: () => now },
  };
  ctx.window = ctx;
  vm.createContext(ctx);
  vm.runInContext(bridgeSource, ctx, { filename: 'lgm-studio-bridge.js' });
  const listener = ctx.__listeners && ctx.__listeners['spindle-lgm'];
  assert.ok(listener, 'bridge listens for spindle-lgm');
  return {
    calls,
    api,
    send(detail) { listener({ detail }); },
    advance(ms) {
      now += ms;
      for (;;) {
        timers.sort((a, b) => a.at - b.at);
        const t = timers[0];
        if (!t || t.at > now) break;
        timers.shift();
        t.fn();
      }
    },
    addRow(id) {
      const row = {
        dataset: { id },
        classList: { has: () => false, contains: () => false },
        querySelector: (sel) => (sel === '.lgm-avatar' ? avatarEl : null),
      };
      const avatarEl = {
        style: {},
        _classes: new Set(),
        classList: {
          contains(c) { return avatarEl._classes.has(c); },
          add(c) { avatarEl._classes.add(c); },
        },
      };
      rows.push(row);
      return avatarEl;
    },
    pushes() { return calls.filter((c) => c[0] === 'push').map((c) => c[1]); },
    count(kind) { return calls.filter((c) => c[0] === kind).length; },
    reset() { calls.length = 0; },
    window: ctx,
  };
}

const msg = (gen, seq, id, extra = {}) => ({ type: 'message', gen, seq, id, user: 'viewer', text: `hello ${id}`, role: 'regular', ...extra });
const item = (seq, id, extra = {}) => ({ type: 'message', seq, id, user: 'viewer', text: `hello ${id}`, ...extra });

const tests = [];
const test = (name, fn) => tests.push({ name, fn });

test('bridge reports version 2', () => {
  const p = makePage();
  assert.equal(p.window.SPINDLE_LGM_BRIDGE.version, 2);
});

test('live messages apply once; repeats are ignored', () => {
  const p = makePage();
  p.send(msg(7, 1, 'a'));
  p.send(msg(7, 2, 'b'));
  p.send(msg(7, 2, 'b'));
  p.send(msg(7, 1, 'a'));
  assert.deepEqual(p.pushes(), ['a', 'b']);
});

test('a fresh page fills in what it missed, in order', () => {
  const p = makePage();
  p.send({ type: 'sync', gen: 7, seq: 5, items: [item(1, 'a'), item(3, 'c'), item(5, 'e')] });
  assert.deepEqual(p.pushes(), ['a', 'c', 'e']);
  assert.equal(p.count('clear'), 0);
  // Later snapshots change nothing that is current.
  p.send({ type: 'sync', gen: 7, seq: 5, items: [item(1, 'a'), item(3, 'c'), item(5, 'e')] });
  assert.deepEqual(p.pushes(), ['a', 'c', 'e']);
  // Live events after the snapshot continue the stream.
  p.send(msg(7, 6, 'f'));
  p.send(msg(7, 5, 'e'));
  assert.deepEqual(p.pushes(), ['a', 'c', 'e', 'f']);
});

test('a page that loaded mid-stream shows everything again in order', () => {
  const p = makePage();
  p.send(msg(7, 6, 'f')); // the page's listener started here
  p.send(msg(7, 7, 'g'));
  p.send({ type: 'sync', gen: 7, seq: 7, items: [item(3, 'c'), item(4, 'd'), item(6, 'f'), item(7, 'g')] });
  assert.equal(p.count('clear'), 1);
  assert.deepEqual(p.pushes(), ['f', 'g', 'c', 'd', 'f', 'g']);
});

test('a page that saw everything adds nothing', () => {
  const p = makePage();
  p.send(msg(7, 1, 'a'));
  p.send(msg(7, 2, 'b'));
  p.send({ type: 'sync', gen: 7, seq: 2, items: [item(1, 'a'), item(2, 'b')] });
  assert.deepEqual(p.pushes(), ['a', 'b']);
  assert.equal(p.count('clear'), 0);
});

test('a deleted message is not in the snapshot and is not shown again', () => {
  const p = makePage();
  // Studio: a(1), b(2), delete b (3). The page missed all of it.
  p.send({ type: 'sync', gen: 7, seq: 3, items: [item(1, 'a')] });
  assert.deepEqual(p.pushes(), ['a']);
  p.send({ type: 'delete', gen: 7, seq: 3, id: 'b' }); // late repeat of the delete: already counted
  assert.equal(p.count('remove'), 0);
});

test('clear starts a new generation; a missed clear clears the page', () => {
  const p = makePage();
  p.send(msg(7, 1, 'a'));
  p.send({ type: 'clear', gen: 8, seq: 2 });
  assert.equal(p.count('clear'), 1);
  p.send(msg(8, 3, 'b'));
  assert.deepEqual(p.pushes(), ['a', 'b']);
  // An event of a later generation than the page knows: it missed a clear.
  p.send(msg(9, 5, 'c'));
  assert.equal(p.count('clear'), 2);
  assert.deepEqual(p.pushes(), ['a', 'b', 'c']);
});

test('a snapshot of another generation replaces what is shown', () => {
  const p = makePage();
  p.send(msg(7, 1, 'a'));
  p.send({ type: 'sync', gen: 9, seq: 4, items: [item(4, 'd')] });
  assert.equal(p.count('clear'), 1);
  assert.deepEqual(p.pushes(), ['a', 'd']);
});

test('the look in a snapshot is applied once', () => {
  const p = makePage();
  const look = { variant: 'c', maxVisible: 8, fadeAfter: 60000 };
  p.send({ type: 'sync', gen: 7, seq: 0, look, items: [] });
  p.send({ type: 'sync', gen: 7, seq: 0, look, items: [] });
  assert.equal(p.count('configure'), 1);
  p.send({ type: 'config', gen: 7, seq: 1, variant: 'a', maxVisible: 8, fadeAfter: 60000 });
  assert.equal(p.count('configure'), 2);
  // Unknown and invalid look values are dropped.
  p.send({ type: 'config', gen: 7, seq: 2, variant: 'zzz', evil: '<script>' });
  assert.equal(p.count('configure'), 2);
});

test('a replayed message leaves when it would have faded', () => {
  const p = makePage();
  p.send({ type: 'sync', gen: 7, seq: 2, items: [item(1, 'a', { fadeLeft: 4000 }), item(2, 'b')] });
  p.advance(3999);
  assert.equal(p.count('remove'), 0);
  p.advance(1);
  assert.deepEqual(p.calls.filter((c) => c[0] === 'remove').map((c) => c[1]), ['a']);
  // Out-of-range fade times are ignored.
  const q = makePage();
  q.send({ type: 'sync', gen: 7, seq: 1, items: [item(1, 'a', { fadeLeft: -5 })] });
  q.advance(10_000_000);
  assert.equal(q.count('remove'), 0);
});

test('a late picture is painted on the rendered bubble', () => {
  const p = makePage();
  p.send(msg(7, 1, 'a'));
  const av = p.addRow('a');
  p.send({ type: 'avatar', gen: 7, seq: 2, id: 'a', avatar: CDN });
  assert.equal(av.style.backgroundImage, `url("${CDN}")`);
  assert.ok(av.classList.contains('has-image'));
});

test('a late picture waits for a bubble that is not rendered yet', () => {
  const p = makePage();
  p.send(msg(7, 1, 'a'));
  p.send({ type: 'avatar', gen: 7, seq: 2, id: 'a', avatar: CDN });
  const av = p.addRow('a');
  p.advance(15100); // the bridge looks again
  assert.equal(av.style.backgroundImage, `url("${CDN}")`);
});

test('pictures from other hosts are refused', () => {
  const p = makePage();
  const av = p.addRow('a');
  p.send({ type: 'avatar', gen: 7, seq: 1, id: 'a', avatar: 'https://example.com/x.png' });
  p.send({ type: 'avatar', gen: 7, seq: 2, id: 'a', avatar: CDN + '")' });
  assert.equal(av.style.backgroundImage, undefined);
});

test('the overlay\'s own decoration is used when it offers one', () => {
  const p = makePage({ decorate: true });
  p.send({ type: 'avatar', gen: 7, seq: 1, id: 'a', avatar: CDN });
  assert.deepEqual(p.calls.at(-1), ['decorate', 'a', CDN]);
});

test('unnumbered events still apply (older Studio builds)', () => {
  const p = makePage();
  p.send({ type: 'message', id: 'x', user: 'viewer', text: 'hi' });
  p.send({ type: 'message', id: 'x', user: 'viewer', text: 'hi' });
  assert.deepEqual(p.pushes(), ['x', 'x']);
});

test('malformed snapshots and messages are dropped', () => {
  const p = makePage();
  p.send({ type: 'sync', gen: 0, seq: 1, items: [item(1, 'a')] });
  p.send({ type: 'sync', gen: 7, seq: 1, items: 'nope' });
  p.send({ type: 'sync', gen: 7, seq: 2, items: [null, 5, item(9, 'future'), item(2, '', {}), item(2, 'ok', { text: '   ' })] });
  p.send(null);
  p.send([1, 2]);
  assert.deepEqual(p.pushes(), []);
});

let failed = 0;
for (const t of tests) {
  try {
    t.fn();
    console.log(`ok   ${t.name}`);
  } catch (err) {
    failed++;
    console.log(`FAIL ${t.name}\n     ${err && err.message}`);
  }
}
console.log(`${tests.length - failed}/${tests.length} passed`);
process.exit(failed ? 1 : 0);
