# Migrating from OBS Studio

Migration is **non-destructive and opt-in**. Spindle Studio never imports anything at launch. It
never writes to `%APPDATA%\obs-studio`, and never opens stream service settings. Open it from
**Scenes → Import from OBS Studio → Review OBS setup…**.

![Import dialog](screenshots/migration-100.png)

## 1. Discovery (read-only)

`migration::discover()` scans an OBS Studio config folder (default `%APPDATA%\obs-studio`, or any
folder you choose, such as an exported copy) and builds a report:

- **Scene collections** (`basic/scenes/*.json`): size, date, scenes, sources and groups, source
  types, filters in use.
  - **Unsupported types**: types this build cannot load, which are kept opaque on import.
  - **Plugin hints**: e.g. "needs a third-party plugin providing `x`", or "obs-browser is not
    loaded in Stage 1".
  - **Device-bound sources**: webcams, capture cards, game, window and display capture, and global
    audio devices, which need checking on this machine.
  - **Media paths**, split into present and missing.
  - Files that fail to parse are reported as unreadable, not skipped silently.
- **Profiles** (`basic/profiles/*`): `basic.ini` and the encoder JSON are read through a
  whitelist of non-secret keys (resolution, FPS, colour, output mode, encoders, recording format,
  tracks, bitrates).
  - Any key that looks sensitive (`key`, `token`, `password`, `secret`, `auth`, `url`) is never
    copied into the report.
  - `service.json`, which holds the stream server and key, is only checked for existence and is
    **never opened**.

The report can be saved as text or JSON. Example:
[evidence/migration-report.txt](evidence/migration-report.txt).

## 2. Import (copies only)

Select collections and confirm. For each one, `migration::importCollection()`:

1. Copies the OBS file to Spindle Studio's `collections\<new name>.json`. It refuses, touching
   nothing, if that name exists.
2. Hashes the source before and after (SHA-256) to prove the OBS file was not modified.
3. Writes a manifest under `imports\` (source path and hash, destination and hash, time, id, and
   how many web pages were held).
4. **Holds remote web pages.** Every browser source whose URL is a web address (not a local file)
   gets `about:blank` as its URL in the copy; the original URL is kept beside it in
   `spindle_review_url`, with the host alone in `spindle_review_host`. Nothing from an imported
   collection opens a web page before you have looked at it.

Profiles are reported but **not** imported in Stage 1: Spindle Studio profiles are created by
onboarding and edited in Settings. Encoder settings are never copied implicitly.

## 3. Opening an imported collection

- **Unsupported data is preserved, not dropped.** libobs does not create sources of types it
  doesn't have, such as third-party plugin sources (or, in Stage 1, `browser_source`). Spindle Studio therefore takes them out before loading and keeps them as JSON:
  - unknown sources;
  - their scene items, with their original position in the scene;
  - unknown filters on any source, such as a VST filter on the microphone;
  - unknown global audio devices.

  On save they are put back where they were, so a later build or the original plugin finds them
  intact. The Sources panel and the Scenes page list them as **"kept unchanged, not loaded"**.
- **Missing media** is listed on the Scenes page with the path it expected.
- Device-bound sources load. If the device is missing, the source is inactive until you pick a
  device in its properties.

### Reviewing held web pages

Select a held browser source: the Inspector shows **Web page held for review** with the host it
points to. **Load this page…** asks once more (the page will run scripts and can play audio, as it
did in OBS) and then restores the URL. Until then the source is blank and makes no request. The
URL itself is never written to the log, diagnostics or QA output.

Page-control permissions are capped at read-only in Spindle Studio, whatever the imported
setting says (see [ARCHITECTURE.md](ARCHITECTURE.md)).

## 4. Rollback

Every import appears under **Previous imports**. Rolling back moves the imported collection to
`collections\.removed\<timestamp>\` (recoverable, not deleted) and marks the manifest rolled
back. Rollback is refused while that collection is open.

## Testing

`tests/fixtures/obs-config/` is a synthetic OBS Studio config (no real data). It includes:

- a collection with a group, a scene nested in another scene, a colour source, an image that
  exists and images and media that don't;
- an unknown filter on a source inside the group;
- a slideshow, a `browser_source` with a fake token in its URL, and an unknown plugin source;
- a webcam, game capture, and global desktop and mic devices with fake device ids;
- a noise-suppression filter and a VST filter on the mic;
- an unreadable collection;
- a 1440p60 profile with fake secrets in `basic.ini`, `recordEncoder.json` and `service.json`,
  all marked `SPINDLE-FIXTURE-FAKE-SECRET`.

The QA `migration` step (on a copy of the fixture) checks:

- discovery finds both collections and the profile, reports 3 missing files and 2 unsupported
  types, and the fake-secret marker appears nowhere in the text or JSON report;
- import makes a copy and the fixture tree hash is unchanged;
- after opening and saving the copy, the "Intro" scene again contains "Fixture overlay" (browser
  source) and "Fixture plugin widget" (unknown plugin) in their original order, and the mic again
  has `vst_filter`;
- the copy holds exactly one web page (the fixture overlay): it is blank after opening, its host
  is shown, and allowing it restores the original URL;
- the nested scene, the group and the unknown filter inside the group survive the save;
- the fake-secret marker never appears in the log;
- switching back gives the original collection with identical names and UUIDs, and the same
  number of saved sources (A → B → A);
- rollback moves the file away and the history records it.

Real OBS exports from a user were **not** used in Stage 1 or Stage 2 testing. Point the dialog at an exported
copy of your OBS config folder to try one. Nothing in it is changed.
