/* Spindle Studio: guard for the integrated copy of Liquid Glass Messages.
 *
 * Loaded after config.js and studio-config.js, before script.js. It applies
 * the look settings chosen in Studio and makes sure the copy only shows what
 * Studio delivers through its typed bridge (studio-bridge.js):
 *   - no Twitch, WebSocket or demo connection of its own,
 *   - no 7TV or profile-picture lookups (Studio sends checked image URLs),
 *   - the page's postMessage and 'lgm:message' inputs are not registered.
 * The page also carries a Content-Security-Policy with connect-src 'none'.
 * Spindle Studio regenerates this copy; edit your own overlay folder instead.
 */
(function () {
  'use strict';

  var cfg = window.LGM_CONFIG && typeof window.LGM_CONFIG === 'object' ? window.LGM_CONFIG : {};
  window.LGM_CONFIG = cfg;

  var look = window.SPINDLE_LGM_LOOK;
  if (look && typeof look === 'object') {
    Object.keys(look).forEach(function (key) { cfg[key] = look[key]; });
  }
  try { delete window.SPINDLE_LGM_LOOK; } catch (e) { window.SPINDLE_LGM_LOOK = undefined; }

  var conn = cfg.connection && typeof cfg.connection === 'object' ? cfg.connection : {};
  cfg.connection = { websocket: '', twitchChannel: '', showSubNotices: conn.showSubNotices !== false };
  cfg.demo = { enabled: false, scenario: 'conversation', minDelay: 1600, maxDelay: 3400 };
  cfg.sevenTV = { enabled: false, emotes: false, paints: false, badges: false };
  cfg.profilePictures = false;

  var add = EventTarget.prototype.addEventListener;
  var blocked = { 'message': true, 'lgm:message': true };
  Object.defineProperty(window, 'addEventListener', {
    configurable: false,
    writable: false,
    value: function (type, listener, options) {
      if (blocked[String(type)]) return undefined;
      return add.call(this, type, listener, options);
    },
  });

  var refuse = function () { throw new Error('Connections are disabled in the Spindle Studio overlay copy.'); };
  try { Object.defineProperty(window, 'WebSocket', { configurable: false, writable: false, value: refuse }); } catch (e) { /* CSP still blocks */ }
})();
