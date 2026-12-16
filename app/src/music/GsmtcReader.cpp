// SPDX-License-Identifier: GPL-2.0-or-later
//
// GsmtcReader implementation (C++/WinRT). See GsmtcReader.hpp.
//
// Include order matters in this file: the C++/WinRT projection headers come
// first and no Qt header is included before them, because Qt's keyword
// macros (signals, slots, emit) clash with them. core/Log.hpp, which pulls in
// QString, is included last, after every WinRT header.
//
// Local Windows API only. Nothing here touches the network.

#ifndef _SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS
// C++/WinRT under C++17 includes <experimental/coroutine>; recent MSVC STLs
// turn its deprecation into a hard error unless this is defined (libobs-winrt
// defines the same). Nothing in this file uses coroutines.
#define _SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS
#endif

#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

#include "music/GsmtcReader.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

// Last on purpose (see the top of the file). No WinRT header may follow it.
#include "core/Log.hpp"

#pragma comment(lib, "windowsapp")

namespace spindle::music {

namespace {

namespace wf = winrt::Windows::Foundation;
namespace wmc = winrt::Windows::Media::Control;
namespace wss = winrt::Windows::Storage::Streams;
namespace wgi = winrt::Windows::Graphics::Imaging;

using Manager = wmc::GlobalSystemMediaTransportControlsSessionManager;
using Session = wmc::GlobalSystemMediaTransportControlsSession;
using MediaProperties = wmc::GlobalSystemMediaTransportControlsSessionMediaProperties;
using WinStatus = wmc::GlobalSystemMediaTransportControlsSessionPlaybackStatus;
using namespace std::chrono_literals;

constexpr auto kCoalesce = 100ms;          // collect a burst of events into one refresh
constexpr auto kSafetyRefresh = 5s;        // in case a player misses an event
constexpr auto kManagerRetry = 10s;        // after GSMTC itself failed
constexpr auto kCallTimeout = 5s;          // any media-session call (Spindle uses the same bound)
constexpr auto kThumbnailTimeout = 3s;     // each step of reading the cover
constexpr auto kCommandTimeout = 3s;       // play/pause, next, previous
constexpr uint64_t kMaxThumbnailBytes = 8ull * 1024 * 1024;
constexpr uint32_t kMaxArtworkSide = 512;
constexpr uint32_t kMaxSourceSide = 16384;
constexpr int kThumbnailTries = 3; // per track

// Thrown by Impl::bounded().
struct CallTimeout {};
struct Stopping {};

std::wstring wstr(const winrt::hstring &h)
{
	return std::wstring(h.c_str(), h.size());
}

std::wstring lower(std::wstring s)
{
	std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
	return s;
}

std::wstring trim(const std::wstring &s)
{
	const size_t first = s.find_first_not_of(L" \t\r\n");
	if (first == std::wstring::npos)
		return std::wstring();
	const size_t last = s.find_last_not_of(L" \t\r\n");
	return s.substr(first, last - first + 1);
}

std::string utf8(const std::wstring &s)
{
	return winrt::to_string(std::wstring_view(s));
}

std::string errorText(const winrt::hresult_error &e)
{
	char code[16];
	std::snprintf(code, sizeof(code), "0x%08X", static_cast<unsigned>(e.code().value));
	return std::string(code) + " " + winrt::to_string(e.message());
}

int64_t toMs(const wf::TimeSpan &ts)
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(ts).count();
}

int64_t nowUnixMs()
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(
		       std::chrono::system_clock::now().time_since_epoch())
		.count();
}

// 0 when the app left the time unset (a zero DateTime is the year 1601).
int64_t toUnixMs(const wf::DateTime &dt)
{
	if (dt.time_since_epoch().count() == 0)
		return 0;
	return std::chrono::duration_cast<std::chrono::milliseconds>(winrt::clock::to_sys(dt).time_since_epoch())
		.count();
}

GsmtcStatus mapStatus(WinStatus status)
{
	switch (status) {
	case WinStatus::Playing:
		return GsmtcStatus::Playing;
	case WinStatus::Paused:
		return GsmtcStatus::Paused;
	case WinStatus::Stopped:
	case WinStatus::Opened: // media is open but not playing
		return GsmtcStatus::Stopped;
	case WinStatus::Changing:
		return GsmtcStatus::Changing;
	case WinStatus::Closed:
		return GsmtcStatus::Closed;
	}
	return GsmtcStatus::Unknown;
}

const char *commandName(GsmtcCommand command)
{
	switch (command) {
	case GsmtcCommand::TogglePlayPause:
		return "play/pause";
	case GsmtcCommand::Play:
		return "play";
	case GsmtcCommand::Pause:
		return "pause";
	case GsmtcCommand::Next:
		return "next track";
	case GsmtcCommand::Previous:
		return "previous track";
	}
	return "command";
}

