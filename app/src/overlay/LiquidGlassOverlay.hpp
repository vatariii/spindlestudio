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
// Test messages reach only the private preview unless the owner turns on
// "Show test messages on stream" for this session.
#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSize>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include <deque>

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
	static LgSourceCheck checkFolder(const QString &folder);
	// Copies the folder (allowlisted files only) and writes the generated
	// page; reloads every page that shows the copy.
	bool setUp(const QString &folder, QString *error);
	bool updateCopy(QString *error);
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
	quint64 delivered() const { return m_delivered; }
	int queued() const { return int(m_queue.size()); }

signals:
	void changed();

private:
	struct Pending {
		QJsonObject payload;
		bool test = false;
		bool previewOnly = false;
		QString avatarUser; // waiting for this user's picture
		qint64 deadline = 0;
	};

	void loadPrefs();
	void savePrefs();
	void onBus(const events::BusEvent &event);
	void enqueue(QJsonObject payload, bool test, bool previewOnly, const QString &userId);
	void pump();
	void send(const Pending &p);
	bool avatarsShown() const;
	bool hasTargets() const;
	void scheduleScan();
	void scan();
	bool writeCopy(const QString &folder, QString *error);
	bool writeLookFile(QString *error) const;
	void pushLook();
	void reloadPages();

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
	mutable qint64 m_sourceCheckedAt = 0;
	mutable State m_cachedState = State::NotSetUp;

	QList<engine::SourceAudition *> m_previews;
	std::deque<Pending> m_queue;
	QTimer m_pumpTimer;
	QString m_lastPreviewMessageId;
	quint64 m_dispatched = 0;
	quint64 m_delivered = 0;
};

} // namespace spindle::overlay
