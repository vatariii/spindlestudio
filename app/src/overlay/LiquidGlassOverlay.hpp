// SPDX-License-Identifier: GPL-2.0-or-later
//
// The owner's Liquid Glass chat overlay, fed by Studio.
//
// Studio never edits the owner's overlay folder. On request it makes a
// private copy under <config>/creator/liquid-glass/ with a generated page
// (index-studio.html) that
//   * leaves out twitch-auth.js (it holds a token) and the dev/tools folders,
//   * carries a Content-Security-Policy with connect-src 'none', so the copy
//     can make no network connection of its own (no second Twitch reader),
//   * runs a guard before the overlay's script.js that turns off its Twitch,
//     WebSocket, demo, 7TV and profile-picture paths and its postMessage /
//     'lgm:message' inputs, and applies the look chosen in Studio,
//   * runs a typed bridge after script.js that accepts one DOM event,
//     'spindle-lgm', with checked fields only.
// Chat reaches the copy from the event bus (the one EventSub connection),
// through obs-browser's javascript_event; obs-browser re-serializes the
// JSON, so chat text can only arrive as data, and the overlay renders it
// with textContent.
//
// Delivery is one way: a page that is still loading misses events and
// cannot say so. Studio therefore numbers every event (gen, seq) per stream
// of pages (on-stream pages, private previews) and repeats a snapshot of
// what should be on screen after anything that can (re)load a page, plus a
// slow heartbeat. The bridge applies each event once, so the repeats change
// nothing on a page that is up to date. Nothing here confirms that a page
// showed an event: delivered() counts events obs-browser accepted.
//
// Moderation (delete, clear user, clear) and look changes never wait behind
// a message that is waiting for its author's profile picture, and remove
// matching messages that have not been sent yet. A picture that arrives
// after its message is sent as a patch.
//
// Reading, hashing and copying the owner's folder run on a worker thread.
//
// Test messages reach only the private preview unless the owner turns on
// "Show test messages on stream" for this session.
#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QSize>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>
#include <QVector>

#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <vector>

namespace spindle {
class Studio;
}
namespace spindle::engine {
class SourceAudition;
}
namespace spindle::events {
class EventBus;
struct BusEvent;
} // namespace spindle::events
namespace spindle::chat {
class ChatService;
}

namespace spindle::overlay {

struct LgSourceCheck {
	bool ok = false;
	QString version; // LiquidGlassChat version found in script.js
	QString problem; // why the folder cannot be used (empty when ok)
	QString hash;    // SHA-256 over the files Studio copies
};

// A browser source that shows Studio's copy.
struct LgInstance {
	QString sourceUuid;
	QString name;
	QStringList scenes;        // scenes that contain it
	QStringList visibleScenes; // scenes where its item is visible
};

// A browser source that loads the owner's own overlay folder directly (for
// example one imported from OBS). It connects to Twitch by itself.
struct LgLegacy {
	QString sourceUuid;
	QString name;
	QStringList visibleScenes;
	bool hiddenByStudio = false;
};

class LiquidGlassOverlay final : public QObject {
	Q_OBJECT

public:
	static constexpr int kSchema = 1;
	static constexpr const char *kEventName = "spindle-lgm";
	static constexpr const char *kSourceName = "Chat overlay (Liquid Glass)";
	enum class State { NotSetUp, Ready, SourceChanged, SourceMissing };
	// The two streams of pages: on-stream browser sources showing the copy,
	// and the private previews (which also see test messages).
	enum Target : int { Program = 0, Preview = 1 };
	using Done = std::function<void(bool ok, const QString &error)>;

	LiquidGlassOverlay(Studio *studio, events::EventBus *bus, chat::ChatService *chat,
			   QObject *parent = nullptr);
	~LiquidGlassOverlay() override;
	static LiquidGlassOverlay *instance();
	Studio *studio() const { return m_studio; }

