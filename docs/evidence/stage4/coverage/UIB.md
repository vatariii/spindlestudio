# Coverage: UIB

Reviewer: subagent UIB (Claude Opus 5.5), Repository and commit: <studio repo> 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

## Manifest

| Path | Lines in file | Lines read | Notes |
|---|---|---|---|
| app/src/ui/chat/ChatPage.hpp | 86 | 1-86 | |
| app/src/ui/chat/ChatPage.cpp | 635 | 1-635 | |
| app/src/ui/chat/ChatView.hpp | 226 | 1-226 | |
| app/src/ui/chat/ChatView.cpp | 1040 | 1-1040 | |
| app/src/ui/chat/OverlayPanel.hpp | 120 | 1-120 | |
| app/src/ui/chat/OverlayPanel.cpp | 713 | 1-713 | |
| app/src/ui/insights/InsightsPage.hpp | 128 | 1-128 | |
| app/src/ui/insights/InsightsPage.cpp | 1208 | 1-1208 | |
| app/src/ui/music/MusicPage.hpp | 166 | 1-166 | |
| app/src/ui/music/MusicPage.cpp | 1308 | 1-1308 | |
| app/src/ui/music/TonearmPanel.hpp | 180 | 1-180 | |
| app/src/ui/music/TonearmPanel.cpp | 1041 | 1-1041 | |
| app/src/ui/twitch/ActivityFormat.hpp | 27 | 1-27 | |
| app/src/ui/twitch/ActivityPage.hpp | 121 | 1-121 | |
| app/src/ui/twitch/ActivityPage.cpp | 1283 | 1-1283 | |
| app/src/ui/twitch/TwitchAccountPanel.hpp | 122 | 1-122 | |
| app/src/ui/twitch/TwitchAccountPanel.cpp | 760 | 1-760 | |
| app/src/ui/SceneStage.hpp | 89 | 1-89 | |
| app/src/ui/SceneStage.cpp | 587 | 1-587 | |
| app/src/ui/RelinkDialog.hpp | 96 | 1-96 | |
| app/src/ui/RelinkDialog.cpp | 533 | 1-533 | |
| Total in scope | 10469 | all | |

Consulted (partial, outside the bundle, to trace calls): chat/ChatModel.hpp (1-142), chat/ChatModel.cpp (1-319), twitch/TwitchBroker.cpp (371-521), overlay/LiquidGlassOverlay.hpp (100-180), engine/BroadcastEngine.hpp (53-77, 195-300), engine/ObsPropertiesDialog.hpp/.cpp (110-122), engine/ObsEngineFilters.cpp (97-104), engine/ObsEngine.cpp (2495-2545), ui/Widgets.hpp (all), ui/Widgets.cpp (76-207, 272-299), ui/MainWindow.cpp (165-215), ui/ScenesPage.cpp (100-140, 400-411), music/NowPlayingService.cpp (130-160), music/GsmtcReader.cpp (87-94, 611-614), music/SpindleQueue.hpp (49-109), app/HealthMonitor.cpp (242-264), automation/AutomationEngine.cpp (44).

## Findings

### UIB-1 (P2, CONFIRMED): Now-playing metadata from any media app is rendered as rich text (HTML) on the Music page and in the Tonearm panel
- Where: app/src/music/NowPlayingService.cpp:145-147 (no sanitising) -> app/src/ui/music/MusicPage.cpp:397-402, 510-519; app/src/ui/Widgets.cpp:76-82 (`label()`), 153-166 (ElidedLabel tooltip); app/src/ui/music/TonearmPanel.cpp:90-95 (`wrapped()`), 233, 1026-1028.
- What: title, artist, album and source app name come from Windows media sessions (GSMTC). Any app that plays media sets them, including any web page through the Media Session API. They go into plain `QLabel`s that keep the default `Qt::AutoText`. Neither `label()`, `elidedLabel()` nor `wrapped()` calls `setTextFormat(Qt::PlainText)`. The ElidedLabel tooltip passes the full text to `QToolTip::showText`, which uses the same heuristic. `Qt::mightBeRichText` treats any text whose first line contains a known tag (`<img …>`, `<h1>`, `<table>`, `<font>`, `<a>`) as HTML. In TonearmPanel the title is put inside a sentence ("Playing: %1…"), so the tag is still on the first line.
- Failure scenario: the streamer plays something on a web page that sets `mediaSession.metadata.title = '<h1 style="font-size:96px">…</h1>'` or `'<img src="file://host/share/a.png" width=3000>'`. The Music page header and the Tonearm panel's status line then render that HTML: oversized or spoofed text, and broken layout on a page that S4-18 already found tight. For `<img src="file://…">`, the QLabel's QTextDocument falls back to its default local-file loader and opens the path with `QFile`. A UNC host would make Windows try SMB to that host. That last step comes from Qt's default `QTextDocument::loadResource` and was not checked at runtime. If it is confirmed, this finding should go up to P1.
- Evidence:
  - `np.title = qs(s.title); np.artist = qs(s.artist); np.album = qs(s.album);` (NowPlayingService.cpp:145-147)
  - `m_title = elidedLabel(QString(), m_npTrack);` … `setElidedText(m_title, np.title);` (MusicPage.cpp:397, 516)
  - `auto *l = new QLabel(text, parent);` (Widgets.cpp:78, no text format set)
  - `meta = QStringLiteral("Playing: %1%2. The overlay shows it.").arg(np.title, …)` into `m_metadata = wrapped(...)` (TonearmPanel.cpp:1027-1028, 233)