// The connection to the media-control broker is gone (for example after the
// shell restarted). The manager is requested again.
bool connectionLost(const winrt::hresult_error &e)
{
	const auto code = static_cast<uint32_t>(e.code().value);
	return code == 0x800706BAu    // RPC_S_SERVER_UNAVAILABLE
	       || code == 0x800706BEu // RPC_S_CALL_FAILED
	       || code == 0x80010108u // RPC_E_DISCONNECTED
	       || code == 0x80010012u; // RPC_E_SERVER_DIED_DNE
}

bool sameSnapshot(const GsmtcSnapshot &a, const GsmtcSnapshot &b)
{
	return a.available == b.available && a.reason == b.reason && a.appId == b.appId && a.appName == b.appName &&
	       a.title == b.title && a.artist == b.artist && a.album == b.album && a.albumArtist == b.albumArtist &&
	       a.artwork == b.artwork && a.positionMs == b.positionMs && a.durationMs == b.durationMs &&
	       a.positionUpdatedUnixMs == b.positionUpdatedUnixMs && a.status == b.status && a.rate == b.rate &&
	       a.canPlayPauseToggle == b.canPlayPauseToggle && a.canPlay == b.canPlay && a.canPause == b.canPause &&
	       a.canNext == b.canNext && a.canPrevious == b.canPrevious && a.trackSerial == b.trackSerial;
}

// Shared with the WinRT event handlers. Handlers may still be running on a
// WinRT thread-pool thread while the reader revokes them, so they hold this
// by shared_ptr and never touch the reader itself.
struct Signal {
	std::mutex mutex;
	std::condition_variable cv;
	bool stop = false;
	bool finished = true; // the reader thread has left run() (or never started)
	bool dirty = false;
	bool sessionsChanged = false;
	bool mediaChanged = false;
	std::deque<std::pair<GsmtcCommand, std::wstring>> commands;
	// The Windows call the reader is waiting for, so stop() can cancel it.
	winrt::agile_ref<wf::IAsyncInfo> inflight;

	void poke(bool sessions, bool media)
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			dirty = true;
			sessionsChanged = sessionsChanged || sessions;
			mediaChanged = mediaChanged || media;
		}
		cv.notify_all();
	}
};

} // namespace

// ---------------------------------------------------------------------------

struct GsmtcReader::Impl {
	explicit Impl(Callback cb) : callback(std::move(cb)), signal(std::make_shared<Signal>()) {}

	Callback callback;
	std::shared_ptr<Signal> signal;
	std::thread thread;

	// Reader thread only ----------------------------------------------------
	struct SessionHooks {
		Session::MediaPropertiesChanged_revoker media;
		Session::PlaybackInfoChanged_revoker playback;
		Session::TimelinePropertiesChanged_revoker timeline;
	};

	Manager manager{nullptr};
	Manager::SessionsChanged_revoker sessionsRevoker;
	Manager::CurrentSessionChanged_revoker currentRevoker;
	std::vector<SessionHooks> sessionHooks;
	Session chosen{nullptr};
	std::wstring chosenId;
	std::wstring trackKey;
	uint64_t trackSerial = 0;
	std::shared_ptr<const GsmtcArtwork> artwork;
	int thumbnailTries = 0;
	bool artworkRecheck = false;
	GsmtcSnapshot last; // last published
	bool published = false;
	GsmtcSnapshot lastRead; // last snapshot read from a session
	std::map<std::wstring, std::wstring> nameCache;
	std::wstring loggedReason;
	std::wstring loggedApp;

	void run();
	void loop();
	bool connect();
	void dropManager();
	void hookSessions();
	Session choose(const Session &current);
	void refresh();
	GsmtcSnapshot read(const Session &session);
	std::shared_ptr<const GsmtcArtwork> readArtwork(const wss::IRandomAccessStreamReference &ref);
	void runCommand(const std::pair<GsmtcCommand, std::wstring> &command);
	void publish(const GsmtcSnapshot &snap);
	void publishUnavailable(const std::wstring &reason);
	std::wstring friendlyName(const std::wstring &appId);
	bool waitStop(std::chrono::milliseconds timeout);

