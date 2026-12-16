# Coverage: UIC

Reviewer: subagent (bundle UIC), Repository and commit: <studio repo> 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

The working tree differs from the commit only in CHANGES.md and docs/*, so every app/ file below is as committed.

## Manifest

| Path | Lines in file | Lines read | Notes |
|---|---|---|---|
| app/src/ui/MainWindow.cpp | 492 | 1-492 | Quit flow, shortcuts, runHotkey |
| app/src/ui/MainWindow.hpp | 125 | 1-125 | |
| app/src/ui/BroadcastPage.cpp | 1082 | 1-1082 (1-400, 400-749, 749-1082) | Studio Mode, tally, fit logic |
| app/src/ui/BroadcastPage.hpp | 172 | 1-172 | |
| app/src/ui/SettingsPage.cpp | 1733 | 1-1733 (1-330, 330-659, 660-959, 959-1258, 1258-1733) | Pending and restart states, stream key, hotkey editor |
| app/src/ui/SettingsPage.hpp | 197 | 1-197 | |
| app/src/ui/ScenesPage.cpp | 567 | 1-567 | |
| app/src/ui/ScenesPage.hpp | 85 | 1-85 | |
| app/src/ui/ScenesPanel.cpp | 246 | 1-246 | |
| app/src/ui/ScenesPanel.hpp | 47 | 1-47 | |
| app/src/ui/SourcesPanel.cpp | 387 | 1-387 | |
| app/src/ui/SourcesPanel.hpp | 64 | 1-64 | |
| app/src/ui/InspectorPanel.cpp | 476 | 1-476 | |
| app/src/ui/InspectorPanel.hpp | 83 | 1-83 | |
| app/src/ui/AudioPage.cpp | 830 | 1-830 (1-420, 420-830) | |
| app/src/ui/AudioPage.hpp | 126 | 1-126 | |
| app/src/ui/PerformanceStrip.cpp | 221 | 1-221 | |
| app/src/ui/PerformanceStrip.hpp | 62 | 1-62 | |
| app/src/ui/OutputBar.cpp | 405 | 1-405 | |
| app/src/ui/OutputBar.hpp | 72 | 1-72 | |
| app/src/ui/MixerPanel.cpp | 371 | 1-371 | |
| app/src/ui/MixerPanel.hpp | 96 | 1-96 | |
| app/src/ui/FilterChain.cpp | 292 | 1-292 | |
| app/src/ui/FilterChain.hpp | 60 | 1-60 | |
| app/src/ui/GoLiveDialog.cpp | 176 | 1-176 | |
| app/src/ui/GoLiveDialog.hpp | 25 | 1-25 | |
| app/src/ui/MigrationDialog.cpp | 261 | 1-261 | |
| app/src/ui/MigrationDialog.hpp | 48 | 1-48 | |
| app/src/ui/OnboardingDialog.cpp | 134 | 1-134 | |
| app/src/ui/OnboardingDialog.hpp | 40 | 1-40 | |
| app/src/ui/Sidebar.cpp | 162 | 1-162 | |
| app/src/ui/Sidebar.hpp | 56 | 1-56 | |
| app/src/ui/Icons.cpp | 205 | 1-205 | |
| app/src/ui/Icons.hpp | 19 | 1-19 | |
| app/src/core/GlobalHotkeys.cpp | 327 | 1-327 | |
| app/src/core/GlobalHotkeys.hpp | 96 | 1-96 | |

Supporting excerpts, consulted only to trace findings and not part of the bundle:
- BroadcastEngine.hpp 280-420 (Studio Mode API).
- ObsAlertStage.cpp 626-630 (sourceOnProgram).
- ObsEngineFilters.cpp 155-260 and 309-329 (filters, filterTypes).
- ObsEngine.cpp 703-707 (outputsActive), 1041-1050, 2662, 2715-2722 (setMixers and the audio state signal).
- ObsEngineStream.cpp 396-436 (stopStreaming, cancelStreaming).
- Studio.cpp 106-109 (collectionPath) and the start/stop pass-throughs.
- ObsImport.cpp 169-177 and 433-473 (collection name, importCollection name check).
- Theme.cpp 101-103 and 170-175.
- upstream/obs-studio: plugins/obs-filters/invert-audio-polarity.c 40-48 and libobs/obs-source.c 1055-1059.
- docs/evidence/stage2/s2-run1-results.json 158-167.

## Findings

### UIC-1 (P2, CONFIRMED): Ctrl+R, or the record hotkey while the confirm dialog is open, can start a recording during quit

- **Where:**
  - app/src/ui/MainWindow.cpp:240-241 (Ctrl+R shortcut) and 457-467 (setQuitting).
  - app/src/ui/OutputBar.cpp:297-308 (toggleRecording).
  - app/src/ui/MainWindow.cpp:418-450 (closeEvent) and 274-277 (runHotkey).
- **What:** setQuitting disables the sidebar, the page stack and the OutputBar. Its comment says "Nothing can be started while the outputs are ending". The Ctrl+R QShortcut, however, is parented to the MainWindow, which stays enabled, so its window-context shortcut still matches. The shortcut calls `m_output->toggleRecording()` directly, and that function has no quitting or enabled check. When the OutputBar phase is Inactive, toggleRecording calls `m_studio->startRecording()`. Disabling the OutputBar widget does not stop a direct method call.

  A second route opens before m_quitting is set. closeEvent works out `recording` and then shows the modal confirm. runHotkey refuses only while `m_quitting` is true, so a global "record.toggle" hotkey pressed while the confirm is open starts a recording. The quit path then stops only what `streaming` and `recording` said before the dialog.
- **Failure scenario:**
  1. The user is streaming without recording and closes the window.
  2. They choose "End stream and quit", and the banner says "Ending the stream before Spindle Studio quits…".
  3. While waiting, they press Ctrl+R (or the record hotkey while the dialog was still open).
  4. A new recording starts. quitTick sees `outputsActive()` true and waits the full 20 s fallback.
  5. The window then closes, and the engine's shutdown stops the new recording by force. The file is cut off, the user watched a frozen UI for 20 s, and they never asked for a recording.
- **Evidence:**
  ```
  auto *rec = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_R), this);
  connect(rec, &QShortcut::activated, this, [this]() { m_output->toggleRecording(); });
  ...
  // Nothing can be started while the outputs are ending.
  m_sidebar->setEnabled(!on);  m_stack->setEnabled(!on);  m_output->setEnabled(!on);
  ...
  QString error;
  if (!m_studio->startRecording(&error) && !error.isEmpty())
  ```
- **Suggested fix:**
  - Guard the Ctrl+R lambda, or toggleRecording itself, with `if (m_quitting) return;`, or call `setEnabled(!on)` on the window-level QShortcuts in setQuitting.
  - Hold the global hotkeys (`m_hotkeys->setHeld(true)`) around the quit confirm, and release them if the user cancels.

### UIC-2 (P2, CONFIRMED): A filter without properties cannot be bypassed (for example Invert Polarity)

- **Where:**
  - app/src/ui/FilterChain.cpp:205-209 (flags) and 150-156 (itemChanged).
  - app/src/engine/ObsEngineFilters.cpp (filters() sets `configurable = obs_source_configurable(filter)`).
- **What:** The checkbox that turns a filter on and off (`Qt::ItemIsUserCheckable`) is granted only when `f.configurable` is true. `obs_source_configurable` is true only when the filter type has get_properties (libobs obs-source.c:1055-1059). `invert_polarity_filter` has no get_properties (invert-audio-polarity.c:40-48), yet it is a registered audio filter type that the Add filter menu offers (see the s2-run1 evidence). The item still gets `setCheckState(...)`, so a tick is drawn, but without the UserCheckable flag it cannot be toggled.
- **Failure scenario:**
  1. The user adds Invert Polarity to the mic and hears a problem.
  2. They try to untick it to compare, as the chain's hint says ("untick to bypass"). Nothing happens.
  3. The only way back is to remove the filter.
  4. An OBS collection imported with a disabled Invert Polarity filter can never be turned on in Spindle.
- **Evidence:**
  ```
  Qt::ItemFlags flags = Qt::ItemIsSelectable | Qt::ItemIsEnabled;
  if (f.configurable)
      flags |= Qt::ItemIsUserCheckable;
  item->setFlags(flags);
  item->setCheckState(f.enabled ? Qt::Checked : Qt::Unchecked);
  ```
- **Suggested fix:** Base checkability on whether the filter type is available (typeName or type known), not on `configurable`. Keep `configurable` only for the Properties button.

### UIC-3 (P2, CONFIRMED): Encoder option edits do not mark Output or Stream as unsaved, and are later dropped without notice

- **Where:**
  - app/src/ui/SettingsPage.cpp:324-345 (trackPending only watches widgets inside the section).
  - app/src/ui/SettingsPage.cpp:720-723 (stream "Encoder options…"), 977-984 (recording "Encoder options…" and "Use defaults").
  - app/src/ui/SettingsPage.cpp:1606-1635 (editEncoderOptions writes `*json`).
  - app/src/ui/SettingsPage.cpp:1501 and 1523 (loadFromProfile resets the JSON).
- **What:** "Keep these options" in the encoder dialog, and "Use defaults", change only `m_encoderJson` or `m_streamEncoderJson`. Neither calls `setPending`, and the dialog is a separate QDialog that trackPending does not watch. The summary line updates to "N changed option(s)" while the side card keeps saying "Saved. These settings are used for the next recording." (or "…next stream."). Only Save writes the JSON (1694, 819).
- **Failure scenario:**
  1. The user sets x264 options (for example preset or profile), clicks "Keep these options" and sees the summary change. The section still reads "Saved", so they leave Settings.
  2. They record. The old encoder options are used.
  3. At the next profile reload, the edited JSON is replaced from the profile without a word. "Use defaults" behaves the same way: the reset appears to take effect but is never saved.
- **Evidence:**
  ```
  connect(m_encoderOptions, &QPushButton::clicked, this, [this]() {
      editEncoderOptions(m_encoder, &m_encoderJson, QStringLiteral("Recording encoder options"));
      updateEncoderSummary();
  });
  connect(m_encoderReset, &QPushButton::clicked, this, [this]() {
      m_encoderJson.clear();
      updateEncoderSummary();
  });
  ```
- **Suggested fix:** After the JSON changes (dialog accepted, or reset), call `setPending(QStringLiteral("output"), true)` or `setPending(QStringLiteral("stream"), true)`. For example, have editEncoderOptions return whether the options changed.

### UIC-4 (P2, CONFIRMED): The On/— text on the Audio page track matrix goes stale when routes change elsewhere

- **Where:**
  - app/src/ui/AudioPage.cpp:744-753 (syncTrackStates).
  - app/src/ui/AudioPage.cpp:795-807 (the text is set at creation and in the `toggled` handler only).
  - app/src/ui/AudioPage.cpp:235-242 (the channel inspector's track checkboxes).
- **What:** When a route changes from anywhere other than the matrix button itself, syncTrackStates runs. Route changes can come from the channel inspector's track checkboxes, a console strip, or the engine's `audio_mixers` signal (queueAudioState → audioStateChanged). syncTrackStates updates `setChecked` under a QSignalBlocker, so the `toggled` handler that updates the text never runs. The button's checked look and its text then disagree: a routed button reads "—" and an unrouted one reads "On". The accessible name does not carry the state, so screen-reader users depend on the checked state alone.
- **Failure scenario:**
  1. The user unticks "Track 2" for Mic in the channel inspector.
  2. The matrix cell for Mic and Track 2 becomes unchecked but still reads "On".
  3. The user reads the matrix, believes the mic is on the VOD track, and records without it.
- **Evidence:**
  ```
  const QSignalBlocker block(boxes[t]);
  boxes[t]->setChecked(c.mixers & (1u << t));
  ...
  connect(box, &QPushButton::toggled, this, [this, box, uuid, t](bool on) {
      box->setText(on ? QStringLiteral("On") : QStringLiteral("—"));
  ```
- **Suggested fix:** In syncTrackStates, also call `boxes[t]->setText(boxes[t]->isChecked() ? "On" : "—")`.
- **Overlap note:** Distinct from S4-20 as far as can be told. S4-20 appears to be about the route buttons being clipped or sized (see the comment at AudioPage.cpp:154-156). This finding is about their text and state disagreeing.

### UIC-5 (P2, CONFIRMED): OBS collections whose names contain `: / ? * " < > |` cannot be imported, and the dialog asks for something it does not offer

- **Where:**
  - app/src/ui/MigrationDialog.cpp:197-208.
  - app/src/engine/ObsImport.cpp:433-473 (the name check in importCollection) and 169-177 (`c.name` is the OBS display name from the JSON "name", with the file base name as fallback).
- **What:** The import target is `c.name + " (from OBS)"`, with no sanitising. OBS allows display names such as "Stream: Main" or "Day/Night" (OBS stores the file under a sanitised base name). importCollection refuses any target that matches `[<>:"/\\|?*\x00-\x1F]` with an error telling the user to "Choose a collection name without …". MigrationDialog has no name field, so the user cannot do what the message asks.
- **Failure scenario:**
  1. A user whose OBS collection is called "Main: Gaming" selects it and clicks Import.
  2. The failure list shows "Main: Gaming: Choose a collection name without …".
  3. Every retry fails the same way, and the only workaround is to rename the collection in OBS.
- **Evidence:**
  ```
  QString target = c.name + QStringLiteral(" (from OBS)");
  for (int n = 2; QFileInfo::exists(m_studio->collectionPath(target)); ++n)
      target = QStringLiteral("%1 (from OBS %2)").arg(c.name).arg(n);
  ...
  if (importCollection(c, target, &record, &error)) {
  ```
- **Suggested fix:** Before building `target`, replace the reserved characters in `c.name`, for example with `paths::sanitizeFileName` or `-`, or ask for a name when the original is not valid.

### UIC-6 (P3, CONFIRMED): Some in-window and common editing keys are accepted as global hotkeys

- **Where:**
  - app/src/core/GlobalHotkeys.cpp:73-89 (ownShortcut) and 155-180 (refusal).
  - app/src/core/GlobalHotkeys.hpp:15 (the comment says Spindle's "own in-window shortcuts are refused").
  - app/src/ui/ScenesPanel.cpp:62-63 and app/src/ui/SourcesPanel.cpp:79-80 (Ctrl+Up and Ctrl+Down move the scene or source).
- **What:**
  - ownShortcut lists only Ctrl+0-9, Ctrl+R, Ctrl+B and Ctrl+Comma. Ctrl+Up and Ctrl+Down, which are Spindle's own move shortcuts (also listed in Settings at SettingsPage.cpp:1287), pass.
  - For Ctrl alone, only 14 letters are refused. Ctrl+Left/Right/Home/End/Delete/Insert/PageUp/PageDown (all mapped by virtualKey at GlobalHotkeys.cpp:30-41), which are common word- and document-navigation keys, are accepted and shown as working everywhere.
  - RegisterHotKey takes the key system-wide, so binding Ctrl+Up to "Next scene" makes Spindle's own scene and source move shortcuts do nothing, and takes Ctrl+arrow word navigation away from every text editor while the hotkeys are on.
- **Failure scenario:**
  1. The user binds Ctrl+Up and Ctrl+Down to Previous and Next scene, and Settings accepts them.
  2. Reordering scenes with Ctrl+Up now switches scenes on Program instead.
  3. In every other app, Ctrl+Up and Ctrl+Down (paragraph navigation) also switch the live scene.
- **Evidence:**
  ```
  if (k == Qt::Key_R) return QStringLiteral("starting or stopping the recording");
  ...
  static const QSet<unsigned> editing = {'A','C','V','X','Z','Y','S','F','N','O','P','W','T','Q'};
  ```
- **Suggested fix:**
  - Add Ctrl+Up and Ctrl+Down (and any other in-window shortcuts) to ownShortcut.
  - Refuse Ctrl and Ctrl+Shift combined with arrows, Home, End, PageUp, PageDown, Delete or Insert.

### UIC-7 (P3, CONFIRMED): A profile change from another page throws away unsaved Settings edits, and the side card then says "Saved"

- **Where:**
  - app/src/ui/SettingsPage.cpp:248-253 (profileChanged → loadFromProfile when not self-initiated).
  - app/src/ui/SettingsPage.cpp:1472-1484 (loadFromProfile resets every field and clears `m_pending`).
  - app/src/ui/AudioPage.cpp:398-411 (the monitoring device is written with updateProfile).
- **What:** Any profile write from another page reloads every Settings form from the profile and clears all pending flags, including in unrelated sections. The comment shows the reload is intended for "profile replaced elsewhere", but the user's unsaved edits in Stream, Output or Video are lost without a prompt, and the cards go back to "Saved".
- **Failure scenario:**
  1. The user edits the recording folder and bitrate in Settings without saving. The section shows Unsaved.
  2. They switch to Audio and change the monitoring device.
  3. Back in Settings, the edits are gone and the card says "Saved. These settings are used for the next recording."
- **Evidence:**
  ```
  connect(studio, &Studio::profileChanged, this, [this]() {
      if (m_selfUpdate) refreshStatus();
      else loadFromProfile(); // profile replaced elsewhere (onboarding, Audio page)
  ...
  page->m_pending.clear();
  ```
- **Suggested fix:** Reload only the sections that are not pending, or only the fields the external change touched. If a pending section must be reloaded, say so with a notice.

### UIC-8 (P3, SUSPECTED): The "on Program" tally and the "Edits are live" note can stay set after a timed transition ends

- **Where:**
  - app/src/ui/BroadcastPage.cpp:547-558 (updateStudioState).
  - app/src/ui/SourcesPanel.cpp:369-385 and app/src/ui/InspectorPanel.cpp:315-337, 403-408.
  - Supporting: ObsAlertStage.cpp:626-630 (`sourceOnProgram` is `obs_source_active`).
- **What:** "On Program" is computed from `obs_source_active`. During a timed transition (for example a 3 s Fade), the outgoing Program scene stays active until the transition finishes. The UI refreshes on scene and Studio Mode signals, but nothing fires when the old scene becomes inactive at the end of the transition, and updateStudioState is not connected to sceneItemsChanged. If the user picks the outgoing scene for Preview during the transition, the "This scene is on Program" or "Edits are live" warnings stay until some unrelated refresh.
- **Failure scenario:** In Studio Mode with a 3 s Fade, the user transitions and immediately picks the previous scene for Preview. When the fade ends, the Sources and Inspector panels still warn that edits are live, which they no longer are. This errs toward over-warning (misleading UI), and does not cause unsafe live edits.
- **Suggested fix:** Refresh the tally when the transition stops (a `transition_stop` signal or the engine's transition-finished notification), or compare against the engine's current Program scene uuid instead of `obs_source_active`.

## Checked and fine

**Quit flow (MainWindow.cpp 396-492)**
- The confirm appears only when streaming or recording (418-434).
- Outputs are stopped with the event loop running, polled every 100 ms by quitTick, with a 20 s fallback, after which the engine's shutdown stops them by force (435-450, 469-490).
- A second close while quitting is ignored (404-407).
- On `m_quitReady`, `saveWorkspace()` and `m_hotkeys->releaseAll()` run before accept (398-402).
- The global hotkeys are held during the wait (setQuitting), and runHotkey returns early while quitting (276-277).
- An unsaved automation Flow is settled before the confirm (410-417).
- The QA hold path re-enables the UI.
- ObsEngine stopStreaming and cancelStreaming handle the Connecting and Reconnecting phases, so quitting during a connect does not hang beyond the fallback.

**Go Live and stream keys**
- A stream starts only from the OutputBar Go Live button, through requestGoLive, then `GoLiveDialog::canOffer`, then a modal dialog whose default button is "Not now" (GoLiveDialog.cpp:161-169), then startStreaming (OutputBar.cpp:183-196).
- No hotkey action can start a stream: the action list is at GlobalHotkeys.cpp:93-108, and runHotkey has no stream branch. Ending a stream asks for confirmation (OutputBar.cpp:198-207).
- The stream key is never displayed. The Go Live row says "Saved in Windows Credential Manager (not shown)" (GoLiveDialog.cpp:148), and the Settings key state shows only saved or not saved (SettingsPage.cpp:780-788).
- The key is entered in a QLineEdit with Password echo (732-740).
- The "stream saved" log line has no key (847-850).
- A custom server with userinfo or a query string is refused (810-815). No tooltip or accessible name contains the key.

**Studio Mode**
- A click in the scene list selects Preview through selectScene (ScenesPanel.cpp:65-74).
- Sources and Inspector follow `editSceneUuid` (SourcesPanel.cpp:198-232; InspectorPanel.cpp:275, 297).
- The Program preview is read-only and does not take focus in Studio Mode (BroadcastPage.cpp:511-518).
- Transition and Cut are disabled when Preview equals Program (590-599).
- The transition hotkey is refused when Studio Mode is off (MainWindow.cpp:283-288).
- The studio preview widget, and the ObsPreview it owns, are deleted on exit (493-500).

**Settings**
- Saving the Stream section is locked while streaming. Output, Video and preset changes are locked while outputs are active (SettingsPage.cpp:1553-1589, 987-994).
- Restart-needed states compare against the values at start (393-408).
- Numbers are clamped by the spinbox ranges:
  - bitrate 500-100000
  - keyframe 1-10
  - retries 0-100
  - delay 1-60
  - crop 0-16384
  - sync offset uses the engine's constants
- parseResolution requires even values from 32 to 16384. Folders must be absolute, the file name must not be empty, at least one track must be chosen, the VOD track must differ from the live track, and the scaled size cannot exceed the output size.

**Global hotkeys**
- Off by default.
- Each key editor's FocusWatcher calls setSuspended on FocusIn, FocusOut and Hide (SettingsPage.cpp:73-89, 1260-1263), so no hotkey fires while a key is being typed.
- `releaseAll` runs on close and in the destructor (GlobalHotkeys.cpp:198-206).
- `fire()` checks enabled, suspended and held. Duplicate and in-use keys are detected, and MOD_NOREPEAT is set.
- Destruction order is safe: the central widget, which owns SettingsPage, is destroyed before `m_hotkeys`.
- No action touches Twitch or starts a stream.

**Migration**
- Scanning runs only on request, and Spindle's own folder is refused (MigrationDialog.cpp:130-134).
- Import copies from the OBS folder with QFile::copy and checks hashes. Nothing writes into the OBS folder. Rollback moves only the Spindle collection.

**Lifetimes and layout**
- Source row widgets and mixer strips are released with deleteLater.
- QSignalBlocker and `m_updating` guards prevent feedback loops in the lists.
- Layout fitting exists for the 1100x680 case: BroadcastPage fitToolbar and fitColumns, SettingsPage placeSides, PerformanceStrip fitMetrics. The sidebar's nav buttons (Theme.cpp padding) fit in about 640 px, which is no more than 680.
- `setFixedHeight(QWIDGETSIZE_MAX)` resets are the safe Qt idiom.
- Synchronous UI-thread work seen here (the MigrationDialog scan and import, which are user-started and modal) is in the area of F-18 and is not reported again.

## Not reviewed

None in the bundle: all 36 bundle files were read in full (see the Manifest). The supporting engine and upstream files listed under the Manifest were read only in the excerpts named, to trace the findings, and are not claimed as reviewed.
