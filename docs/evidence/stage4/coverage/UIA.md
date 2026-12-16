# Coverage: UIA (ui core widgets, Alerts, Assets, Audio console, Automation, Broadcast docks)
Reviewer: subagent (UIA bundle), Repository and commit: <studio repo> 47209a91adcea308246913ada986daf6598aaf41, Date: 2026-12-16

The working tree under app/ is identical to the commit: `git diff --stat HEAD -- app/` is empty. Paths below are relative to app/src/.

## Manifest
| Path | Lines in file | Lines read | Notes |
|---|---|---|---|
| ui/Theme.cpp | 294 | 1-294 | |
| ui/Theme.hpp | 44 | 1-44 | |
| ui/TransitionsManager.cpp | 560 | 1-560 | |
| ui/TransitionsManager.hpp | 65 | 1-65 | |
| ui/Widgets.cpp | 394 | 1-394 | ElidedLabel is the root of UIA-3 |
| ui/Widgets.hpp | 76 | 1-76 | |
| ui/alerts/AlertsPage.cpp | 1648 | 1-1648 | UIA-2, UIA-6, UIA-7 |
| ui/alerts/AlertsPage.hpp | 198 | 1-198 | |
| ui/assets/AssetGridView.cpp | 738 | 1-738 | |
| ui/assets/AssetGridView.hpp | 134 | 1-134 | |
| ui/assets/AssetsPage.cpp | 1554 | 1-1554 | UIA-5 |
| ui/assets/AssetsPage.hpp | 171 | 1-171 | |
| ui/audio/AudioConsole.cpp | 434 | 1-434 | |
| ui/audio/AudioConsole.hpp | 107 | 1-107 | |
| ui/automation/AutomationPage.cpp | 1595 | 1-1595 | UIA-1, UIA-4 |
| ui/automation/AutomationPage.hpp | 156 | 1-156 | |
| ui/automation/RuleDialog.cpp | 609 | 1-609 | |
| ui/automation/RuleDialog.hpp | 105 | 1-105 | |
| ui/automation/RuleEditing.cpp | 143 | 1-143 | |
| ui/automation/RuleEditing.hpp | 45 | 1-45 | |
| ui/automation/RuleFlow.cpp | 2308 | 1-2308 | |
| ui/automation/RuleFlow.hpp | 245 | 1-245 | |
| ui/broadcast/ActivityDock.cpp | 135 | 1-135 | |
| ui/broadcast/ActivityDock.hpp | 48 | 1-48 | |
| ui/broadcast/NowPlayingDock.cpp | 285 | 1-285 | UIA-3 |
| ui/broadcast/NowPlayingDock.hpp | 62 | 1-62 | |
| **Total** | **12153** | **12153** | |

I also read these files outside the bundle, but only to trace the findings above. They are not claimed as reviewed:
- alerts/AlertEngine.cpp 422-447, 540-600, 676-701, plus the emit sites
- alerts/AlertEngine.hpp
- automation/AutomationEngine.cpp 308-334, 699-740, 870-887
- automation/Rewards.cpp 366-372, 632-640
- twitch/EventSubClient.cpp 38-48
- music/NowPlayingService.cpp 120-175
- assets/AssetLibrary.hpp
- assets/AssetLibrary.cpp 1502-1547
- ui/AudioPage.cpp 575-640
- ui/twitch/ActivityPage.cpp 125-180
- ui/MainWindow.cpp 130-171

## Findings