	// Waits for a Windows async call for at most `timeout`. On timeout the
	// call is cancelled (IAsyncInfo::Cancel) and CallTimeout is thrown; when
	// the reader is stopping, Stopping is thrown. Errors of the call itself
	// are rethrown by GetResults() as winrt::hresult_error.
	template<typename Async> auto bounded(const Async &op, wf::TimeSpan timeout)
	{
		{
			std::lock_guard<std::mutex> lock(signal->mutex);
			if (signal->stop) {
				try {
					op.Cancel();
				} catch (...) {
				}
				throw Stopping{};
			}
			try {
				signal->inflight = winrt::make_agile(wf::IAsyncInfo(op));
			} catch (...) {
				signal->inflight = {};
			}
		}
		const wf::AsyncStatus status = op.wait_for(timeout);
		bool stopping = false;
		{
			std::lock_guard<std::mutex> lock(signal->mutex);
			signal->inflight = {};
			stopping = signal->stop;
		}
		if (status == wf::AsyncStatus::Started || status == wf::AsyncStatus::Canceled) {
			try {
				op.Cancel();
			} catch (...) {
			}
			if (stopping)
				throw Stopping{};
			throw CallTimeout{};
		}
		return op.GetResults();
	}
};

void GsmtcReader::Impl::run()
{
	try {
		winrt::init_apartment(winrt::apartment_type::multi_threaded);
	} catch (const winrt::hresult_error &e) {
		log::error("Music: could not start the Windows media reader (%s)", errorText(e).c_str());
		publishUnavailable(L"Windows media controls could not be started on this computer.");
		return;
	}

	published = false;
	trackKey.clear();
	artwork.reset();
	thumbnailTries = 0;
	chosenId.clear();
	try {
		loop();
	} catch (const Stopping &) {
	} catch (const winrt::hresult_error &e) {
		log::error("Music: Windows media reader stopped (%s)", errorText(e).c_str());
		publishUnavailable(L"Windows media controls stopped responding. Restart Spindle Studio to read them again.");
	} catch (...) {
		log::error("Music: Windows media reader stopped after an unexpected error");
		publishUnavailable(L"Windows media controls stopped responding. Restart Spindle Studio to read them again.");
	}

	// Every WinRT object is released here, on the apartment that made it.
	dropManager();
	lastRead = GsmtcSnapshot{};
	last.artwork.reset();
	artwork.reset();
	{
		std::lock_guard<std::mutex> lock(signal->mutex);
		signal->inflight = {};
	}
	winrt::uninit_apartment();
}

bool GsmtcReader::Impl::waitStop(std::chrono::milliseconds timeout)
{
	std::unique_lock<std::mutex> lock(signal->mutex);
	signal->cv.wait_for(lock, timeout, [this] { return signal->stop; });
	return signal->stop;
}

void GsmtcReader::Impl::loop()
{
	for (;;) {
		{
			std::lock_guard<std::mutex> lock(signal->mutex);
			if (signal->stop)
				return;
		}
		if (!manager && !connect()) {
			if (waitStop(std::chrono::duration_cast<std::chrono::milliseconds>(kManagerRetry)))
				return;
			continue;
		}

		refresh();

		// Wait for an event, a command, the safety refresh or stop.
		bool sessions = false;
		bool media = false;
		std::deque<std::pair<GsmtcCommand, std::wstring>> commands;
		{
			std::unique_lock<std::mutex> lock(signal->mutex);
			signal->cv.wait_for(lock, kSafetyRefresh, [this] {
				return signal->stop || signal->dirty || !signal->commands.empty();
			});
			if (signal->stop)
				return;
			if (signal->dirty && signal->commands.empty()) {
				// Players raise several events for one change: let the burst end.
				signal->cv.wait_for(lock, kCoalesce,
						    [this] { return signal->stop || !signal->commands.empty(); });
				if (signal->stop)
					return;
			}
			sessions = signal->sessionsChanged;
			media = signal->mediaChanged;
			signal->dirty = false;
			signal->sessionsChanged = false;
			signal->mediaChanged = false;
			commands.swap(signal->commands);
		}
		if (media)
			artworkRecheck = true;
		if (sessions && manager) {
			try {
				hookSessions();
			} catch (const Stopping &) {
				throw;
			} catch (const winrt::hresult_error &e) {
				if (connectionLost(e))
					dropManager();
			}
		}
		for (const auto &command : commands)
			runCommand(command);
	}
}

bool GsmtcReader::Impl::connect()
{
	try {
		Manager m = bounded(Manager::RequestAsync(), kCallTimeout);
		if (!m) {
			publishUnavailable(L"Windows media controls are not available. Retrying.");
			return false;
		}
		manager = m;
		auto sig = signal;
		sessionsRevoker = manager.SessionsChanged(winrt::auto_revoke,
							  [sig](const auto &, const auto &) { sig->poke(true, false); });
		currentRevoker = manager.CurrentSessionChanged(
			winrt::auto_revoke, [sig](const auto &, const auto &) { sig->poke(false, false); });
		hookSessions();
		log::info("Music: reading Windows media controls (GSMTC, local only)");
		return true;
	} catch (const Stopping &) {
		throw;
	} catch (const CallTimeout &) {
		dropManager();
		publishUnavailable(L"Windows media controls did not answer. Retrying.");
	} catch (const winrt::hresult_error &e) {
		dropManager();
		log::warn("Music: Windows media controls unavailable (%s)", errorText(e).c_str());
		publishUnavailable(L"Windows media controls are not available on this computer. Retrying.");
	}
	return false;
}

