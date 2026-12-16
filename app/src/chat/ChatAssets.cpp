// SPDX-License-Identifier: GPL-2.0-or-later
#include "chat/ChatAssets.hpp"

#include "BuildInfo.hpp"
#include "chat/ImageCache.hpp"
#include "core/Log.hpp"
#include "twitch/TwitchApi.hpp"
#include "twitch/TwitchBroker.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRegularExpression>
#include <QUrl>

namespace spindle::chat {

namespace {
ChatAssets *g_instance = nullptr;
constexpr int kMaxSevenTv = 3000;
constexpr int kMaxBadges = 2000;
constexpr qint64 kMaxJsonBytes = 4 * 1024 * 1024;
constexpr int kMaxMissing = 5000;

bool safeToken(const QString &s, int maxLen)
{
	static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9_:-]+$"));
	return !s.isEmpty() && s.size() <= maxLen && re.match(s).hasMatch();
}

bool safeEmoteName(const QString &s)
{
	if (s.isEmpty() || s.size() > 100)
		return false;
	for (const QChar c : s)
		if (c.isSpace() || c.category() == QChar::Other_Control || c.category() == QChar::Other_Format)
			return false;
	return true;
}
} // namespace

QString twitchEmoteUrl(const QString &emoteId, bool animated)
{
	if (!safeToken(emoteId, 80))
		return QString();
	return QStringLiteral("https://static-cdn.jtvnw.net/emoticons/v2/%1/%2/dark/2.0")
		.arg(emoteId, animated ? QStringLiteral("default") : QStringLiteral("static"));
}

ChatAssets::ChatAssets(twitch::TwitchBroker *broker, QObject *parent)
	: QObject(parent),
	  m_broker(broker),
	  m_images(new ImageCache(this)),
	  m_net(new QNetworkAccessManager(this))
{
	if (!g_instance)
		g_instance = this;
	m_net->setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
	m_avatars.setMaxCost(2000);
	m_avatarTimer.setInterval(600);
	m_avatarTimer.setSingleShot(true);
	connect(&m_avatarTimer, &QTimer::timeout, this, &ChatAssets::flushAvatarLookups);
	if (m_broker) {
		connect(m_broker, &twitch::TwitchBroker::identityChanged, this, [this]() { onSignedIn(); });
		connect(m_broker, &twitch::TwitchBroker::stateChanged, this, [this](twitch::ConnectionState s) {
			if (s == twitch::ConnectionState::SignedOut || s == twitch::ConnectionState::Expired ||
			    s == twitch::ConnectionState::NeedsClientId)
				clearAll();
			else if (s == twitch::ConnectionState::Connected)
				onSignedIn();
		});
	}
}

ChatAssets::~ChatAssets()
{
	if (g_instance == this)
		g_instance = nullptr;
}

ChatAssets *ChatAssets::instance()
{
	return g_instance;
}

BadgeInfo ChatAssets::badge(const QString &setId, const QString &version) const
{
	return m_badges.value(setId + QLatin1Char('/') + version);
}

const ThirdPartyEmote *ChatAssets::sevenTvEmote(const QString &word) const
{
	if (!m_sevenTvEnabled)
		return nullptr;
	auto it = m_sevenTv.constFind(word);
	if (it != m_sevenTv.constEnd())
		return &it.value();
	it = m_sevenTvGlobal.constFind(word);
	if (it != m_sevenTvGlobal.constEnd())
		return &it.value();
	return nullptr;
}

QString ChatAssets::avatarUrl(const QString &userId)
{
	if (!safeToken(userId, 40))
		return QString();
	if (QString *url = m_avatars.object(userId))
		return *url;
	if (m_avatarMissing.contains(userId) || !m_broker)
		return QString();
	if (m_avatarWanted.size() < 500)
		m_avatarWanted.insert(userId);
	if (!m_avatarTimer.isActive())
		m_avatarTimer.start();
	return QString();
}

