/* Spindle Studio: typed bridge for the integrated copy of Liquid Glass Messages.
 *
 * Studio dispatches one DOM event, 'spindle-lgm', through the browser
 * source (obs-browser's javascript_event). obs-browser parses and
 * re-serializes the payload, so it always arrives as plain data in
 * event.detail. This bridge accepts only these shapes and passes checked,
 * length-limited fields to window.LiquidGlassChat, which renders text with
 * textContent and images with <img>:
 *   { type: 'message', id, user, text, role, color, action, at, avatar,
 *     badges: [{ url, title }], emotes: [{ start, end, url }] }
 *   { type: 'delete', id }      { type: 'clearuser', user }
 *   { type: 'clear' }           { type: 'config', ...look settings }
 *   { type: 'avatar', id, avatar }  a picture that arrived after its message
 *   { type: 'sync', look, items: [message + seq + fadeLeft] }
 * Image URLs must be https on Twitch's or 7TV's CDN.
 *
 * Delivery. The channel is one way and a page that is still loading misses
 * events, so Studio numbers them: gen changes with every clear and seq counts
 * up. The bridge applies each event once (seq above the last one applied) and
 * treats an unexpected gen as a clear it missed. A 'sync' says what should be
 * on screen now. The first one a page receives adds the messages it missed
 * while loading, in order (showing them all again when it had already shown
 * later ones); after that, syncs change nothing that is current. A replayed
 * message leaves when it would have faded on the page it was first shown on.
 */