	// --- the owner's folder (read only) and Studio's copy -----------------
	QString sourceFolder() const { return m_sourceFolder; }
	// Folders of Liquid Glass overlays that browser sources in the loaded
	// collection point at.
	QStringList suggestedFolders() const;
	// Reads and hashes the folder on the calling thread.
	static LgSourceCheck checkFolder(const QString &folder);
	// Copies the folder (allowlisted files only) and writes the generated
	// page on a worker thread, then reloads every page that shows the copy.
	// done runs on the GUI thread, and only while context still exists.
	void setUp(const QString &folder, QObject *context, Done done);
	void updateCopy(QObject *context, Done done);
	bool copying() const { return m_copying; }
	// Never reads the folder on the GUI thread: the folder is checked in the
	// background at most every few seconds and changed() follows a change.
	State state() const;
	QString stateText() const;
	QString installedVersion() const { return m_installedVersion; }
	QDateTime installedAt() const { return m_installedAt; }
	static QString copyDir();
	static QString pagePath();

	// --- look ----------------------------------------------------------------
	// Effective look: the owner's config.js, then Studio's changes.
	QJsonObject look() const;
	QJsonObject lookOverrides() const { return m_look; }
	QJsonObject ownLook() const; // config.js (or the overlay's built-in defaults)
	static bool isValidLookValue(const QString &key, const QJsonValue &value);
	static QStringList lookKeys();
	bool setLookValue(const QString &key, const QJsonValue &value);
	void resetLook();
	bool showNotices() const { return m_showNotices; }
	void setShowNotices(bool on);
	// Session only, never saved: test messages also go to the on-stream copy.
	bool testOnProgram() const { return m_testOnProgram; }
	void setTestOnProgram(bool on);

	// --- scenes ------------------------------------------------------------
	QVector<LgInstance> instances() const { return m_instances; }
	QVector<LgLegacy> legacyOverlays() const { return m_legacy; }
	// Adds a browser source showing the copy to the scene; returns its uuid.
	QString addToScene(const QString &sceneUuid, QString *error);
	// Hides every visible item of the imported overlay(s) and sets them to
	// unload while hidden, so they stop reading chat. Recorded for restore.
	bool hideLegacy(QString *error);
	bool restoreLegacy(QString *error);
	bool legacyHiddenByStudio() const;

	// --- private preview ------------------------------------------------------
	QSize canvasSize() const;
	QJsonObject browserSettings() const; // for a browser source showing the copy
	// The private preview shows only the message area (at the overlay's own
	// 1080p scale), so messages are readable in a side panel.
	QSize previewSize() const;
	QJsonObject previewSettings() const;
	void attachPreview(engine::SourceAudition *preview);
	void detachPreview(engine::SourceAudition *preview);
	// Test chat for the private preview only: chat, chat-mod, chat-emote,
	// chat-long, notice, delete-last, clear.
	void sendPreviewTest(const QString &kind);

	// Bridge payload for a chat bus event (empty when the overlay does not
	// show it). Public for the self-test.
	QJsonObject payloadFor(const events::BusEvent &event) const;
	quint64 dispatched() const { return m_dispatched; }
	// Events obs-browser accepted for a page; not a confirmation that a page
	// showed them (a loading page drops events; snapshots fill them in).
	quint64 delivered() const { return m_delivered; }
	quint64 syncsSent() const { return m_syncsSent; }
	quint64 purged() const { return m_purged; } // unsent messages removed by moderation
	int queued() const { return int(m_queue.size()); }