void ChatAssets::setSevenTvEnabled(bool on)
{
	if (m_sevenTvEnabled == on)
		return;
	m_sevenTvEnabled = on;
	if (!on) {
		m_sevenTv.clear();
		m_sevenTvGlobal.clear();
		m_sevenTvStatus = QStringLiteral("7TV emotes are off.");
		emit assetsChanged();
	} else {
		fetchSevenTv();
	}
}

void ChatAssets::refresh()
{
	if (m_channelId.isEmpty())
		return;
	fetchBadges();
	fetchSevenTv();
}

void ChatAssets::addTestEmote(const ThirdPartyEmote &emote)
{
	m_sevenTvGlobal.insert(emote.name, emote);
	emit assetsChanged();
}

void ChatAssets::addTestBadge(const QString &setId, const QString &version, const BadgeInfo &info)
{
	m_badges.insert(setId + QLatin1Char('/') + version, info);
	emit assetsChanged();
}

void ChatAssets::addTestAvatar(const QString &userId, const QString &url)
{
	if (!safeToken(userId, 40) || !ImageCache::isAllowedUrl(QUrl(url)))
		return;
	m_avatarWanted.remove(userId);
	m_avatarMissing.remove(userId);
	m_avatars.insert(userId, new QString(url), 1);
	emit avatarReady(userId, url);
}

void ChatAssets::onSignedIn()
{
	if (!m_broker || m_broker->state() != twitch::ConnectionState::Connected)
		return;
	const QString id = m_broker->identity().id;
	if (id.isEmpty() || id == m_channelId)
		return;
	clearAll();
	m_channelId = id;
	refresh();
}

void ChatAssets::clearAll()
{
	++m_generation;
	m_channelId.clear();
	m_badges.clear();
	m_sevenTv.clear();
	m_sevenTvGlobal.clear();
	m_avatars.clear();
	m_avatarWanted.clear();
	m_avatarMissing.clear();
	m_avatarBusy = false;
	m_sevenTvStatus.clear();
	emit assetsChanged();
}

void ChatAssets::fetchBadges()
{
	if (!m_broker)
		return;
	const int generation = m_generation;
	QPointer<ChatAssets> self(this);
	auto take = [self, generation](const twitch::HelixResult &r) {
		if (!self || generation != self->m_generation || !r.ok)
			return;
		for (const QJsonValue &setV : r.data) {
			const QJsonObject set = setV.toObject();
			const QString setId = set.value(QStringLiteral("set_id")).toString();
			if (!safeToken(setId, 80))
				continue;
			for (const QJsonValue &verV : set.value(QStringLiteral("versions")).toArray()) {
				const QJsonObject ver = verV.toObject();
				const QString vid = ver.value(QStringLiteral("id")).toString();
				const QString url = ver.value(QStringLiteral("image_url_2x")).toString();
				if (!safeToken(vid, 80) || !ImageCache::isAllowedUrl(QUrl(url)) ||
				    self->m_badges.size() >= kMaxBadges)
					continue;
				// Channel badges (fetched second) replace global ones of the same set.
				self->m_badges.insert(setId + QLatin1Char('/') + vid,
						      {url, ver.value(QStringLiteral("title")).toString().left(80)});
			}
		}
		emit self->assetsChanged();
	};
	m_broker->api()->getChatBadges(QString(), [self, take, generation](const twitch::HelixResult &r) {
		take(r);
		if (self && generation == self->m_generation)
			self->m_broker->api()->getChatBadges(self->m_channelId, take);
	});
}

void ChatAssets::fetchSevenTv()
{
	if (!m_sevenTvEnabled || m_channelId.isEmpty())
		return;
	m_sevenTvStatus = QStringLiteral("Loading 7TV emotes…");
	fetchSevenTvUrl(QStringLiteral("https://7tv.io/v3/emote-sets/global"), true, m_generation);
	fetchSevenTvUrl(QStringLiteral("https://7tv.io/v3/users/twitch/%1").arg(m_channelId), false, m_generation);
}