(function () {
  'use strict';

  var EVENT = 'spindle-lgm';
  var api = window.LiquidGlassChat;
  if (!api || typeof api.pushMessage !== 'function') return;

  var hasOwn = function (o, k) { return Object.prototype.hasOwnProperty.call(o, k); };
  var IMG = /^https:\/\/(static-cdn\.jtvnw\.net|cdn\.7tv\.app)\/[A-Za-z0-9._~\/%-]{1,400}$/;
  var COLOR = /^#[0-9A-Fa-f]{6}$/;
  var ROLES = { regular: 1, mod: 1, vip: 1, sub: 1, streamer: 1, system: 1, bot: 1 };

  var oneOf = function (list) { return function (v) { return list.indexOf(v) >= 0; }; };
  var isBool = function (v) { return v === true || v === false; };
  var isObject = function (v) { return !!v && typeof v === 'object' && !Array.isArray(v); };
  var range = function (lo, hi, whole) {
    return function (v) { return typeof v === 'number' && isFinite(v) && v >= lo && v <= hi && (!whole || Math.floor(v) === v); };
  };
  var GEN = range(1, 2147483647, true);
  var SEQ = range(1, 9007199254740991, true);
  var FADE = range(1, 3600000, true);
  var LOOK = {
    variant: oneOf(['a', 'b', 'c']),
    alignment: oneOf(['conversational', 'left', 'right']),
    anchor: oneOf(['bottom-left', 'bottom-center', 'bottom-right', 'top-left', 'top-center', 'top-right']),
    nameLabels: oneOf(['outside', 'inside']),
    avatars: function (v) { return v === 'auto' || isBool(v); },
    roleTints: isBool,
    showTimestamps: isBool,
    maxVisible: range(1, 40, true),
    fadeAfter: range(0, 3600000, true),
    bubbleScale: range(0.4, 3, false),
    width: range(200, 3840, true),
    height: range(200, 2160, true),
  };

  // gen/last: the stream this page follows and the last event applied.
  // synced: a snapshot was applied; until then `seen` lists the message
  // numbers shown live, so the first snapshot knows what this page missed.
  var delivery = { gen: 0, last: 0, synced: false, seen: [], look: '' };
  var fadeTimers = Object.create(null);
  var avatars = Object.create(null);
  var avatarCount = 0;
  var observer = null;

  function text(v, max) { return typeof v === 'string' ? v.slice(0, max) : ''; }

  function message(d) {
    var id = text(d.id, 100);
    var user = text(d.user, 60);
    var body = text(d.text, 600);
    if (!id || !user || !body.trim()) return null;
    var out = {
      id: id,
      user: user,
      text: body,
      role: hasOwn(ROLES, d.role) ? d.role : 'regular',
      action: d.action === true,
      timestamp: range(0, 9e15, false)(d.at) ? d.at : Date.now(),
      badges: [],
      emotes: [],
    };
    if (COLOR.test(text(d.color, 7))) out.color = d.color;
    if (IMG.test(text(d.avatar, 450))) out.avatar = d.avatar;
    if (Array.isArray(d.badges)) {
      for (var i = 0; i < d.badges.length && out.badges.length < 4; i++) {
        var b = d.badges[i];
        if (b && typeof b === 'object' && IMG.test(text(b.url, 450))) out.badges.push({ url: b.url, title: text(b.title, 60) });
      }
    }
    if (Array.isArray(d.emotes)) {
      for (var j = 0; j < d.emotes.length && out.emotes.length < 200; j++) {
        var e = d.emotes[j];
        if (!e || typeof e !== 'object') continue;
        if (!range(0, 599, true)(e.start) || !range(0, 599, true)(e.end) || e.end < e.start) continue;
        if (IMG.test(text(e.url, 450))) out.emotes.push({ start: e.start, end: e.end, url: e.url });
      }
    }
    return out;
  }

  function look(d) {
    var out = {};
    var n = 0;
    Object.keys(LOOK).forEach(function (key) {
      if (hasOwn(d, key) && LOOK[key](d[key])) { out[key] = d[key]; n++; }
    });
    if (!n) return;
    var key = JSON.stringify(out);
    if (key === delivery.look) return; // already applied (a sync repeats the look)
    delivery.look = key;
    api.configure(out);
  }

  // --- messages, fades and late pictures ------------------------------------

  function show(m, fadeLeft) {
    api.pushMessage(m);
    if (FADE(fadeLeft)) {
      var id = m.id;
      clearTimeout(fadeTimers[id]);
      fadeTimers[id] = setTimeout(function () { delete fadeTimers[id]; api.removeMessage(id); }, fadeLeft);
    }
  }

  function clearAll() {
    api.clear();
    Object.keys(fadeTimers).forEach(function (id) { clearTimeout(fadeTimers[id]); });
    fadeTimers = Object.create(null);
  }

  function findRow(id) {
    var rows = document.querySelectorAll('.lgm-msg');
    for (var i = rows.length - 1; i >= 0; i--) {
      var r = rows[i];
      if (r.dataset && r.dataset.id === id && !r.classList.contains('is-exiting')) return r;
    }
    return null;
  }

  // The overlay shows a picture once it has loaded, as its own late
  // decoration does; a bubble that already has one keeps it.
  function paintAvatar(row, url) {
    var av = row.querySelector('.lgm-avatar');
    if (!av || av.classList.contains('has-image')) return;
    var probe = new Image();
    probe.onload = function () {
      av.style.backgroundImage = 'url("' + url + '")';
      av.classList.add('has-image');
    };
    probe.src = url;
  }

  function applyAvatars() {
    var now = Date.now();
    Object.keys(avatars).forEach(function (id) {
      var row = findRow(id);
      if (row) paintAvatar(row, avatars[id].url);
      if (row || avatars[id].until < now) { delete avatars[id]; avatarCount--; }
    });
    if (avatarCount > 0 && !observer && typeof MutationObserver === 'function' && document.body) {
      observer = new MutationObserver(applyAvatars);
      observer.observe(document.body, { childList: true, subtree: true });
    } else if (avatarCount === 0 && observer) {
      observer.disconnect();
      observer = null;
    }
  }

  function patchAvatar(id, url) {
    if (typeof api.decorateMessage === 'function') {
      try { api.decorateMessage(id, { avatar: url }); return; } catch (err) { /* fall back below */ }
    }
    if (!hasOwn(avatars, id)) {
      if (avatarCount >= 100) return;
      avatarCount++;
    }
    // A message the overlay has not rendered yet gets it when it appears.
    avatars[id] = { url: url, until: Date.now() + 15000 };
    applyAvatars();
    setTimeout(applyAvatars, 15100);
  }

  // --- delivery ----------------------------------------------------------------

  // False when the event was already applied. Unnumbered events apply as
  // they are.
  function fresh(d) {
    if (!GEN(d.gen) || !SEQ(d.seq)) return true;
    if (d.gen !== delivery.gen) {
      if (delivery.gen && d.type !== 'clear') {
        // A clear this page missed: what it shows is out of date.
        clearAll();
        delivery.synced = false;
      }
      delivery.gen = d.gen;
      delivery.last = 0;
      delivery.seen = [];
    }
    if (d.seq <= delivery.last) return false;
    delivery.last = d.seq;
    return true;
  }

  function remember(seq) {
    if (delivery.synced || !SEQ(seq)) return;
    delivery.seen.push(seq);
    if (delivery.seen.length > 256) delivery.seen.shift();
  }

  function sync(d) {
    if (!GEN(d.gen) || !range(0, 9007199254740991, true)(d.seq)) return;
    if (d.gen !== delivery.gen) {
      if (delivery.gen) clearAll();
      delivery.gen = d.gen;
      delivery.last = 0;
      delivery.synced = false;
      delivery.seen = [];
    }
    if (isObject(d.look)) look(d.look);
    if (!delivery.synced) {
      var items = (Array.isArray(d.items) ? d.items.slice(-64) : []).filter(function (it) {
        return isObject(it) && SEQ(it.seq) && it.seq <= d.seq;
      });
      var maxSeen = 0;
      delivery.seen.forEach(function (s) { if (s > maxSeen) maxSeen = s; });
      var missing = items.filter(function (it) { return delivery.seen.indexOf(it.seq) < 0; });
      if (missing.some(function (it) { return it.seq < maxSeen; })) {
        // Later messages are on screen already: show all of them again in order.
        clearAll();
        missing = items;
      }
      missing.forEach(function (it) {
        var m = message(it);
        if (m) show(m, it.fadeLeft);
      });
      delivery.synced = true;
      delivery.seen = [];
    }
    if (d.seq > delivery.last) delivery.last = d.seq;
  }

  function handle(d) {
    if (!isObject(d)) return;
    if (d.type === 'sync') { sync(d); return; }
    if (!fresh(d)) return;
    switch (d.type) {
      case 'message': {
        var m = message(d);
        if (m) { api.pushMessage(m); remember(d.seq); }
        break;
      }
      case 'delete': { var id = text(d.id, 100); if (id) api.removeMessage(id); break; }
      case 'clearuser': { var u = text(d.user, 60); if (u) api.removeUser(u); break; }
      case 'clear': clearAll(); break;
      case 'config': look(d); break;
      case 'avatar': {
        var aid = text(d.id, 100);
        var url = text(d.avatar, 450);
        if (aid && IMG.test(url)) patchAvatar(aid, url);
        break;
      }
      default: break;
    }
  }

  // The overlay's demo emote words are for its own preview; Studio sends real
  // emote positions instead, so the copy never swaps a viewer's words for art.
  var noDemoEmotes = function () { try { api.config.__demoEmotes = {}; } catch (e) { /* ignore */ } };
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', noDemoEmotes);
  else noDemoEmotes();

  EventTarget.prototype.addEventListener.call(window, EVENT, function (event) {
    try { handle(event && event.detail); } catch (err) { /* a malformed message is dropped */ }
  });
  window.SPINDLE_LGM_BRIDGE = Object.freeze({ version: 2, event: EVENT });
})();