void GsmtcReader::Impl::dropManager()
{
	sessionHooks.clear(); // each revoker revokes its handler
	sessionsRevoker.revoke();
	currentRevoker.revoke();
	chosen = nullptr;
	manager = nullptr;
}

void GsmtcReader::Impl::hookSessions()
{
	sessionHooks.clear();
	if (!manager)
		return;
	auto sig = signal;
	for (const Session &s : manager.GetSessions()) {
		SessionHooks hooks;
		try {
			hooks.media = s.MediaPropertiesChanged(
				winrt::auto_revoke, [sig](const auto &, const auto &) { sig->poke(false, true); });
			hooks.playback = s.PlaybackInfoChanged(
				winrt::auto_revoke, [sig](const auto &, const auto &) { sig->poke(false, false); });
			hooks.timeline = s.TimelinePropertiesChanged(
				winrt::auto_revoke, [sig](const auto &, const auto &) { sig->poke(false, false); });
		} catch (const winrt::hresult_error &) {
			continue; // the session went away meanwhile
		}
		sessionHooks.push_back(std::move(hooks));
	}
}

Session GsmtcReader::Impl::choose(const Session &current)
{
	std::vector<Session> sessions;
	std::vector<GsmtcCandidate> candidates;
	for (const Session &s : manager.GetSessions()) {
		GsmtcCandidate c;
		try {
			c.appId = wstr(s.SourceAppUserModelId());
			const auto info = s.GetPlaybackInfo();
			c.playing = info && info.PlaybackStatus() == WinStatus::Playing;
		} catch (const winrt::hresult_error &e) {
			if (connectionLost(e))
				throw;
			continue; // the session closed while we looked at it
		}
		c.isCurrent = current && s == current;
		c.isSticky = chosen && s == chosen;
		sessions.push_back(s);
		candidates.push_back(std::move(c));
	}

	// A player can re-create its session object for the same app: fall back
	// to the app id when the object itself is not in the list any more.
	auto byId = [&candidates](const std::wstring &id, bool GsmtcCandidate::*flag) {
		if (id.empty())
			return;
		for (const GsmtcCandidate &c : candidates)
			if (c.*flag)
				return;
		for (GsmtcCandidate &c : candidates) {
			if (c.appId == id) {
				c.*flag = true;
				return;
			}
		}
	};
	byId(chosenId, &GsmtcCandidate::isSticky);
	if (current) {
		std::wstring currentId;
		try {
			currentId = wstr(current.SourceAppUserModelId());
		} catch (const winrt::hresult_error &) {
		}
		byId(currentId, &GsmtcCandidate::isCurrent);
	}

	const int index = GsmtcReader::chooseSession(candidates);
	return index < 0 ? Session{nullptr} : sessions[static_cast<size_t>(index)];
}

void GsmtcReader::Impl::refresh()
{
	if (!manager)
		return;
	GsmtcSnapshot snap;
	try {
		const Session current = manager.GetCurrentSession();
		const Session pick = choose(current);
		if (!pick) {
			chosen = nullptr;
			chosenId.clear();
			trackKey.clear();
			artwork.reset();
			thumbnailTries = 0;
			snap.reason = L"Nothing is playing in a media app that reports to Windows.";
			publish(snap);
			return;
		}
		chosen = pick;
		snap = read(pick);
		chosenId = snap.appId;
		if (snap.appId != loggedApp) {
			loggedApp = snap.appId;
			log::info("Music: showing the media session of %s", utf8(snap.appName).c_str());
		}
	} catch (const Stopping &) {
		throw;
	} catch (const CallTimeout &) {
		snap = GsmtcSnapshot{};
		snap.reason = L"Windows media controls did not answer in time. Retrying.";
	} catch (const winrt::hresult_error &e) {
		snap = GsmtcSnapshot{};
		if (connectionLost(e)) {
			dropManager();
			snap.reason = L"Windows media controls restarted. Reconnecting.";
		} else {
			snap.reason = L"Windows media controls could not be read. Retrying.";
		}
		log::warn("Music: reading the media session failed (%s)", errorText(e).c_str());
	}
	publish(snap);
}