void ChatAssets::fetchSevenTvUrl(const QString &url, bool global, int generation)
{
	QNetworkRequest req{QUrl(url)};
	req.setHeader(QNetworkRequest::UserAgentHeader,
		      QStringLiteral("SpindleStudio/%1").arg(QString::fromLatin1(build::kVersion)));
	req.setTransferTimeout(15000);
	QNetworkReply *reply = m_net->get(req);
	connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received, qint64) {
		if (received > kMaxJsonBytes)
			reply->abort();
	});
	connect(reply, &QNetworkReply::finished, this, [this, reply, global, generation]() {
		reply->deleteLater();
		if (generation != m_generation || !m_sevenTvEnabled)
			return;
		const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		if (reply->error() != QNetworkReply::NoError || status != 200) {
			if (!global)
				m_sevenTvStatus = status == 404 ? QStringLiteral("This channel has no 7TV emote set.")
								: QStringLiteral("7TV could not be reached.");
			emit assetsChanged();
			return;
		}
		const QJsonObject root = QJsonDocument::fromJson(reply->readAll()).object();
		const QJsonObject set = global ? root : root.value(QStringLiteral("emote_set")).toObject();
		QHash<QString, ThirdPartyEmote> &target = global ? m_sevenTvGlobal : m_sevenTv;
		target.clear();
		static const QRegularExpression idRe(QStringLiteral("^[A-Za-z0-9]{1,40}$"));
		for (const QJsonValue &v : set.value(QStringLiteral("emotes")).toArray()) {
			if (target.size() >= kMaxSevenTv)
				break;
			const QJsonObject e = v.toObject();
			const QJsonObject data = e.value(QStringLiteral("data")).toObject();
			ThirdPartyEmote em;
			em.id = e.value(QStringLiteral("id")).toString();
			em.name = e.value(QStringLiteral("name")).toString();
			em.animated = data.value(QStringLiteral("animated")).toBool();
			const QString host = data.value(QStringLiteral("host")).toObject().value(QStringLiteral("url")).toString();
			if (!idRe.match(em.id).hasMatch() || !safeEmoteName(em.name) ||
			    host != QStringLiteral("//cdn.7tv.app/emote/%1").arg(em.id))
				continue;
			em.url = QStringLiteral("https:%1/2x.webp").arg(host);
			target.insert(em.name, em);
		}
		if (!global)
			m_sevenTvStatus = QStringLiteral("%1 channel 7TV emotes loaded.").arg(m_sevenTv.size());
		log::info("[chat] 7TV %s set: %d emotes", global ? "global" : "channel", int(target.size()));
		emit assetsChanged();
	});
}

void ChatAssets::flushAvatarLookups()
{
	if (m_avatarBusy || !m_broker || m_broker->state() != twitch::ConnectionState::Connected ||
	    m_avatarWanted.isEmpty())
		return;
	QStringList batch;
	for (auto it = m_avatarWanted.begin(); it != m_avatarWanted.end() && batch.size() < 100;)
		batch << *it, it = m_avatarWanted.erase(it);
	const int generation = m_generation;
	QPointer<ChatAssets> self(this);
	m_avatarBusy = true;
	m_broker->api()->getUsers(batch, [self, batch, generation](const twitch::HelixResult &r) {
		if (!self || generation != self->m_generation)
			return;
		self->m_avatarBusy = false;
		QSet<QString> found;
		if (r.ok) {
			for (const QJsonValue &v : r.data) {
				const QJsonObject u = v.toObject();
				const QString id = u.value(QStringLiteral("id")).toString();
				const QString url = u.value(QStringLiteral("profile_image_url")).toString();
				if (!batch.contains(id) || !ImageCache::isAllowedUrl(QUrl(url)))
					continue;
				self->m_avatars.insert(id, new QString(url), 1);
				found.insert(id);
				emit self->avatarReady(id, url);
			}
		}
		if (self->m_avatarMissing.size() > kMaxMissing)
			self->m_avatarMissing.clear(); // worst case: a few ids are looked up again
		for (const QString &id : batch)
			if (!found.contains(id) && r.ok)
				self->m_avatarMissing.insert(id);
		if (!self->m_avatarWanted.isEmpty())
			self->m_avatarTimer.start();
	});
}

} // namespace spindle::chat