- Other sinks of the same kind, lower exposure: Spindle queue titles, requester names and Spindle `reason` text go to AutoText ElidedLabels, tooltips, `m_lastResult` and the `confirm()` body (MusicPage.cpp:285-294, 851-862, 884-897, 1167-1188, 989). Whether Spindle echoes viewer-typed query text in `reason` cannot be checked from this repository. Scene names from an imported collection go into the item tooltip at SceneStage.cpp:489. This is separate from S4-12, which is about tooltip behaviour, not text format.
- Suggested fix: set `Qt::PlainText` in `label()`, `chip()`, `wrapped()` and ElidedLabel. Before calling `QToolTip::showText` or `setToolTip` with external text, escape it with `toHtmlEscaped()` and wrap it in `<qt>…</qt>`, or pass it through a small helper that does that. Do the same for `confirm()` heading and body.

### UIB-2 (P2, CONFIRMED): Tonearm "All settings…" reloads the panel before the properties dialog is used, so the panel stays stale and a later Apply reverts the dialog's edits
- Where: app/src/ui/music/TonearmPanel.cpp:296-302; app/src/engine/ObsPropertiesDialog.cpp:118-122; TonearmPanel.cpp:636-646, 741-781.
- What: `openSourcePropertiesByUuid` creates the dialog and calls `dialog->open()`. That call is window-modal and returns at once. `selectTarget(m_target)`, commented "reload what the dialog changed", therefore runs before the user changes anything. It re-reads `m_live` and recreates the audition from the old settings. Nothing reloads them when the dialog closes: the panel only listens for scene and collection changes (308-316). `applyToLive` then writes `settingsToApply()`, which is the complete audition settings object built from that stale snapshot, back to the live source.
- Failure scenario: select a Tonearm overlay, click "All settings…", change a value the source already had set (a colour, a text option or the frequency source), and press OK. The live overlay changes, but the panel and its audition still show the old look. Then change the preset in the panel and click "Apply to overlay": every key carried in the stale audition settings is written back, and the edit made in the dialog is silently undone on the live overlay.
- Evidence: `e->openSourcePropertiesByUuid(window(), m_target); selectTarget(m_target); // reload what the dialog changed` (TonearmPanel.cpp:300-301); `auto *dialog = new SourcePropertiesDialog(parent, source); dialog->open();` (ObsPropertiesDialog.cpp:120-121); `QJsonObject out = auditionSettings();` … `e->updateSourceSettings(m_target, compact(settings), error)` (TonearmPanel.cpp:743, 772).
- Suggested fix: have `openSourceProperties` return the dialog, or take a completion callback, and call `selectTarget(m_target)` from its `finished` signal, guarded by a `QPointer` to the panel. Another option is to reload whenever the engine reports that the target source's settings changed.

### UIB-3 (P2, SUSPECTED): The relink dialog stats missing, possibly unreachable, paths on the UI thread, and its "nearest existing folder" walk stops after one level
- Where: app/src/ui/RelinkDialog.cpp:128-135, called from 324 (Choose folder…) and 434 (Choose file… / double-click).
- What: `nearestExistingFolder` calls `QDir::exists()` and `cdUp()` on the old path of a missing file, on the UI thread. Missing media is often on a NAS, a disconnected mapped drive or another PC's share (`\\oldpc\stream\…`). On Windows, a stat of an unreachable UNC host blocks until the network timeout, typically tens of seconds. The function makes up to three such calls: `exists`, then `cdUp`, then `exists` again. While it blocks, the whole studio UI is frozen during a broadcast. Output keeps running, but there are no controls. Separately, and CONFIRMED: `QDir::cdUp()` does nothing and returns false when the parent does not exist. The 16-step loop therefore never climbs more than one level, and when two or more levels are gone the picker opens at the home folder instead of the nearest surviving ancestor.
- Failure scenario: a collection imported from another PC has media at `\\STUDIO-OLD\media\overlays\logo.png`. The user opens Relink and clicks "Choose folder…". The UI hangs while `exists()` times out, three times in a row, and then the picker opens at the home folder.
- Evidence: `QDir d = QFileInfo(path).absoluteDir(); for (int i = 0; i < 16 && !d.exists(); ++i) if (!d.cdUp()) break;` (RelinkDialog.cpp:130-133)
- Suggested fix: skip the probe for UNC and network-drive paths, or work it out off the UI thread, for example once in the scan thread at dialog start. Walk up by string (`QFileInfo(p).path()` repeatedly) and test each level instead of using `cdUp()`.