### UIA-1 (P1, CONFIRMED): Text a viewer typed into a redemption is rendered as HTML in the Channel points inbox tooltip
- Where: ui/automation/AutomationPage.cpp:1037-1040
- What: The "Their message" cell sets its tooltip to the raw `user_input` that the viewer typed. Item-view tooltips go through QAbstractItemDelegate::helpEvent and QToolTip::showText, which always use Qt::AutoText. If the text looks like HTML to Qt::mightBeRichText (a known tag anywhere before the first newline), it is rendered as rich text. The comment above the code says the opposite ("never interpreted"). The input comes from Rewards.cpp:637 (`d.input = t.text`) and Rewards.cpp:370 (`user_input.left(500)`). EventSubClient.cpp:38-48 `cleanText` removes only control characters, so `<` and `>` reach the tooltip.
- Failure scenario: A viewer redeems a reward that takes text input and types `<img src="file://203.0.113.5/s/a.png">` (or `<h1>…`, or a spoofed status line). The streamer hovers the cell in the inbox. QTextDocument resolves the image through its QFile fallback, which opens the UNC path `\\203.0.113.5\s\a.png` on the UI thread. The UI freezes until the SMB or WebDAV attempt times out, and the attempt is retried on each relayout because failed loads are not cached. Where outbound SMB is open, this also exposes the streamer's NTLM credentials. At minimum the tooltip can show arbitrary formatted, spoofed content. If SMB or WebDAV egress is open on users' machines, treat this as P0.
- Evidence:
  ```
  // Viewer text: plain text, one line, never interpreted.
  const QString input = d.input.simplified();
  it->setText(3, input);
  it->setToolTip(3, input);
  ```
- Suggested fix: Use `it->setToolTip(3, input.toHtmlEscaped())`. Better, apply one helper (`plainTip()`) to every tooltip and label that can carry text from Twitch or media. Neither the code inspected nor a repo-wide search found any tooltip escaping in the app (no `toHtmlEscaped`, `convertFromPlainText` or `mightBeRichText`).

### UIA-2 (P1, CONFIRMED): An Alerts "Events" checkbox is deleted inside its own toggled signal (use-after-free, focus lost)
- Where:
  - ui/alerts/AlertsPage.cpp:1248-1252 (handler)
  - ui/alerts/AlertsPage.cpp:231 (connect changed to refresh)
  - ui/alerts/AlertsPage.cpp:1223 (refresh calls refreshKinds)
  - ui/alerts/AlertsPage.cpp:1234-1237 (synchronous delete)
  - alerts/AlertEngine.cpp:549-562 (setRule emits changed)
- What: The toggled handler calls `m_engine->setRule(rule)`, which emits `changed()` synchronously. `changed` is connected directly to `AlertsPage::refresh`, which always calls `refreshKinds()`. That function `delete`s every row widget, including the QCheckBox whose `toggled` is still being emitted. When the signal returns, Qt keeps running on the freed object:
  1. QAbstractButton::setChecked builds `QAccessibleStateChangeEvent(this)`. This dereferences the dead object whenever an accessibility client (UIA, Narrator, Voice Access) is active.
  2. QCheckBox::nextCheckState then calls `QCheckBox::checkStateSet()`, which writes `d->noChange` and `d->publishedState` and emits `checkStateChanged` on the freed object.

  refreshKinds immediately allocates new QWidget and QCheckBox objects of the same size, so the freed memory is usually reused. That is why this rarely crashes visibly. The writes then land in the new rows' private data.
- Failure scenario: The streamer clicks "Cheer", or presses Space on it, in the Alerts page Events list. The result is heap use-after-free and memory corruption. With a screen reader or another UIA client running, this is a likely crash, in the middle of a stream. Even without a crash, keyboard focus is destroyed with the checkbox, so a keyboard user loses their place after every toggle. The Edit… button path (1270) is safe, because QAbstractButton guards `clicked` with a QPointer.
- Evidence:
  ```
  connect(box, &QCheckBox::toggled, this, [this, key](bool on) {
      KindRule rule = m_engine->rule(key); rule.enabled = on;
      m_engine->setRule(rule);            // emits changed() -> refresh() -> refreshKinds()
  });
  ...
  while (QLayoutItem *it = m_kindRows->takeAt(0)) { delete it->widget(); delete it; }
  ```
- Suggested fix: Update the existing rows in place, under QSignalBlocker, and rebuild only when the set of kinds changes. Otherwise, defer the rebuild with `QTimer::singleShot(0, this, …)` and use `hide()` + `deleteLater()`, as RuleFlow::rebuildActions does (RuleFlow.cpp:1545-1552). Then put focus back on the same row.

### UIA-3 (P1, CONFIRMED): Track title and artist from any media app are rendered as HTML in the Broadcast "Now playing" dock
- Where:
  - ui/broadcast/NowPlayingDock.cpp:74-76, 186-192
  - ui/Widgets.cpp:122-183 (ElidedLabel: the label never sets a text format; its tooltip at 157-165)
  - music/NowPlayingService.cpp:145-147 (copied raw from GSMTC)
