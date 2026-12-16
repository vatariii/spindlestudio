// SPDX-License-Identifier: GPL-2.0-or-later
//
// GsmtcReader: reads Windows' Global System Media Transport Controls
// (Windows.Media.Control) on one dedicated multithreaded-apartment thread.
//
// Why Spindle Studio reads GSMTC itself: the Tonearm OBS source keeps its own
// now-playing state and exposes no API for it, so the Music page cannot ask
// Tonearm what is playing. This reader is a second, independent reader of the
// same local Windows source. It is a local Windows API only: nothing here
// touches the network.
//
// This header deliberately uses only standard C++ types. The C++/WinRT
// projection headers stay inside GsmtcReader.cpp, away from Qt's `signals`,
// `slots` and `emit` keyword macros; NowPlayingService is the Qt wrapper.
//
// Behaviour:
//  * Event driven (SessionsChanged, CurrentSessionChanged and, per session,
//    MediaPropertiesChanged, PlaybackInfoChanged, TimelinePropertiesChanged).
//    Bursts are coalesced (~100 ms); a slow safety refresh runs every 5 s.
//  * Every Windows call that can hang is bounded in time and cancelled on
//    timeout; stop() also cancels the call in flight, so shutdown is prompt.
//  * The cover image is read and decoded only when the track identity
//    changes (with a few bounded retries, because players often deliver the
//    cover a moment after the title), never per tick.
//  * Commands (play/pause, next, previous) are only ever sent when the user
//    clicks a control, and only to the session that is still shown, when that
//    session reports the control as enabled.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace spindle::music {

// Same order as NowPlaying::PlaybackStatus.
enum class GsmtcStatus { Stopped, Playing, Paused, Changing, Closed, Unknown };

enum class GsmtcCommand { TogglePlayPause, Play, Pause, Next, Previous };

// Decoded cover: 32-bit premultiplied BGRA (QImage::Format_ARGB32_Premultiplied
// on little-endian), rows packed (stride = width * 4). At most 512 px on the
// longer side, aspect ratio kept.
struct GsmtcArtwork {
	uint32_t width = 0;
	uint32_t height = 0;
	std::vector<uint8_t> pixels;
};

struct GsmtcSnapshot {
	bool available = false;
	std::wstring reason; // why unavailable, for the UI

	std::wstring appId;   // AppUserModelID
	std::wstring appName; // friendly name
	std::wstring title;
	std::wstring artist;
	std::wstring album;
	std::wstring albumArtist;
	// The same pointer is kept while the cover is unchanged, so consumers can
	// convert it once per track instead of once per update.
	std::shared_ptr<const GsmtcArtwork> artwork;

	int64_t positionMs = 0;
	int64_t durationMs = 0;
	int64_t positionUpdatedUnixMs = 0; // when the app reported positionMs (UTC)
	GsmtcStatus status = GsmtcStatus::Unknown;
	double rate = 1.0;

	bool canPlayPauseToggle = false;
	bool canPlay = false;
	bool canPause = false;
	bool canNext = false;
	bool canPrevious = false;

	uint64_t trackSerial = 0; // increments when (app, title, artist, album) changes
};

// One media session as the choice rule sees it.
struct GsmtcCandidate {
	std::wstring appId;
	bool playing = false;
	bool isCurrent = false; // Windows' current session
	bool isSticky = false;  // the session chosen last time
};

class GsmtcReader {
public:
	// Called on the reader thread whenever the published snapshot changes.
	// It must not block for long and must not call back into the reader.
	using Callback = std::function<void(const GsmtcSnapshot &)>;

	explicit GsmtcReader(Callback callback);
	~GsmtcReader(); // stops and joins the thread
	GsmtcReader(const GsmtcReader &) = delete;
	GsmtcReader &operator=(const GsmtcReader &) = delete;

	// Idempotent. After requestStop(), returns false without starting while
	// the last run is still ending (it may be inside a Windows call that
	// cannot be cancelled); the caller tries again later and never waits.
	bool start();
	void stop(); // idempotent; revokes event handlers and joins the thread
	// Asks the thread to stop and cancels the call in flight, without waiting:
	// the thread ends on its own and is joined by stop() or by the first
	// start() after it has ended.
	// For the UI thread, which must not wait for Windows.
	void requestStop();
	// True while the thread runs and has not been asked to stop.
	bool running() const;

	// Queued for the reader thread. Runs only when `appId` is still the shown
	// session and the session reports that control as enabled.
	void sendCommand(GsmtcCommand command, const std::wstring &appId);
	void refreshNow();

	// Pure helpers, exposed for the self-test.
	//
	// Session choice: a playing session first; while the session chosen last
	// time is still playing it stays chosen (sticky); among several playing
	// sessions Apple Music (AUMID containing "AppleInc.AppleMusic") wins, then
	// Windows' current session, then the first. With nothing playing: Windows'
	// current session, else the last chosen one, else Apple Music, else the
	// first. Returns an index into `candidates`, or -1 when it is empty.
	static int chooseSession(const std::vector<GsmtcCandidate> &candidates);
	static bool isAppleMusic(const std::wstring &appId);
	// Friendly name for well-known players and browsers; empty when unknown.
	static std::wstring knownAppName(const std::wstring &appId);
	// Apple Music for Windows reports "Artist — Album" in the artist field and
	// leaves the album empty (observed by Spindle, Nov 2026). Split it only
	// when the album is empty, at the first spaced em or en dash.
	static void splitAppleArtistAlbum(std::wstring *artist, std::wstring *album);

private:
	struct Impl;
	std::unique_ptr<Impl> d;
};

} // namespace spindle::music