### UIB-4 (P3, CONFIRMED): During a send cooldown, every composer refresh starts another self-rearming 1 s timer, so the timers multiply
- Where: app/src/ui/chat/ChatPage.cpp:418-419, with callers at 233, 258-265, 394.
- What: `refreshComposer()` arms `QTimer::singleShot(1000, this, &ChatPage::refreshComposer)` whenever `wait > 0`, and each firing arms another. It is also called from `refreshState()` on every `rowsInserted` and `modelReset` of the shared chat model, on every keystroke and on broker signals. Every call made during a cooldown therefore starts one more independent chain, which lives until the cooldown ends (up to 30 s). Both ChatPage instances, the page and the Broadcast dock, are connected to the same model.
- Failure scenario: "Send as bot" is selected, and automation replies (AutomationEngine.cpp:44, `sendChat(text, true, …)`) have used up the bot's 20 messages per 30 s, so `sendCooldownSec(true)` is above 0. A busy chat inserts rows several times a second. After 30 s there are hundreds of live chains per page, each re-running `refreshComposer` (placeholder, tooltip, counter and button text updates) every second, which makes UI-thread work grow quadratically until the window clears.
- Evidence: `if (wait > 0) QTimer::singleShot(1000, this, &ChatPage::refreshComposer);` (ChatPage.cpp:418-419); `connect(service->model(), &QAbstractItemModel::rowsInserted, this, &ChatPage::refreshState);` (264)
- Suggested fix: use one member `QTimer` (single shot, 1 s) that is restarted only if it is not already active, or a repeating timer that runs only while `wait > 0`.

### UIB-5 (P3, CONFIRMED): The Insights process table is cleared and rebuilt on every sample, so keyboard and screen-reader users lose their place
- Where: app/src/ui/insights/InsightsPage.cpp:975-993, with the tree set up at 136-147.
- What: the process tree is focusable (`Qt::StrongFocus`, `SingleSelection`, all columns show focus). Each host sample runs `m_processes->clear()` and recreates every item, which drops the current item and the selection. The sessions tree is rebuilt the same way on `sessionsChanged`.
- Failure scenario: a keyboard user tabs into "Spindle Studio processes" and arrows down to the encoder helper to read its memory. At the next sample the current item disappears and focus is back on nothing, so the arrow position resets and a screen reader re-announces the table. The row cannot be held long enough to read it.
- Evidence: `m_processes->setUpdatesEnabled(false); m_processes->clear(); … new QTreeWidgetItem(m_processes);` (InsightsPage.cpp:976-980)
- Suggested fix: update the existing items in place, matched by PID, and remove or add only those that changed. Or remember the current PID and restore it after the rebuild.

### UIB-6 (P3, SUSPECTED): "Mark played" and "It is / is not in the player" go to Spindle without confirmation, against the page's own rule
- Where: app/src/ui/music/MusicPage.cpp:1151-1153 and 1191-1195; the rule is at MusicPage.hpp:10-11.
- What: the header says "irreversible effects are shown before they are sent". `request.cancel` and `request.remove` ask first (1167-1189), but `request.markPlayed` and `request.resolve` (delivered / not_delivered) are sent directly from the row's menu. Marking a queued request as played most likely takes it out of Spindle's line for good. Telling Spindle that a song "is not in the player" may make it place the song again. Spindle's side of both actions cannot be checked from this repository.
- Failure scenario: the user opens the menu of the wrong row in a long list, or one rebuilt under them, and picks "Mark played". The viewer's request leaves the line with no prompt and no undo.
- Evidence: `add(QStringLiteral("Mark played"), QStringLiteral("request.markPlayed"), r.canMarkPlayed());` … `m_control->send(sendAction, payload, QString(), revision);` with no confirm branch for these actions (MusicPage.cpp:1153, 1195)
- Suggested fix: add a `confirm()` for markPlayed and both resolve outcomes that names the song and requester and says what Spindle will do. Otherwise, correct the header if Spindle treats these as reversible.