- What: `m_title` and `m_artist` are ElidedLabels. ElidedLabel is a QLabel left at Qt::AutoText, and `refresh()` calls `setText(elided m_full)`. The GSMTC title, artist and album are copied without cleaning. The media session of any app (a browser tab via `navigator.mediaSession.metadata`, Spotify, SoundCloud uploads, Spindle playing a request) therefore reaches a rich-text QLabel. ElidedLabel's own tooltip also passes `m_full` to QToolTip::showText, which uses AutoText as well. Unlike UIA-1, no interaction is needed: the label renders while the dock is shown and the track plays. This is not S4-12: that item covered whether the tooltip appears, not how the text is interpreted.
- Failure scenario: The streamer plays a web page or track whose title is `<img src="file://203.0.113.5/x.png">`. A short payload fits in the label, so it is not elided. The Broadcast workspace then opens `\\203.0.113.5\x.png` on the UI thread on every layout or paint of the label. The consequences are a UI freeze during the broadcast and possible NTLM exposure where SMB or WebDAV egress is open. Even harmless markup such as `<b>`, `<font size=7>` or a fake "LIVE" status is rendered. If SMB or WebDAV egress is open on users' machines, treat this as P0.
- Evidence:
  ```
  setElidedText(m_title, np.title);                         // NowPlayingDock.cpp:186
  setElidedText(m_artist, by.join(QStringLiteral(" · ")));  // :192
  ElidedLabel(const QString &text, QWidget *parent) : QLabel(parent), m_full(text) { ... }  // no setTextFormat
  QToolTip::showText(static_cast<QHelpEvent *>(e)->globalPos(), tip, this);               // tip = m_full
  ```
- Suggested fix: In the ElidedLabel constructor, call `setTextFormat(Qt::PlainText)`. Elision is computed on the plain string anyway. Also escape `m_full` in the tooltip (`toHtmlEscaped()` and preserved newlines). This fixes every caller at once. Callers outside this bundle (OutputBar, AudioPage, BroadcastPage, SourcesPanel) inherit the same behaviour; I did not review their inputs. The Music page probably shows the same metadata (not reviewed).

### UIA-4 (P2, CONFIRMED): Automation List view deletes the rule and command tree items inside `itemChanged`
- Where:
  - ui/automation/AutomationPage.cpp:1369-1381 (ruleToggled)
  - ui/automation/AutomationPage.cpp:304-307 (rulesChanged handler)
  - ui/automation/AutomationPage.cpp:857 and 900 (`clear()`)
  - ui/automation/AutomationPage.cpp:492 and 590 (connections)
  - automation/AutomationEngine.cpp:328 (emit)
- What: Clicking a rule's check box runs `QTreeWidgetItem::setData(CheckStateRole)`. That emits `itemChanged`, which calls `ruleToggled` and then `setRuleEnabled`. `setRuleEnabled` emits `rulesChanged` synchronously, and the handler calls `refreshRules()` and `refreshCommands()`, which `clear()` both trees. The item is deleted while `QTreeWidgetItem::setData` is still on the stack. After `emitDataChanged`, that function reads `par` from the freed item, and QAbstractItemView::edit then calls `update()` with a stale QModelIndex. The error path (showError while the dialog runs inside itemChanged, then refresh) does the same.
- Failure scenario: Any rule or command on/off click causes a use-after-free read. It is usually harmless, because the new top-level items reuse the memory and `par` is null. It is still undefined behaviour on a control used often, and becomes a crash risk under page heap or if items ever get children.
- Evidence:
  ```
  connect(m_rulesTree, &QTreeWidget::itemChanged, this, &AutomationPage::ruleToggled);
  ... if (!m_engine->setRuleEnabled(id, on, &why)) { ... }   // emits rulesChanged synchronously
  connect(m_engine, &AutomationEngine::rulesChanged, this, [this]() { refreshRules(); refreshCommands(); });
  m_rulesTree->clear();
  ```
- Suggested fix: Make the rulesChanged connection queued, or `QTimer::singleShot(0, this, …)` the refresh. Alternatively, update the check states in place under `m_filling`.

