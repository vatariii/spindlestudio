// SPDX-License-Identifier: GPL-2.0-or-later
//
// What chat needs besides the messages: badge images (Twitch, global and
// channel), 7TV emotes (channel and global sets, optional), and profile
// pictures of chatters (Twitch, looked up in batches of up to 100 ids, one
// request at a time with 600 ms between them). Everything is held in memory with fixed limits and dropped on
// sign-out. Images go through ImageCache and its host allowlist.
#pragma once

#include <QCache>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>

class QNetworkAccessManager;

namespace spindle::twitch {
class TwitchBroker;
}

namespace spindle::chat {

class ImageCache;

struct ThirdPartyEmote {
	QString id;
	QString name;
	QString url; // https://cdn.7tv.app/emote/<id>/2x.webp
	bool animated = false;
};

struct BadgeInfo {
	QString url;
	QString title;
};

// https://static-cdn.jtvnw.net/emoticons/v2/<id>/<static|default>/dark/2.0,
// or empty when the id has unexpected characters.
QString twitchEmoteUrl(const QString &emoteId, bool animated);

class ChatAssets final : public QObject {
	Q_OBJECT

public:
	explicit ChatAssets(twitch::TwitchBroker *broker, QObject *parent = nullptr);
	~ChatAssets() override;

	static ChatAssets *instance();

	ImageCache *images() const { return m_images; }

	BadgeInfo badge(const QString &setId, const QString &version) const;
	const ThirdPartyEmote *sevenTvEmote(const QString &word) const;
	// Known profile picture URL, or empty (then a lookup is queued).
	QString avatarUrl(const QString &userId);

	void setSevenTvEnabled(bool on);
	bool sevenTvEnabled() const { return m_sevenTvEnabled; }
	int sevenTvCount() const { return m_sevenTv.size(); }
	QString sevenTvStatus() const { return m_sevenTvStatus; }
	int badgeCount() const { return m_badges.size(); }

	// Fetch badges (and 7TV when on) again for the signed-in channel.
	void refresh();
	// Test-only: adds a 7TV-style emote without any network request.
	void addTestEmote(const ThirdPartyEmote &emote);
	void addTestBadge(const QString &setId, const QString &version, const BadgeInfo &info);
	// Test-only: a profile picture that arrives now, as a finished lookup
	// announces it (avatarReady). Only Twitch's own image host is accepted.
	void addTestAvatar(const QString &userId, const QString &url);

signals:
	void assetsChanged();
	void avatarReady(const QString &userId, const QString &url);

private:
	void onSignedIn();
	void clearAll();
	void fetchBadges();
	void fetchSevenTv();
	void fetchSevenTvUrl(const QString &url, bool global, int generation);
	void flushAvatarLookups();

	twitch::TwitchBroker *m_broker;
	ImageCache *m_images;
	QNetworkAccessManager *m_net;
	QString m_channelId;
	int m_generation = 0;

	QHash<QString, BadgeInfo> m_badges; // "set/version"
	QHash<QString, ThirdPartyEmote> m_sevenTv;
	QHash<QString, ThirdPartyEmote> m_sevenTvGlobal;
	bool m_sevenTvEnabled = true;
	QString m_sevenTvStatus;

	QCache<QString, QString> m_avatars; // user id -> url
	QSet<QString> m_avatarWanted;
	QSet<QString> m_avatarMissing; // looked up, none or invalid; cleared above kMaxMissing
	QTimer m_avatarTimer;
	bool m_avatarBusy = false; // a lookup is in flight
};

} // namespace spindle::chat