## Checked and fine

- Chat text, names, badges and emotes: ChatView paints every line with `QPainter::drawText` as plain text (ChatView.cpp:446-462, reply text 324-329 and 435-440). Badges and emotes are images. The model has no ToolTipRole (ChatModel.cpp:80-98), so no viewer text reaches a rich-text widget from the chat list. The composer status, reply and empty labels are PlainText (ChatPage.cpp:177, 196, 226).
- Moderation: `ChatPage::moderate` returns on `line.test` and always shows a destructive `confirm()` (ChatPage.cpp:585-633). Quick actions are checked again in the page with copies (243-254). Key and quick-bar paths check policy (ChatView.cpp:719-741, 916-929). `quickActionsFor` disables actions for test, self, broadcaster, deleted and no-mod lines (499-525). The context menu captures copies before `exec` (540-569). "Clear view" is local only (130-132). The broker refuses to time out its own id (TwitchBroker.cpp:494).
- Pause, hold and scroll: hover hold and release (ChatView.cpp:931-954); scroll away and back (659-675, wheel and drag via `actionTriggered` at 555); End resumes (713-716); hide releases the hold (1024-1038). The pending queue merges in order on unpause and deleted marks reach pending lines (ChatModel.cpp:130-146, 304-306). No trimming happens while paused. Only one view on the shared model is visible at a time (MainWindow.cpp:178-193).
- Delegate and layout cache: keyed by `seq`; forgotten on `rowsRemoved` (ChatView.cpp:580-585) and cleared on reset (561-564); refresh is budgeted (610-633). The quick bar uses a persistent index (220, 858). Line copies are taken before any emit or dialog (735-736, 792-793, 927-928).
- Overlay preview: a private `createAudition` copy, stopped on hide and in the destructor (OverlayPanel.cpp:236-239, 289-320). Test lines go to the preview only (161-162). "Test on stream" needs a destructive confirm (654-668). `setUp`/`updateCopy` callbacks are guarded by context.
- Activity and Twitch account: all viewer text is PlainText or delegate-painted (ActivityPage.cpp:153-166, 493-588, 633-640, 781, 908). Tooltips show timestamps only (378-381). Replaying while live asks first (1219-1228). No token is shown or logged. Only the device code, verification URI and identity are shown, and the stream key is never shown (TwitchAccountPanel.cpp:326-327, 448-455). Sign-outs are confirmed.
- Spindle queue control: every change goes through `m_control->send` (MusicPage.cpp:996, 1001, 1195, 1224, 1261). The database view is read-only. Nothing polls while hidden (338-365). The revision is read before the confirm dialog (1167).
- Tonearm: the audition is private, and the live source changes only on Apply or Add (TonearmPanel.cpp:763-812). Online artwork lookup asks first (952-960). Switching target while dirty asks (272-278).
- Insights: labels are PlainText (282-286, 409, 737-745). Clearing history needs a destructive confirm (572-584). Export goes only to a user-chosen path (1158-1206). Refresh runs only while visible (595-612).
- SceneStage: names and badges are painted plain (SceneStage.cpp:172-192, 277-287). Selection and keyboard position survive a refresh by uuid, with focus restored (471-498). The focus ring is visible on tally-coloured cards too (140-145). Accessible name and description are set per item (487-488). Enter or double-click activates (ScenesPage.cpp:127).
- Relink: the search runs off the UI thread, bounded (depth 12, 250k entries), cancellable, and does not follow symlinks, junctions or shortcuts (RelinkDialog.cpp:57-97). Stale or cancelled results are dropped by generation and `QPointer` (349-358). Candidates come only from the folder the user picked, or the file they picked. Ambiguous matches start unchecked (313-314). Nothing changes until Relink (496-531). The engine checks again that the owner exists and that the file is still missing, and writes no files (ObsEngine.cpp:2495-2545). The log has counts only (415-416, 528). The status label is PlainText (194). The destructor wait is bounded at 2 s and then the thread is detached (231-246).

## Not reviewed

- Everything in the bundle was read in full (see Manifest).
- Not verified: Spindle's own handling of `request.markPlayed` and `request.resolve` (UIB-6), and whether Spindle's `reason` text can contain viewer input (UIB-1). Spindle is a separate application.
- Not verified: Qt's `QTextDocument::loadResource` UNC behaviour at runtime (UIB-1). Nothing was built or run, as the brief requires.