### UIA-5 (P2, CONFIRMED): Offering a folder relink checks up to 5000 file paths synchronously on the UI thread
- Where: ui/assets/AssetsPage.cpp:1390-1394 (also 1179, `entryList` on the chosen folder in addFolder)
- What: After the user relinks one missing asset, `offerFolderRelink` walks every library asset (AssetLibrary kMaxFiles 5000). For each missing one under the old root, it calls `QFileInfo(newRoot + rest).isFile()` before showing the confirm dialog. If the user accepts, AssetLibrary::relinkFolder (outside the bundle, AssetLibrary.cpp:1502-1547) stats them all again. This is a different site from the F-18 list.
- Failure scenario: A collection moved to a NAS, a OneDrive folder or a slow USB disk, with a few thousand missing files. Relinking one file freezes Studio for seconds to tens of seconds, possibly while live, before any dialog appears.
- Evidence:
  ```
  for (const Asset &x : m_library->assets())
      if (x.missing && AssetLibrary::normalizedKey(x.path).startsWith(prefix) &&
          QFileInfo(newRoot + x.path.mid(oldRoot.size())).isFile())
          ++fixable;
  ```
- Suggested fix: Run the probe with QtConcurrent and a QPointer context. Show the offer when it finishes, and pass the found list to relinkFolder so it does not stat again.

### UIA-6 (P3, CONFIRMED): Background changes on the Alerts page lose keyboard focus and silently revert values not yet committed
- Where:
  - ui/alerts/AlertsPage.cpp:231 and 234 (`changed` and `currentSceneChanged` connected to refresh)
  - ui/alerts/AlertsPage.cpp:1189-1193 and 1223-1224 (refresh resets fields and rebuilds rows)
  - ui/alerts/AlertsPage.cpp:1232-1237 (delete)
  - ui/alerts/AlertsPage.cpp:1282-1289 (refreshPlacement)
  - ui/alerts/AlertsPage.cpp:563 and 692 (commit only on `editingFinished`)
- What: refresh() runs on every AlertEngine::changed and every program scene change. Background sources of `changed` include:
  - media probe results (AlertEngine.cpp:648)
  - scans (AlertEngine.cpp:1106)
  - automation switching scenes

  Each refresh does two things. It deletes and recreates all kind rows, so a focused checkbox or Edit… button vanishes and the window is left with no focus widget. It also resets "Wait up to" and the caption "Size" under QSignalBlocker. Those spin boxes commit only on `editingFinished`, so a value changed with the arrow keys or arrow buttons, and not yet committed, is overwritten.
- Failure scenario: The streamer raises "Wait up to" from 30 to 60 with the arrows. A scene switch (a hotkey or an automation rule) arrives before they leave the field, and the box shows 30 again. Tabbing away then commits 30. A keyboard user tabbed into the Events list loses focus on every scene switch.
- Suggested fix: Update rows in place (see UIA-2). Skip overwriting a spin box while it `hasFocus()`, or commit on `valueChanged` with a short debounce.

### UIA-7 (P3, CONFIRMED): The Recent and Waiting lists are rebuilt every 200 ms while an alert plays, so they cannot be scrolled
- Where: ui/alerts/AlertsPage.cpp:228-229 and 1309-1310 (200 ms timer calling refreshQueue), and 1330-1367 (`clear()` and refill of `m_pendingList` and `m_historyList`)
- What: refreshQueue runs on every progress tick and clears and refills both lists. With no selection, the history list snaps back to the top every 200 ms. With a selection, it jumps back to the selected row. The waiting list always snaps to the top.
- Failure scenario: During a raid or a gift burst, alerts play back to back for minutes. The streamer cannot scroll the Recent list (up to 100 entries) to find one to replay.
- Suggested fix: Update only the now-playing progress on the timer. Rebuild the lists on `queueChanged`, and only when their contents change, keeping the scroll position.

## Checked and fine
- **Theme:** token substitution and stylesheet build (Theme.cpp:251-259).
- **Widgets:**
  - `confirm()` puts the default focus on Cancel for destructive prompts (Widgets.cpp:290-293).
  - The ElidedLabel tooltip-on-demand fix (S4-12) is present (Widgets.cpp:153-167).