GsmtcSnapshot GsmtcReader::Impl::read(const Session &session)
{
	GsmtcSnapshot snap;
	snap.available = true;
	snap.appId = wstr(session.SourceAppUserModelId());
	snap.appName = friendlyName(snap.appId);
	const std::wstring lowered = lower(snap.appId);
	// Spindle's rule for the Apple Music session (apple_media.py).
	const bool apple = lowered.find(L"apple") != std::wstring::npos && lowered.find(L"music") != std::wstring::npos;

	if (const auto info = session.GetPlaybackInfo()) {
		snap.status = mapStatus(info.PlaybackStatus());
		if (const auto rate = info.PlaybackRate())
			snap.rate = rate.Value();
		if (!std::isfinite(snap.rate) || snap.rate <= 0.0)
			snap.rate = 1.0;
		if (const auto controls = info.Controls()) {
			snap.canPlayPauseToggle = controls.IsPlayPauseToggleEnabled();
			snap.canPlay = controls.IsPlayEnabled();
			snap.canPause = controls.IsPauseEnabled();
			snap.canNext = controls.IsNextEnabled();
			snap.canPrevious = controls.IsPreviousEnabled();
		}
	}

	bool reportedTime = false;
	if (const auto timeline = session.GetTimelineProperties()) {
		const int64_t start = toMs(timeline.StartTime());
		const int64_t end = toMs(timeline.EndTime());
		const int64_t position = toMs(timeline.Position());
		snap.durationMs = std::max<int64_t>(0, end - start);
		snap.positionMs = std::max<int64_t>(0, position - start);
		if (snap.durationMs > 0)
			snap.positionMs = std::min(snap.positionMs, snap.durationMs);
		snap.positionUpdatedUnixMs = toUnixMs(timeline.LastUpdatedTime());
		reportedTime = snap.positionUpdatedUnixMs > 0;
	}

	MediaProperties props{nullptr};
	try {
		props = bounded(session.TryGetMediaPropertiesAsync(), kCallTimeout);
	} catch (const CallTimeout &) {
		// A slow player: keep what it said last instead of blanking the card.
		if (lastRead.available && lastRead.appId == snap.appId) {
			snap.title = lastRead.title;
			snap.artist = lastRead.artist;
			snap.album = lastRead.album;
			snap.albumArtist = lastRead.albumArtist;
		}
	}
	if (props) {
		snap.title = trim(wstr(props.Title()));
		snap.artist = trim(wstr(props.Artist()));
		snap.album = trim(wstr(props.AlbumTitle()));
		snap.albumArtist = trim(wstr(props.AlbumArtist()));
		if (apple) {
			GsmtcReader::splitAppleArtistAlbum(&snap.artist, &snap.album);
			for (const wchar_t *sep : {L" \u2014 ", L" \u2013 "}) {
				const size_t at = snap.albumArtist.find(sep);
				if (at != std::wstring::npos)
					snap.albumArtist = trim(snap.albumArtist.substr(0, at));
			}
		}
	}

	const std::wstring key = snap.appId + L'\x1f' + snap.title + L'\x1f' + snap.artist + L'\x1f' + snap.album;
	const bool sameTrack = key == trackKey;
	if (!sameTrack) {
		trackKey = key;
		++trackSerial;
		artwork.reset();
		thumbnailTries = 0;
		artworkRecheck = false;
	}
	snap.trackSerial = trackSerial;

	// Position timestamp. When the app does not say when it reported the
	// position, keep the previous timestamp while nothing moved, so the
	// interpolated display does not jump back on every safety refresh.
	const int64_t now = nowUnixMs();
	if (!reportedTime) {
		if (sameTrack && lastRead.available && lastRead.positionMs == snap.positionMs &&
		    lastRead.status == snap.status && lastRead.positionUpdatedUnixMs > 0)
			snap.positionUpdatedUnixMs = lastRead.positionUpdatedUnixMs;
		else
			snap.positionUpdatedUnixMs = now;
	} else if (snap.positionUpdatedUnixMs > now) {
		snap.positionUpdatedUnixMs = now; // clock skew in the app
	}

	// Cover: once per track, plus a re-read when the player announces new
	// media properties for the same track (covers often arrive a moment
	// after the title). Never more than kThumbnailTries reads per track.
	const bool wantArtwork = props && !snap.title.empty() && thumbnailTries < kThumbnailTries &&
				 (!artwork || artworkRecheck);
	artworkRecheck = false;
	if (wantArtwork) {
		if (const auto ref = props.Thumbnail()) {
			++thumbnailTries;
			if (auto decoded = readArtwork(ref))
				artwork = std::move(decoded);
		}
	}
	snap.artwork = artwork;
	lastRead = snap;
	return snap;
}

