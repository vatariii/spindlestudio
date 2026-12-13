# Synthetic OBS Studio configuration (test fixture)

Everything here is invented for tests. It contains no real stream keys,
accounts or media. Values that contain `SPINDLE-FIXTURE-FAKE-SECRET` stand in
for secrets: the QA migration step fails if that marker appears in any
discovery report.

What the fixture exercises:

- `basic/scenes/Fixture Show.json` — two scenes and a group; a present image
  (a Windows wallpaper path), missing image/video/slideshow paths, a browser
  source and a VST filter (modules Stage 1 does not load), an unknown
  third-party source type, device-bound sources (camera, game capture, global
  desktop/mic) with fake device IDs, and a fake token inside a source URL.
- `basic/scenes/Unreadable.json` — invalid JSON, reported as unreadable.
- `basic/profiles/Fixture_1440p60/` — a 1440p60 Advanced-output profile
  modelled on the target setup (NVENC H.264 stream, AV1 CQP 18 hybrid MP4
  recording, tracks 1-3), with fake secrets in `[Stream1]`, `[Twitch]`, an
  encoder option and `service.json` (which discovery never opens).

QA hashes every file here before and after the migration step and fails if
anything changed.