	// --- QA ----------------------------------------------------------------
	// The page for an index.html (empty and *error set when refused).
	static QString transformIndexForTesting(const QString &html, QString *error);
	// A chat bus event, as if the bus had published it.
	void qaDeliver(const events::BusEvent &event);
	void qaReloadPages() { reloadPages(); }
	// Holds back every snapshot (a negative control: what a page shows
	// without the resync).
	void qaHoldSnapshots(bool hold) { m_qaHoldSnapshots = hold; }
	struct QaDispatch {
		QString type;
		QString id;
		quint64 seq = 0;
		int target = Program;
		qint64 atNs = 0; // qaClockNs()
	};
	static qint64 qaClockNs();
	void qaRecordDispatches(bool on);
	QVector<QaDispatch> qaDispatches() const { return m_qaDispatches; }
	QJsonObject qaSyncFrame(int target) const { return syncFrame(target); }
	int qaShownCount(int target) const { return int(m_channel[target].shown.size()); }

signals:
	void changed();

private:
	struct Pending {
		QJsonObject payload;
		bool test = false;
		bool toProgram = true;
		bool toPreview = true;
		QString avatarUser;      // the author's picture is wanted but was not known yet
		bool waitAvatar = false; // hold the queue for it until deadline
		qint64 deadline = 0;
		QString userId;        // author (or moderation target), for purges
		QStringList userNames; // their login and display name, lower case
	};
	// A message as last sent to a stream of pages, for snapshots.
	struct Shown {
		quint64 seq = 0;
		QJsonObject payload;
		QString userId;
		QStringList userNames;
		qint64 sentAt = 0;
		bool needsAvatar = false;
	};
	struct Channel {
		quint32 gen = 1;
		quint64 seq = 0;
		std::deque<Shown> shown; // oldest first, bounded
	};

public:
	// Results of the worker thread (public for the file-local helpers).
	struct SourceCheck {
		QString signature;
		LgSourceCheck check;
		bool hashed = false;
	};
	struct CopyResult {
		bool ok = false;
		QString error;
		QString signature;
		LgSourceCheck check;
	};

private:
	void loadPrefs();
	void savePrefs();
	void onBus(const events::BusEvent &event);
	void enqueue(QJsonObject payload, bool test, bool previewOnly, const QString &avatarUser, const QString &userId,
		     const QStringList &userNames);
	void purgePending(const Pending &control);
	void pump();
	void send(const Pending &p);
	void deliver(int target, const Pending &p);
	int dispatchTo(int target, const QString &json);
	void onAvatarReady(const QString &userId, const QString &url);
	void requestSync();
	void armSyncTimer();
	void onSyncTimer();
	void syncPages();
	QJsonObject syncFrame(int target) const;
	bool avatarsShown() const;
	bool hasTargets() const;
	void scheduleScan();
	void scan();
	void finishSetUp(const QString &folder, const CopyResult &result, const QPointer<QObject> &context,
			 const Done &done);
	void startSourceCheck();
	void finishSourceCheck(quint64 generation, const SourceCheck &result);
	bool writeLookFile(QString *error) const;
	void pushLook();
	void reloadPages();
	void readOwnLook() const;

	Studio *m_studio;
	events::EventBus *m_bus;
	chat::ChatService *m_chat;

	QString m_sourceFolder;
	QString m_installedHash;
	QString m_installedVersion;
	QDateTime m_installedAt;
	QJsonObject m_look;
	bool m_showNotices = true;
	bool m_testOnProgram = false;
	QJsonObject m_legacyRecord; // collection -> [{source, scene, item, shutdown}]

	QVector<LgInstance> m_instances;
	QVector<LgLegacy> m_legacy;
	QTimer m_scanTimer;
	mutable QHash<QString, QPair<qint64, bool>> m_scriptCache; // script.js path -> (mtime, is Liquid Glass)

	// Background work on the owner's folder (one job at a time).
	QThreadPool m_io;
	std::shared_ptr<std::atomic_bool> m_cancel;
	bool m_copying = false;
	quint64 m_checkGeneration = 0; // results of older checks are dropped
	bool m_checkRunning = false;
	qint64 m_sourceCheckedAt = 0;
	qint64 m_sourceHashedAt = 0;
	SourceCheck m_lastCheck;
	State m_cachedState = State::Ready;
	// config.js / script.js literals, read once per copy (not per message).
	mutable bool m_ownLookRead = false;
	mutable QJsonObject m_ownLook;
	mutable double m_canvasScale = 1.0;

	QList<engine::SourceAudition *> m_previews;
	std::deque<Pending> m_queue;
	QTimer m_pumpTimer;
	Channel m_channel[2];
	std::vector<qint64> m_syncDue; // epoch ms
	QTimer m_syncTimer;
	QTimer m_heartbeat;
	QString m_lastPreviewMessageId;
	quint64 m_dispatched = 0;
	quint64 m_delivered = 0;
	quint64 m_syncsSent = 0;
	quint64 m_purged = 0;
	bool m_qaRecord = false;
	bool m_qaHoldSnapshots = false;
	QVector<QaDispatch> m_qaDispatches;
};

} // namespace spindle::overlay