std::shared_ptr<const GsmtcArtwork> GsmtcReader::Impl::readArtwork(const wss::IRandomAccessStreamReference &ref)
{
	try {
		const auto stream = bounded(ref.OpenReadAsync(), kThumbnailTimeout);
		if (!stream)
			return nullptr;
		const uint64_t size = stream.Size();
		if (size == 0 || size > kMaxThumbnailBytes) {
			stream.Close();
			return nullptr;
		}
		const auto decoder = bounded(wgi::BitmapDecoder::CreateAsync(stream), kThumbnailTimeout);
		const uint32_t width = decoder.PixelWidth();
		const uint32_t height = decoder.PixelHeight();
		if (width == 0 || height == 0 || width > kMaxSourceSide || height > kMaxSourceSide) {
			stream.Close();
			return nullptr;
		}
		uint32_t outW = width;
		uint32_t outH = height;
		const uint32_t longer = std::max(width, height);
		if (longer > kMaxArtworkSide) {
			const double scale = static_cast<double>(kMaxArtworkSide) / static_cast<double>(longer);
			outW = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(width * scale)));
			outH = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(height * scale)));
		}
		wgi::BitmapTransform transform;
		transform.ScaledWidth(outW);
		transform.ScaledHeight(outH);
		transform.InterpolationMode(wgi::BitmapInterpolationMode::Fant);
		const auto provider = bounded(decoder.GetPixelDataAsync(wgi::BitmapPixelFormat::Bgra8,
									 wgi::BitmapAlphaMode::Premultiplied, transform,
									 wgi::ExifOrientationMode::IgnoreExifOrientation,
									 wgi::ColorManagementMode::DoNotColorManage),
					      kThumbnailTimeout);
		const winrt::com_array<uint8_t> pixels = provider.DetachPixelData();
		stream.Close();
		if (pixels.size() != static_cast<size_t>(outW) * outH * 4)
			return nullptr;
		auto art = std::make_shared<GsmtcArtwork>();
		art->width = outW;
		art->height = outH;
		art->pixels.assign(pixels.begin(), pixels.end());
		return art;
	} catch (const Stopping &) {
		throw;
	} catch (const CallTimeout &) {
		log::warn("Music: the cover image did not arrive in time");
	} catch (const winrt::hresult_error &e) {
		log::warn("Music: the cover image could not be read (%s)", errorText(e).c_str());
	} catch (...) {
	}
	return nullptr;
}

void GsmtcReader::Impl::runCommand(const std::pair<GsmtcCommand, std::wstring> &command)
{
	const char *what = commandName(command.first);
	try {
		if (!chosen || chosenId != command.second) {
			log::warn("Music: %s not sent; the media session changed before the click arrived", what);
			return;
		}
		const auto info = chosen.GetPlaybackInfo();
		wmc::GlobalSystemMediaTransportControlsSessionPlaybackControls controls{nullptr};
		if (info)
			controls = info.Controls();
		if (!controls) {
			log::warn("Music: %s not sent; the app does not offer controls", what);
			return;
		}
		const bool playing = info.PlaybackStatus() == WinStatus::Playing;
		bool sent = false;
		bool accepted = false;
		switch (command.first) {
		case GsmtcCommand::TogglePlayPause:
			if (controls.IsPlayPauseToggleEnabled()) {
				sent = true;
				accepted = bounded(chosen.TryTogglePlayPauseAsync(), kCommandTimeout);
			} else if (playing && controls.IsPauseEnabled()) {
				sent = true;
				accepted = bounded(chosen.TryPauseAsync(), kCommandTimeout);
			} else if (!playing && controls.IsPlayEnabled()) {
				sent = true;
				accepted = bounded(chosen.TryPlayAsync(), kCommandTimeout);
			}
			break;
		case GsmtcCommand::Play:
			if (controls.IsPlayEnabled()) {
				sent = true;
				accepted = bounded(chosen.TryPlayAsync(), kCommandTimeout);
			}
			break;
		case GsmtcCommand::Pause:
			if (controls.IsPauseEnabled()) {
				sent = true;
				accepted = bounded(chosen.TryPauseAsync(), kCommandTimeout);
			}
			break;
		case GsmtcCommand::Next:
			if (controls.IsNextEnabled()) {
				sent = true;
				accepted = bounded(chosen.TrySkipNextAsync(), kCommandTimeout);
			}
			break;
		case GsmtcCommand::Previous:
			if (controls.IsPreviousEnabled()) {
				sent = true;
				accepted = bounded(chosen.TrySkipPreviousAsync(), kCommandTimeout);
			}
			break;
		}
		const std::string app = utf8(friendlyName(chosenId));
		if (!sent)
			log::info("Music: %s not sent; %s does not offer it right now", what, app.c_str());
		else
			log::info("Music: %s sent to %s at the user's request (%s)", what, app.c_str(),
				  accepted ? "accepted" : "the app declined");
	} catch (const Stopping &) {
		throw;
	} catch (const CallTimeout &) {
		log::warn("Music: %s did not get an answer in time", what);
	} catch (const winrt::hresult_error &e) {
		log::warn("Music: %s failed (%s)", what, errorText(e).c_str());
	}
}

