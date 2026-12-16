// SPDX-License-Identifier: GPL-2.0-or-later
//
// The chat history Studio shows: a bounded, in-memory list of lines built
// from bus events (nothing is written to disk). Lines are plain data; the
// view paints them as text and images, never as HTML.
//
// Pausing: while the owner reads older lines, new lines wait in a bounded
// pending list instead of shifting what is on screen; deletions and clears
// still apply to both. Resuming appends the pending lines in order.
//
// Moderation display: a deleted message keeps its place as "Message deleted"
// (the original text is shown only when the owner turns that on); a timeout
// or ban marks the user's lines deleted and adds a notice; a cleared chat
// marks every line deleted.
#pragma once

#include "events/EventBus.hpp"
#include "twitch/TwitchEvents.hpp"

#include <QAbstractListModel>
#include <QDateTime>
#include <QSortFilterProxyModel>
#include <QString>
#include <QVector>

#include <deque>
#include <functional>

namespace spindle::chat {

struct ChatLine {
	quint64 seq = 0;
	enum class Type { Message, Notice, System };
	Type type = Type::Message;
	QString messageId;
	QString userId;
	QString login;
	QString name;
	QString color; // "#RRGGBB" or empty
	QVector<twitch::ChatFragment> fragments;
	QVector<twitch::ChatBadge> badges;
	twitch::ChatReply reply;
	QString text; // plain text of the whole line (search, copy)
	QDateTime at; // local time
	twitch::ChatRole role = twitch::ChatRole::Viewer;
	bool action = false;
	bool test = false;
	bool deleted = false;
	bool mentionsOwner = false;
	bool sharedChat = false;
	QString noticeType; // notices
};

class ChatModel final : public QAbstractListModel {
	Q_OBJECT

public:
	enum Roles { LineRole = Qt::UserRole + 1 };
	static constexpr int kDefaultCapacity = 1000;
	static constexpr int kMinCapacity = 100;
	static constexpr int kMaxCapacity = 5000;

	explicit ChatModel(QObject *parent = nullptr);

	int rowCount(const QModelIndex &parent = QModelIndex()) const override;
	QVariant data(const QModelIndex &index, int role) const override;
	const ChatLine *lineAt(int row) const;
	const ChatLine *findMessage(const QString &messageId) const;

	void setCapacity(int lines);
	int capacity() const { return m_capacity; }
	void setOwner(const QString &userId, const QString &login);

	void setPaused(bool paused);
	bool isPaused() const { return m_paused; }
	int pendingCount() const { return int(m_pending.size()); }

	// Applies a bus event (chat kinds only; others are ignored).
	void apply(const events::BusEvent &event);
	// Adds a local line (for example "Your message was sent"); never sent anywhere.
	void addSystemLine(const QString &text);
	// Empties the history shown in Studio (Twitch is not affected).
	void clearView();

	quint64 receivedCount() const { return m_received; }
	quint64 droppedWhilePaused() const { return m_droppedPending; }

signals:
	void pendingChanged(int count);
	void linesAppended();

private:
	void append(ChatLine line);
	void trim();
	void markDeleted(const std::function<bool(const ChatLine &)> &match);

	QVector<ChatLine> m_lines;
	std::deque<ChatLine> m_pending;
	int m_capacity = kDefaultCapacity;
	bool m_paused = false;
	quint64 m_nextSeq = 1;
	quint64 m_received = 0;
	quint64 m_droppedPending = 0;
	QString m_ownerId;
	QString m_ownerLogin;
};

// Search and quick filters for the chat view.
class ChatFilter final : public QSortFilterProxyModel {
	Q_OBJECT

public:
	enum class Mode { All, Mentions, Moderators, Subscribers, Notices, Test };
	explicit ChatFilter(QObject *parent = nullptr);
	void setMode(Mode mode);
	Mode mode() const { return m_mode; }
	void setSearch(const QString &text);
	QString search() const { return m_search; }
	// Only lines from one viewer (their login, any case); "" for everyone.
	void setViewer(const QString &login);
	QString viewer() const { return m_viewer; }
	bool isActive() const { return m_mode != Mode::All || !m_search.isEmpty() || !m_viewer.isEmpty(); }

protected:
	bool filterAcceptsRow(int row, const QModelIndex &parent) const override;

private:
	Mode m_mode = Mode::All;
	QString m_search;
	QString m_viewer;
};

// Plain text of a message from its fragments (or the given fallback).
QString plainText(const QVector<twitch::ChatFragment> &fragments, const QString &fallback);
// A readable colour for a name on the dark chat background.
QString readableNameColor(const QString &color, const QString &seed);
// True when text holds "@login" as a whole word ("@vat" does not match "@vatari").
bool mentionsLogin(const QString &text, const QString &login);

} // namespace spindle::chat

Q_DECLARE_METATYPE(const spindle::chat::ChatLine *)
