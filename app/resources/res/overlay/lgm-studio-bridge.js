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
 * Image URLs must be https on Twitch's or 7TV's CDN.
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
  var range = function (lo, hi, whole) {
    return function (v) { return typeof v === 'number' && isFinite(v) && v >= lo && v <= hi && (!whole || Math.floor(v) === v); };
  };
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
    if (n) api.configure(out);
  }

  function handle(d) {
    if (!d || typeof d !== 'object' || Array.isArray(d)) return;
    switch (d.type) {
      case 'message': { var m = message(d); if (m) api.pushMessage(m); break; }
      case 'delete': { var id = text(d.id, 100); if (id) api.removeMessage(id); break; }
      case 'clearuser': { var u = text(d.user, 60); if (u) api.removeUser(u); break; }
      case 'clear': api.clear(); break;
      case 'config': look(d); break;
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
  window.SPINDLE_LGM_BRIDGE = Object.freeze({ version: 1, event: EVENT });
})();