void GsmtcReader::Impl::publish(const GsmtcSnapshot &snap)
{
	if (published && sameSnapshot(snap, last))
		return;
	last = snap;
	published = true;
	if (!snap.available && snap.reason != loggedReason) {
		loggedReason = snap.reason;
		log::info("Music: %s", utf8(snap.reason).c_str());
	} else if (snap.available) {
		loggedReason.clear();
	}
	if (!callback)
		return;
	try {
		callback(snap);
	} catch (...) {
		// A presentation error must never stop the reader.
	}
}

void GsmtcReader::Impl::publishUnavailable(const std::wstring &reason)
{
	GsmtcSnapshot snap;
	snap.reason = reason;
	publish(snap);
}

std::wstring GsmtcReader::Impl::friendlyName(const std::wstring &appId)
{
	const auto found = nameCache.find(appId);
	if (found != nameCache.end())
		return found->second;

	std::wstring name = GsmtcReader::knownAppName(appId);
	if (name.empty()) {
		// Packaged apps: Windows knows their display name (Windows 10 2004+).
		try {
			const auto info = winrt::Windows::ApplicationModel::AppInfo::GetFromAppUserModelId(appId);
			if (info)
				name = trim(wstr(info.DisplayInfo().DisplayName()));
		} catch (...) {
		}
	}
	if (name.empty()) {
		// "Vendor.App_hash!App" -> "App"; "player.exe" -> "player".
		std::wstring s = appId;
		if (const size_t bang = s.find(L'!'); bang != std::wstring::npos)
			s.resize(bang);
		if (const size_t underscore = s.find(L'_'); underscore != std::wstring::npos)
			s.resize(underscore);
		if (const size_t slash = s.find_last_of(L"\\/"); slash != std::wstring::npos)
			s = s.substr(slash + 1);
		if (s.size() > 4 && lower(s.substr(s.size() - 4)) == L".exe")
			s.resize(s.size() - 4);
		if (const size_t dot = s.find_last_of(L'.'); dot != std::wstring::npos && dot + 1 < s.size())
			s = s.substr(dot + 1);
		name = s.empty() ? appId : s;
	}
	if (nameCache.size() > 64)
		nameCache.clear();
	nameCache.emplace(appId, name);
	return name;
}

// ---------------------------------------------------------------------------

GsmtcReader::GsmtcReader(Callback callback) : d(std::make_unique<Impl>(std::move(callback))) {}

GsmtcReader::~GsmtcReader()
{
	stop();
}

bool GsmtcReader::start()
{
	if (d->thread.joinable()) {
		{
			std::lock_guard<std::mutex> lock(d->signal->mutex);
			if (!d->signal->stop)
				return true; // already running
			// The last run was asked to stop but may still be inside a
			// synchronous Windows call that cannot be cancelled: never wait
			// for it on the caller's (UI) thread (MUS-1). The caller asks
			// again shortly.
			if (!d->signal->finished)
				return false;
		}
		d->thread.join(); // it has left run(): returns at once
	}
	{
		std::lock_guard<std::mutex> lock(d->signal->mutex);
		d->signal->stop = false;
		d->signal->finished = false;
		d->signal->dirty = true;
		d->signal->sessionsChanged = false;
		d->signal->mediaChanged = false;
		d->signal->commands.clear();
		d->signal->inflight = {};
	}
	Impl *impl = d.get();
	d->thread = std::thread([impl] {
		impl->run();
		std::lock_guard<std::mutex> lock(impl->signal->mutex);
		impl->signal->finished = true;
	});
	return true;
}

void GsmtcReader::stop()
{
	if (!d->thread.joinable())
		return;
	requestStop();
	d->thread.join();
}