- **TransitionsManager:**
  - Reloads are deferred with `singleShot(0, this)` (222-225).
  - Override rows use `deleteLater` (316-317).
  - A focus-keeping signature is kept and updated by commit.
- **Alerts page, lifetimes:**
  - The audition token and QPointer pattern (837-874).
  - prepareMedia and usePack use a QPointer context (AlertEngine.cpp:425, 678).
- **Alerts page, explicit user action:** each of these asks first:
  - a test on stream (1052)
  - auditioning while live (264-273)
  - turning alerts on (1021)
  - switching to Studio alerts (984)
  - restoring Twitch Alerts (522)
- **Alerts page, viewer text:** labels that carry viewer names or captions are PlainText (343, 349, 384, 386, 460, 516, 581-589, 1439, 1537). History notes are engine strings.
- **Assets page and grid:**
  - The asset is copied before every modal dialog (1273, 1350, 1413, 1450, 1486).
  - `m_populating` guards are in place.
  - Tags and note are committed on change, hide and destruct.
  - Adding media while live asks first (1291-1298).
  - Explorer is started with an argument list (1339).
  - Value labels are PlainText (166).
  - Grid model incremental updates are consistent, and mimeData skips missing files.
- **AudioConsole:** `m_updating` guards. Strips are replaced with `deleteLater` by AudioPage (AudioPage.cpp:575-640).
- **RuleDialog and RuleEditing:**
  - `m_loading` guards.
  - Previews and problems are PlainText (101, 120, 423).
  - Wait rounding (515, S4-10).
  - The missing scene name is kept (287, 505-510; S4-09).
- **AutomationPage, Armed mode:** arming happens only through chooseMode with a confirm (1189-1237), and the check is reverted on cancel.
- **AutomationPage, Twitch writes:** every Twitch write asks first: create reward 1404, toggle 1473/1489, cost 1553, resolve 1574.
- **AutomationPage, other checks:**
  - The login is validated before "Open on Twitch" (1586).
  - Test while armed asks first (1318-1329).
  - Clear log asks first.
  - The audit shows only cleaned names and the reward title (AutomationEngine.cpp:870-887).
- **RuleFlow, lifetimes:**
  - Rail selection opens the rule outside the list signal (734-737).
  - Action cards are hidden and deleted with `deleteLater` (1545-1552).
  - The focus memo and restore work (1286-1312).
  - focusCard scrolls through a QPointer (1847-1851).
  - Drag uses a QPointer and applies the move only after `exec` (2158-2191).
  - Drop indices are bounds-checked in moveAction (1246-1255).
- **RuleFlow, undo and redo:**
  - Undo/redo/revert keep the live on/off switch (1319-1322, 1335-1338, 1351-1358).
  - Edits merge per field within 1200 ms, never for `struct:` edits (1133-1134).
  - Undo after save restores the draft as dirty.
  - Ctrl+Z inside a text field is left to the field by design (631-632).
- **RuleFlow, safety:**
  - Save never turns a rule on: a new rule is saved off, an existing one keeps its state (1376-1380).
  - The on/off switch is disabled for unsaved rules (1910).
  - "Changed elsewhere" or "deleted elsewhere" keeps a dirty draft and reloads a clean one (1420-1456).
  - The Settle dialog defaults to Keep (421-423).
  - Trace is a TEST dry run (AutomationEngine.cpp:699-714: `traceOnly` gives `dry`, the event is fake), and its UI says so.
- **ActivityDock:**
  - Rows have no buttons, so synchronous deletion is safe.
  - Event text and names are PlainText in makeRow (ActivityPage.cpp:154, 164).
  - It rebuilds only while visible.
- **NowPlayingDock:**
  - Its service pointer is never null (MainWindow.cpp:130-137).
  - The progress timer runs only while visible (234-237, 162).
  - Demand is registered on show and removed on hide.

## Not reviewed
Nothing in the bundle was left unread. The supporting files listed under the manifest were read only in the ranges given. Callers of ElidedLabel outside this bundle (OutputBar, AudioPage, BroadcastPage, SourcesPanel, the Music page) were not checked for untrusted input.
