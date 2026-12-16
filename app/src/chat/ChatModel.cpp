// SPDX-License-Identifier: GPL-2.0-or-later
#include "chat/ChatModel.hpp"

#include <QColor>
#include <QCryptographicHash>

#include <algorithm>

namespace spindle::chat {

using events::BusEvent;
using events::Kind;

QString plainText(const QVector<twitch::ChatFragment> &fragments, const QString &fallback)
{
	if (fragments.isEmpty())
		return fallback;
	QString out;
	for (const twitch::ChatFragment &f : fragments)
		out += f.text;
	return out;
}

namespace {
// Twitch logins are letters, digits and underscores.
bool loginChar(QChar c)
{
	return c.isLetterOrNumber() || c == QLatin1Char('_');
}
} // namespace

bool mentionsLogin(const QString &text, const QString &login)
{
	if (login.isEmpty())
		return false;
	const QString needle = QLatin1Char('@') + login;
	for (qsizetype at = text.indexOf(needle, 0, Qt::CaseInsensitive); at >= 0;
	     at = text.indexOf(needle, at + 1, Qt::CaseInsensitive)) {
		const qsizetype end = at + needle.size();
		const bool startOk = at == 0 || !loginChar(text.at(at - 1));
		const bool endOk = end >= text.size() || !loginChar(text.at(end));
		if (startOk && endOk)
			return true;
	}
	return false;
}

QString readableNameColor(const QString &color, const QString &seed)
{
	QColor c(color);
	if (!c.isValid()) {
		// Twitch leaves the colour empty for users who never chose one: pick
		// a stable one from a small palette that reads well on graphite.
		static const char *palette[] = {"#C9B8FF", "#9FD4FF", "#FFC7A8", "#A8E6CF", "#F5B8D4",
						"#FFE29A", "#B8C7FF", "#9EE6E6", "#E0C3FC", "#FFD0A8"};
		const QByteArray h = QCryptographicHash::hash(seed.toUtf8(), QCryptographicHash::Md5);
		return QString::fromLatin1(palette[uchar(h.at(0)) % 10]);
	}
	// Lift dark colours so they stay legible on the dark background.
	float hue, sat, light, alpha;
	c.getHslF(&hue, &sat, &light, &alpha);
	if (light < 0.62f)
		light = 0.62f + (light * 0.2f);
	if (sat > 0.85f)
		sat = 0.85f;
	c.setHslF(hue < 0 ? 0 : hue, sat, std::min(light, 0.9f));
	return c.name(QColor::HexRgb);
}

ChatModel::ChatModel(QObject *parent) : QAbstractListModel(parent)
{
	qRegisterMetaType<const spindle::chat::ChatLine *>();
}

int ChatModel::rowCount(const QModelIndex &parent) const
{
	return parent.isValid() ? 0 : int(m_lines.size());
}

QVariant ChatModel::data(const QModelIndex &index, int role) const
{
	const ChatLine *line = lineAt(index.row());
	if (!line)
		return QVariant();
	switch (role) {
	case LineRole:
		return QVariant::fromValue(line);
	case Qt::DisplayRole:
	case Qt::AccessibleTextRole:
		if (line->type != ChatLine::Type::Message)
			return line->text;
		if (line->deleted)
			return QStringLiteral("%1: message deleted").arg(line->name);
		return QStringLiteral("%1%2: %3").arg(line->test ? QStringLiteral("Test, ") : QString(), line->name,
						      line->text);
	default:
		return QVariant();
	}
}

const ChatLine *ChatModel::lineAt(int row) const
{
	if (row < 0 || row >= m_lines.size())
		return nullptr;
	return &m_lines.at(row);
}

const ChatLine *ChatModel::findMessage(const QString &messageId) const
{
	if (messageId.isEmpty())
		return nullptr;
	for (int i = m_lines.size() - 1; i >= 0; --i)
		if (m_lines.at(i).messageId == messageId)
			return &m_lines.at(i);
	return nullptr;
}

void ChatModel::setCapacity(int lines)
{
	m_capacity = std::clamp(lines, kMinCapacity, kMaxCapacity);
	trim();
}

void ChatModel::setOwner(const QString &userId, const QString &login)
{
	m_ownerId = userId;
	m_ownerLogin = login.toLower();
}

void ChatModel::setPaused(bool paused)
{
	if (m_paused == paused)
		return;
	m_paused = paused;
	if (!paused && !m_pending.empty()) {
		const int first = m_lines.size();
		beginInsertRows(QModelIndex(), first, first + int(m_pending.size()) - 1);
		for (ChatLine &l : m_pending)
			m_lines.push_back(std::move(l));
		endInsertRows();
		m_pending.clear();
		trim();
		emit linesAppended();
	}
	emit pendingChanged(pendingCount());
}

void ChatModel::apply(const BusEvent &event)
{
	if (!event.isChat())
		return;
	const twitch::ActivityEvent &e = event.twitch;
	switch (event.kind) {
	case Kind::ChatMessage: {
		++m_received;
		ChatLine l;
		l.messageId = e.messageId;
		l.userId = e.userId;
		l.login = e.userLogin;
		l.name = e.userName.isEmpty() ? e.userLogin : e.userName;
		l.color = e.color;
		l.fragments = e.fragments;
		l.badges = e.badges;
		l.reply = e.reply;
		l.text = plainText(e.fragments, e.text);
		l.at = e.timestamp.isValid() ? e.timestamp.toLocalTime() : QDateTime::currentDateTime();
		l.role = twitch::roleOf(e, m_ownerId);
		l.action = e.action;
		l.test = event.isTest();
		l.sharedChat = e.sharedChat;
		for (const twitch::ChatFragment &f : e.fragments)
			if (f.kind == twitch::ChatFragment::Kind::Mention && !m_ownerLogin.isEmpty() &&
			    f.text.mid(1).compare(m_ownerLogin, Qt::CaseInsensitive) == 0)
				l.mentionsOwner = true;
		// "@vat" must not match "@vatari": the login has to end there.
		if (!l.mentionsOwner && mentionsLogin(l.text, m_ownerLogin))
			l.mentionsOwner = true;
		append(std::move(l));
		break;
	}
	case Kind::ChatNotice: {
		ChatLine l;
		l.type = ChatLine::Type::Notice;
		l.messageId = e.messageId;
		l.userId = e.userId;
		l.login = e.userLogin;
		l.name = e.userName.isEmpty() ? e.userLogin : e.userName;
		l.noticeType = e.noticeType;
		l.fragments = e.fragments;
		// detail carries Twitch's own system message ("X gifted 5 subs");
		// a resub's own message (fragments) follows it.
		const QString own = plainText(e.fragments, e.text);
		l.text = e.detail.isEmpty() ? own : (own.isEmpty() ? e.detail : e.detail + QStringLiteral(" · ") + own);
		l.at = e.timestamp.isValid() ? e.timestamp.toLocalTime() : QDateTime::currentDateTime();
		l.test = event.isTest();
		append(std::move(l));
		break;
	}
	case Kind::ChatMessageDeleted: {
		const QString id = e.messageId;
		markDeleted([&id](const ChatLine &l) { return l.messageId == id; });
		break;
	}
	case Kind::ChatUserCleared: {
		const QString uid = e.targetUserId;
		markDeleted([&uid](const ChatLine &l) { return !uid.isEmpty() && l.userId == uid; });
		const QString who = e.targetName.isEmpty() ? e.targetLogin : e.targetName;
		ChatLine l;
		l.type = ChatLine::Type::System;
		l.text = who.isEmpty()
				 ? QStringLiteral("A viewer's messages were removed by a moderator (timeout or ban).")
				 : QStringLiteral("Messages from %1 were removed by a moderator (timeout or ban).").arg(who);
		l.at = QDateTime::currentDateTime();
		l.test = event.isTest();
		append(std::move(l));
		break;
	}
	case Kind::ChatCleared: {
		markDeleted([](const ChatLine &l) { return l.type == ChatLine::Type::Message; });
		ChatLine l;
		l.type = ChatLine::Type::System;
		l.text = QStringLiteral("Chat was cleared by a moderator.");
		l.at = QDateTime::currentDateTime();
		l.test = event.isTest();
		append(std::move(l));
		break;
	}
	default:
		break;
	}
}

void ChatModel::addSystemLine(const QString &text)
{
	ChatLine l;
	l.type = ChatLine::Type::System;
	l.text = text.left(500);
	l.at = QDateTime::currentDateTime();
	append(std::move(l));
}

void ChatModel::clearView()
{
	beginResetModel();
	m_lines.clear();
	m_pending.clear();
	endResetModel();
	emit pendingChanged(0);
}

void ChatModel::append(ChatLine line)
{
	line.seq = m_nextSeq++;
	if (m_paused) {
		m_pending.push_back(std::move(line));
		while (int(m_pending.size()) > m_capacity) {
			m_pending.pop_front();
			++m_droppedPending;
		}
		emit pendingChanged(pendingCount());
		return;
	}
	const int row = m_lines.size();
	beginInsertRows(QModelIndex(), row, row);
	m_lines.push_back(std::move(line));
	endInsertRows();
	trim();
	emit linesAppended();
}

void ChatModel::trim()
{
	// Trim in steps so a busy chat does not shift the list on every line.
	const int slack = std::max(10, m_capacity / 20);
	if (m_lines.size() <= m_capacity + (m_paused ? 0 : slack))
		return;
	const int remove = m_lines.size() - m_capacity;
	beginRemoveRows(QModelIndex(), 0, remove - 1);
	m_lines.erase(m_lines.begin(), m_lines.begin() + remove);
	endRemoveRows();
}

void ChatModel::markDeleted(const std::function<bool(const ChatLine &)> &match)
{
	// One dataChanged per run of adjacent rows: clearing a full chat is a
	// single notification, not one per line.
	int runStart = -1;
	auto flush = [this, &runStart](int end) {
		if (runStart >= 0)
			emit dataChanged(index(runStart), index(end));
		runStart = -1;
	};
	for (int i = 0; i < m_lines.size(); ++i) {
		ChatLine &l = m_lines[i];
		if (l.type == ChatLine::Type::Message && !l.deleted && match(l)) {
			l.deleted = true;
			if (runStart < 0)
				runStart = i;
		} else if (runStart >= 0 && !(l.type != ChatLine::Type::Message || l.deleted)) {
			flush(i - 1);
		}
	}
	flush(int(m_lines.size()) - 1);
	for (ChatLine &l : m_pending)
		if (l.type == ChatLine::Type::Message && match(l))
			l.deleted = true;
}

// --- filter ------------------------------------------------------------------

ChatFilter::ChatFilter(QObject *parent) : QSortFilterProxyModel(parent) {}

void ChatFilter::setMode(Mode mode)
{
	if (m_mode == mode)
		return;
	beginFilterChange();
	m_mode = mode;
	endFilterChange(QSortFilterProxyModel::Direction::Rows);
}

void ChatFilter::setSearch(const QString &text)
{
	const QString t = text.trimmed().left(100);
	if (t == m_search)
		return;
	beginFilterChange();
	m_search = t;
	endFilterChange(QSortFilterProxyModel::Direction::Rows);
}

void ChatFilter::setViewer(const QString &login)
{
	const QString l = login.trimmed().toLower().left(64);
	if (l == m_viewer)
		return;
	beginFilterChange();
	m_viewer = l;
	endFilterChange(QSortFilterProxyModel::Direction::Rows);
}

bool ChatFilter::filterAcceptsRow(int row, const QModelIndex &parent) const
{
	auto *model = qobject_cast<ChatModel *>(sourceModel());
	if (!model || parent.isValid())
		return true;
	const ChatLine *l = model->lineAt(row);
	if (!l)
		return false;
	switch (m_mode) {
	case Mode::All:
		break;
	case Mode::Mentions:
		if (!l->mentionsOwner)
			return false;
		break;
	case Mode::Moderators:
		if (l->type != ChatLine::Type::Message || l->role < twitch::ChatRole::Vip)
			return false;
		break;
	case Mode::Subscribers:
		if (l->type != ChatLine::Type::Message || l->role < twitch::ChatRole::Subscriber)
			return false;
		break;
	case Mode::Notices:
		if (l->type == ChatLine::Type::Message)
			return false;
		break;
	case Mode::Test:
		if (!l->test)
			return false;
		break;
	}
	if (!m_viewer.isEmpty() && l->login.compare(m_viewer, Qt::CaseInsensitive) != 0)
		return false;
	if (m_search.isEmpty())
		return true;
	return l->text.contains(m_search, Qt::CaseInsensitive) || l->name.contains(m_search, Qt::CaseInsensitive) ||
	       l->login.contains(m_search, Qt::CaseInsensitive);
}

} // namespace spindle::chat