void GsmtcReader::requestStop()
{
	if (!d->thread.joinable())
		return;
	winrt::agile_ref<wf::IAsyncInfo> inflight;
	{
		std::lock_guard<std::mutex> lock(d->signal->mutex);
		if (d->signal->stop)
			return; // asked already; the call in flight was cancelled then
		d->signal->stop = true;
		inflight = d->signal->inflight;
	}
	d->signal->cv.notify_all();
	// Cancel the Windows call the reader is waiting for, so shutdown does not
	// wait for its timeout. The agile reference makes the call valid from
	// this (UI) thread's apartment.
	try {
		if (const auto info = inflight.get())
			info.Cancel();
	} catch (...) {
	}
}

bool GsmtcReader::running() const
{
	if (!d->thread.joinable())
		return false;
	std::lock_guard<std::mutex> lock(d->signal->mutex);
	return !d->signal->stop;
}

void GsmtcReader::sendCommand(GsmtcCommand command, const std::wstring &appId)
{
	{
		std::lock_guard<std::mutex> lock(d->signal->mutex);
		if (d->signal->commands.size() >= 8)
			return; // a stuck app; do not pile up clicks
		d->signal->commands.emplace_back(command, appId);
	}
	d->signal->cv.notify_all();
}

void GsmtcReader::refreshNow()
{
	d->signal->poke(false, false);
}

int GsmtcReader::chooseSession(const std::vector<GsmtcCandidate> &candidates)
{
	if (candidates.empty())
		return -1;
	auto find = [&candidates](auto predicate) {
		for (size_t i = 0; i < candidates.size(); ++i)
			if (predicate(candidates[i]))
				return static_cast<int>(i);
		return -1;
	};
	int index = -1;
	if ((index = find([](const GsmtcCandidate &c) { return c.playing && c.isSticky; })) >= 0)
		return index;
	if ((index = find([](const GsmtcCandidate &c) { return c.playing && isAppleMusic(c.appId); })) >= 0)
		return index;
	if ((index = find([](const GsmtcCandidate &c) { return c.playing && c.isCurrent; })) >= 0)
		return index;
	if ((index = find([](const GsmtcCandidate &c) { return c.playing; })) >= 0)
		return index;
	if ((index = find([](const GsmtcCandidate &c) { return c.isCurrent; })) >= 0)
		return index;
	if ((index = find([](const GsmtcCandidate &c) { return c.isSticky; })) >= 0)
		return index;
	if ((index = find([](const GsmtcCandidate &c) { return isAppleMusic(c.appId); })) >= 0)
		return index;
	return 0;
}

bool GsmtcReader::isAppleMusic(const std::wstring &appId)
{
	return lower(appId).find(L"appleinc.applemusic") != std::wstring::npos;
}

std::wstring GsmtcReader::knownAppName(const std::wstring &appId)
{
	static const struct {
		const wchar_t *needle; // lower case
		const wchar_t *name;
	} known[] = {
		{L"appleinc.applemusic", L"Apple Music"},
		{L"appleinc.itunes", L"iTunes"},
		{L"itunes.exe", L"iTunes"},
		{L"spotify", L"Spotify"},
		{L"microsoft.zunemusic", L"Media Player"},
		{L"microsoft.zunevideo", L"Films & TV"},
		{L"tidal", L"TIDAL"},
		{L"deezer", L"Deezer"},
		{L"amazonmusic", L"Amazon Music"},
		{L"amazon music", L"Amazon Music"},
		{L"youtubemusic", L"YouTube Music"},
		{L"foobar2000", L"foobar2000"},
		{L"musicbee", L"MusicBee"},
		{L"videolan.vlc", L"VLC"},
		{L"vlc.exe", L"VLC"},
		{L"winamp", L"Winamp"},
		{L"msedge", L"Microsoft Edge"},
		{L"microsoftedge", L"Microsoft Edge"},
		{L"chrome", L"Google Chrome"},
		{L"308046b0af4a39cb", L"Firefox"},
		{L"firefox", L"Firefox"},
		{L"opera", L"Opera"},
		{L"brave", L"Brave"},
		{L"vivaldi", L"Vivaldi"},
		{L"discord", L"Discord"},
	};
	const std::wstring id = lower(appId);
	for (const auto &k : known)
		if (id.find(k.needle) != std::wstring::npos)
			return k.name;
	return std::wstring();
}

void GsmtcReader::splitAppleArtistAlbum(std::wstring *artist, std::wstring *album)
{
	if (!artist || !album || !trim(*album).empty())
		return;
	for (const wchar_t *sep : {L" \u2014 ", L" \u2013 "}) {
		const size_t at = artist->find(sep);
		if (at == std::wstring::npos)
			continue;
		const std::wstring name = trim(artist->substr(0, at));
		const std::wstring rest = trim(artist->substr(at + std::wcslen(sep)));
		if (!name.empty() && !rest.empty()) {
			*artist = name;
			*album = rest;
			return;
		}
	}
}

} // namespace spindle::music
