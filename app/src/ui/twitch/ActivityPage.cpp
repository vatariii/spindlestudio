// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/twitch/ActivityPage.hpp"

#include "alerts/AlertEngine.hpp"
#include "app/Studio.hpp"
#include "engine/BroadcastEngine.hpp"
#include "events/TestEvents.hpp"
#include "ui/twitch/ActivityFormat.hpp"

#include "twitch/TwitchBroker.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QAbstractListModel>
#include <QAction>
#include <QApplication>
#include <QButtonGroup>
#include <QClipboard>
#include <QDateTime>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSize>
#include <QSortFilterProxyModel>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTextLayout>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace spindle::ui {

using twitch::ActivityEvent;
using twitch::ConnectionState;
using twitch::EventSubState;

namespace activityfmt {

TypeInfo typeInfo(const QString &type)
{
	if (type == QLatin1String("channel.chat.message"))
		return {QStringLiteral("Chat"), QStringLiteral("chat")};
	if (type == QLatin1String("channel.follow"))
		return {QStringLiteral("Follow"), QStringLiteral("plus")};
	if (type == QLatin1String("channel.subscribe"))
		return {QStringLiteral("Subscription"), QStringLiteral("alerts")};
	if (type == QLatin1String("channel.subscription.message"))
		return {QStringLiteral("Resub"), QStringLiteral("alerts")};
	if (type == QLatin1String("channel.subscription.gift"))
		return {QStringLiteral("Gifted subs"), QStringLiteral("duplicate")};
	if (type == QLatin1String("channel.cheer"))
		return {QStringLiteral("Cheer"), QStringLiteral("insights")};
	if (type == QLatin1String("channel.raid"))
		return {QStringLiteral("Raid"), QStringLiteral("broadcast")};
	if (type == QLatin1String("channel.channel_points_custom_reward_redemption.add"))
		return {QStringLiteral("Channel points"), QStringLiteral("automation")};
	if (type == QLatin1String("stream.online"))
		return {QStringLiteral("Stream online"), QStringLiteral("live")};
	if (type == QLatin1String("stream.offline"))
		return {QStringLiteral("Stream offline"), QStringLiteral("stop")};
	return {QStringLiteral("Event"), QStringLiteral("info")};
}

static QString who(const ActivityEvent &e)
{
	if (!e.userName.isEmpty())
		return e.userName;
	return e.userLogin.isEmpty() ? QStringLiteral("Someone") : e.userLogin;
}

static QString withDetail(const QString &text, const QString &detail)
{
	return detail.isEmpty() ? text : QStringLiteral("%1 · %2").arg(text, detail);
}

static QString plural(int n)
{
	return n == 1 ? QString() : QStringLiteral("s");
}

// Every string below is built with one multi-argument arg() call, so text that
// came from Twitch (names, reward titles) is never scanned for %N markers.
QString summary(const ActivityEvent &e)
{
	const QString t = e.type;
	const QString n = QString::number(e.amount);
	if (t == QLatin1String("channel.chat.message"))
		return who(e);
	if (t == QLatin1String("channel.follow"))
		return QStringLiteral("%1 followed").arg(who(e));
	if (t == QLatin1String("channel.subscribe"))
		return withDetail(QStringLiteral("%1 subscribed").arg(who(e)), e.detail);
	if (t == QLatin1String("channel.subscription.message"))
		return withDetail(e.amount > 0 ? QStringLiteral("%1 resubscribed · %2 month%3").arg(who(e), n, plural(e.amount))
					       : QStringLiteral("%1 resubscribed").arg(who(e)),
				  e.detail);
	if (t == QLatin1String("channel.subscription.gift"))
		return withDetail(QStringLiteral("%1 gifted %2 sub%3").arg(who(e), n, plural(e.amount)), e.detail);
	if (t == QLatin1String("channel.cheer"))
		return QStringLiteral("%1 cheered %2 Bits").arg(who(e), n);
	if (t == QLatin1String("channel.raid"))
		return QStringLiteral("%1 raided with %2 viewer%3").arg(who(e), n, plural(e.amount));
	if (t == QLatin1String("channel.channel_points_custom_reward_redemption.add"))
		return e.amount > 0 ? QStringLiteral("%1 redeemed %2 · %3 points").arg(who(e), e.detail, n)
				    : QStringLiteral("%1 redeemed %2").arg(who(e), e.detail);
	if (t == QLatin1String("stream.online"))
		return QStringLiteral("The stream went live");
	if (t == QLatin1String("stream.offline"))
		return QStringLiteral("The stream went offline");
	return who(e);
}

QWidget *makeRow(const ActivityEvent &e, QWidget *parent)
{
	const TypeInfo info = typeInfo(e.type);
	const QString text = summary(e);

	auto *row = new QWidget(parent);
	auto *outer = new QVBoxLayout(row);
	outer->setContentsMargins(0, 0, 0, 0);
	outer->setSpacing(0);
	auto *body = new QHBoxLayout;
	body->setContentsMargins(4, 10, 4, 10);
	body->setSpacing(12);

	auto *ic = new QLabel(row);
	ic->setFixedSize(20, 20);
	ic->setPixmap(icon(info.icon, e.fake ? theme::peach : theme::lilac).pixmap(QSize(18, 18)));
	body->addWidget(ic, 0, Qt::AlignTop);

	auto *col = new QVBoxLayout;
	col->setSpacing(3);
	auto *top = new QHBoxLayout;
	top->setSpacing(8);
	top->addWidget(label(info.label, "PanelTitle", row), 0, Qt::AlignTop);
	if (e.fake) {
		auto *test = chip(QStringLiteral("TEST"), QStringLiteral("planned"), row);
		test->setToolTip(QStringLiteral("A test event added in Spindle Studio. It did not come from Twitch."));
		top->addWidget(test, 0, Qt::AlignTop);
	}
	auto *what = label(text, "Value", row);
	what->setTextFormat(Qt::PlainText);
	what->setWordWrap(true);
	top->addWidget(what, 1);
	const QDateTime when = e.timestamp.isValid() ? e.timestamp.toLocalTime() : QDateTime::currentDateTime();
	auto *stamp = label(when.toString(QStringLiteral("HH:mm:ss")), "Hint", row);
	stamp->setToolTip(when.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
	top->addWidget(stamp, 0, Qt::AlignTop);
	col->addLayout(top);
	if (!e.text.isEmpty()) {
		auto *message = label(e.text, "Muted", row);
		message->setTextFormat(Qt::PlainText); // chat is never rendered as rich text
		message->setWordWrap(true);
		message->setTextInteractionFlags(Qt::TextSelectableByMouse);
		col->addWidget(message);
	}
	body->addLayout(col, 1);
	outer->addLayout(body);
	outer->addWidget(divider(row));

	QString accessible = QStringLiteral("%1: %2").arg(info.label, text);
	if (!e.text.isEmpty())
		accessible += QStringLiteral(". ") + e.text;
	if (e.fake)
		accessible.prepend(QStringLiteral("Test event. "));
	row->setAccessibleName(accessible);
	return row;
}

QString eventSubChipText(EventSubState s)
{
	switch (s) {
	case EventSubState::Disconnected:
		return QStringLiteral("Events off");
	case EventSubState::Connecting:
		return QStringLiteral("Connecting…");
	case EventSubState::Subscribing:
		return QStringLiteral("Subscribing…");
	case EventSubState::Live:
		return QStringLiteral("Live events");
	case EventSubState::Reconnecting:
		return QStringLiteral("Reconnecting…");
	case EventSubState::Failed:
		return QStringLiteral("Events unavailable");
	}
	return QString();
}

QString eventSubChipTone(EventSubState s)
{
	switch (s) {
	case EventSubState::Live:
		return QStringLiteral("live");
	case EventSubState::Connecting:
	case EventSubState::Subscribing:
		return QStringLiteral("accent");
	case EventSubState::Reconnecting:
		return QStringLiteral("warn");
	case EventSubState::Failed:
		return QStringLiteral("error");
	case EventSubState::Disconnected:
		break;
	}
	return QString();
}

} // namespace activityfmt

using namespace activityfmt;

// --- list model -------------------------------------------------------------------------------------

namespace {

QString categoryOf(const QString &type)
{
	if (type == QLatin1String("channel.follow"))
		return QStringLiteral("follows");
	if (type == QLatin1String("channel.subscribe") || type == QLatin1String("channel.subscription.message") ||
	    type == QLatin1String("channel.subscription.gift"))
		return QStringLiteral("subs");
	if (type == QLatin1String("channel.cheer"))
		return QStringLiteral("bits");
	if (type == QLatin1String("channel.raid"))
		return QStringLiteral("raids");
	if (type == QLatin1String("channel.channel_points_custom_reward_redemption.add"))
		return QStringLiteral("redemptions");
	return QStringLiteral("other");
}

// The Studio alert an event plays; "" when it has none (redemptions, stream state).
QString alertKindFor(const QString &type)
{
	if (type == QLatin1String("channel.follow"))
		return QStringLiteral("follow");
	if (type == QLatin1String("channel.subscribe"))
		return QStringLiteral("sub");
	if (type == QLatin1String("channel.subscription.message"))
		return QStringLiteral("resub");
	if (type == QLatin1String("channel.subscription.gift"))
		return QStringLiteral("gift");
	if (type == QLatin1String("channel.cheer"))
		return QStringLiteral("bits");
	if (type == QLatin1String("channel.raid"))
		return QStringLiteral("raid");
	return QString();
}

struct Category {
	const char *key;
	const char *label;
	const char *noun;
};
const Category kCategories[] = {{"all", "All", "events"},        {"follows", "Follows", "follows"},
				{"subs", "Subs", "subscriptions"}, {"bits", "Bits", "cheers"},
				{"raids", "Raids", "raids"},       {"redemptions", "Redemptions", "redemptions"}};

// Text from Twitch on one line: line breaks and tabs become spaces.
QString oneLine(QString s)
{
	for (QChar &c : s)
		if (c == QLatin1Char('\n') || c == QLatin1Char('\r') || c == QLatin1Char('\t') || c == QChar::LineSeparator ||
		    c == QChar::ParagraphSeparator)
			c = QLatin1Char(' ');
	return s;
}

QString pluralWord(int n, const QString &one, const QString &many)
{
	return n == 1 ? one : many;
}

constexpr int kPadX = 12;
constexpr int kPadY = 10;
constexpr int kIcon = 30;
constexpr int kGap = 12;
constexpr int kSummaryLines = 3;
constexpr int kMessageLines = 4;

// Lines of text wrapped to a width; the last allowed line takes the rest, elided.
QStringList wrapLines(const QString &text, const QFont &font, int width, int maxLines)
{
	QStringList out;
	if (text.isEmpty() || width <= 0)
		return out;
	QTextLayout layout(text, font);
	QTextOption option;
	option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
	layout.setTextOption(option);
	layout.beginLayout();
	for (;;) {
		QTextLine line = layout.createLine();
		if (!line.isValid())
			break;
		line.setLineWidth(width);
		if (out.size() == maxLines - 1) {
			out << QFontMetrics(font).elidedText(text.mid(line.textStart()).trimmed(), Qt::ElideRight, width);
			break;
		}
		out << text.mid(line.textStart(), line.textLength()).trimmed();
	}
	layout.endLayout();
	return out;
}

} // namespace

// One listed event with what the list draws and searches, worked out once.
struct ActivityRow {
	ActivityEvent event;
	QString category;
	QString typeLabel;
	QString iconName;
	QString summary;  // one line of plain text
	QString message;  // one line of plain text
	QString time;     // HH:mm:ss, local
	QString when;     // full local date and time
	QString haystack; // lower case: what search looks in
	QString accessible;
};

namespace {

ActivityRow makeActivityRow(const ActivityEvent &e)
{
	ActivityRow r;
	r.event = e;
	r.category = categoryOf(e.type);
	const TypeInfo info = typeInfo(e.type);
	r.typeLabel = info.label;
	r.iconName = info.icon;
	r.summary = oneLine(summary(e));
	r.message = oneLine(e.text).trimmed();
	const QDateTime local = e.timestamp.isValid() ? e.timestamp.toLocalTime() : QDateTime::currentDateTime();
	r.time = local.toString(QStringLiteral("HH:mm:ss"));
	r.when = local.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
	r.haystack = QStringList{e.userName, e.userLogin, e.detail, r.message, r.summary, info.label}
			     .join(QLatin1Char('\n'))
			     .toLower();
	r.accessible = QStringLiteral("%1%2: %3.%4 %5")
			       .arg(e.fake ? QStringLiteral("Test event. ") : QString(), info.label, r.summary,
				    r.message.isEmpty() ? QString() : QStringLiteral(" ") + r.message, r.time);
	return r;
}

} // namespace

class ActivityModel final : public QAbstractListModel {
public:
	using QAbstractListModel::QAbstractListModel;

	int rowCount(const QModelIndex &parent = QModelIndex()) const override
	{
		return parent.isValid() ? 0 : int(m_rows.size());
	}
	QVariant data(const QModelIndex &index, int role) const override
	{
		const ActivityRow *r = index.isValid() ? rowAt(index.row()) : nullptr;
		if (!r)
			return {};
		switch (role) {
		case Qt::DisplayRole:
			return r->summary;
		case Qt::AccessibleTextRole:
			return r->accessible;
		case Qt::ToolTipRole:
			return r->event.fake ? QStringLiteral("%1\nTest event made in Spindle Studio. It did not come from Twitch.")
						       .arg(r->when)
					     : r->when;
		default:
			return {};
		}
	}
	const ActivityRow *rowAt(int row) const { return row >= 0 && row < m_rows.size() ? &m_rows.at(row) : nullptr; }
	void prepend(const ActivityEvent &e, int capacity)
	{
		beginInsertRows(QModelIndex(), 0, 0);
		m_rows.prepend(makeActivityRow(e));
		++m_counts[m_rows.first().category];
		endInsertRows();
		while (m_rows.size() > capacity) {
			const int last = int(m_rows.size()) - 1;
			beginRemoveRows(QModelIndex(), last, last);
			--m_counts[m_rows.last().category];
			m_rows.removeLast();
			endRemoveRows();
		}
	}
	void reset(const QList<ActivityEvent> &oldestFirst, int capacity)
	{
		beginResetModel();
		m_rows.clear();
		m_counts.clear();
		for (auto it = oldestFirst.crbegin(); it != oldestFirst.crend() && m_rows.size() < capacity; ++it) {
			if (!twitch::listedInActivity(*it))
				continue;
			m_rows.append(makeActivityRow(*it));
			++m_counts[m_rows.last().category];
		}
		endResetModel();
	}
	int count(const QString &category) const
	{
		return category == QLatin1String("all") ? int(m_rows.size()) : m_counts.value(category);
	}

private:
	QList<ActivityRow> m_rows; // newest first
	QHash<QString, int> m_counts;
};

class ActivityFilter final : public QSortFilterProxyModel {
public:
	using QSortFilterProxyModel::QSortFilterProxyModel;

	void setCategory(const QString &category)
	{
		if (category == m_category)
			return;
		beginFilterChange();
		m_category = category;
		endFilterChange(QSortFilterProxyModel::Direction::Rows);
	}
	QString category() const { return m_category; }
	// Every word has to appear (names, login, reward or tier, message).
	void setSearch(const QString &text)
	{
		const QStringList words = text.left(100).simplified().toLower().split(QLatin1Char(' '), Qt::SkipEmptyParts);
		if (words == m_words)
			return;
		beginFilterChange();
		m_words = words;
		endFilterChange(QSortFilterProxyModel::Direction::Rows);
	}
	bool searching() const { return !m_words.isEmpty(); }
	const ActivityRow *rowFor(const QModelIndex &proxyIndex) const
	{
		const auto *model = static_cast<const ActivityModel *>(sourceModel());
		return model && proxyIndex.isValid() ? model->rowAt(mapToSource(proxyIndex).row()) : nullptr;
	}

protected:
	bool filterAcceptsRow(int row, const QModelIndex &parent) const override
	{
		const auto *model = static_cast<const ActivityModel *>(sourceModel());
		const ActivityRow *r = model && !parent.isValid() ? model->rowAt(row) : nullptr;
		if (!r)
			return false;
		if (m_category != QLatin1String("all") && r->category != m_category)
			return false;
		for (const QString &w : m_words)
			if (!r->haystack.contains(w))
				return false;
		return true;
	}

private:
	QString m_category = QStringLiteral("all");
	QStringList m_words;
};

namespace {

// One row: an icon tile, then the type, a TEST chip and the time on the first
// line, what happened below it (wrapped) and the message (up to four lines).
class ActivityDelegate final : public QStyledItemDelegate {
public:
	ActivityDelegate(QListView *view, ActivityFilter *filter) : QStyledItemDelegate(view), m_view(view), m_filter(filter)
	{
	}

	QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
	{
		const ActivityRow *r = m_filter->rowFor(index);
		if (!r)
			return QSize();
		const int width = std::max(240, m_view->viewport()->width());
		return QSize(width, geometry(*r, option.font, width).height);
	}

	void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
	{
		const ActivityRow *r = m_filter->rowFor(index);
		if (!r)
			return;
		const QRect rect = option.rect;
		const Geometry g = geometry(*r, option.font, rect.width());
		const bool selected = option.state & QStyle::State_Selected;
		const bool hover = option.state & QStyle::State_MouseOver;
		const bool fake = r->event.fake;
		p->save();
		p->setRenderHint(QPainter::Antialiasing);
		const QRectF tile = QRectF(rect).adjusted(2.0, 2.0, -2.0, -2.0);
		if (selected || hover) {
			p->setPen(Qt::NoPen);
			p->setBrush(selected ? theme::bg3 : theme::bg2);
			p->drawRoundedRect(tile, 8.0, 8.0);
		} else {
			p->setPen(QPen(theme::line, 1.0));
			p->drawLine(QPointF(rect.left() + kPadX, rect.bottom() + 0.5),
				    QPointF(rect.right() - kPadX, rect.bottom() + 0.5));
		}
		// A bar on the left: lilac for the selected event, peach for a TEST one.
		if (selected || fake) {
			p->setPen(Qt::NoPen);
			p->setBrush(selected ? theme::lilac : theme::peach);
			p->drawRoundedRect(QRectF(tile.left() + 2.0, tile.top() + 10.0, 3.0, tile.height() - 20.0), 1.5, 1.5);
		}
		if (selected && (option.state & QStyle::State_HasFocus)) {
			p->setPen(QPen(theme::lilac, 1.0));
			p->setBrush(Qt::NoBrush);
			p->drawRoundedRect(tile.adjusted(0.5, 0.5, -0.5, -0.5), 8.0, 8.0);
		}

		const QRectF iconTile(rect.left() + kPadX, rect.top() + kPadY, kIcon, kIcon);
		p->setPen(Qt::NoPen);
		p->setBrush(fake ? QColor(0x22, 0x1D, 0x19) : (selected ? theme::bg4 : theme::bg3));
		p->drawRoundedRect(iconTile, 8.0, 8.0);
		icon(r->iconName, fake ? theme::peach : theme::lilac).paint(p, iconTile.adjusted(6, 6, -6, -6).toRect());

		// First line: type, TEST and time.
		const int x = rect.left() + kPadX + kIcon + kGap;
		const int right = rect.right() - kPadX;
		int y = rect.top() + kPadY;
		const QFont small = smallFont(option.font);
		const QFontMetrics sm(small);
		p->setFont(small);
		const int timeWidth = sm.horizontalAdvance(r->time);
		p->setPen(theme::text2);
		p->drawText(QRect(right - timeWidth, y, timeWidth, g.line1), Qt::AlignRight | Qt::AlignVCenter, r->time);
		const int labelRight = right - timeWidth - 10;
		int lx = x;
		if (fake) {
			QFont chipFont = small;
			chipFont.setWeight(QFont::DemiBold);
			const QFontMetrics cm(chipFont);
			const QString t = QStringLiteral("TEST");
			const QRectF chipRect(lx, y + (g.line1 - cm.height() - 2) / 2.0, cm.horizontalAdvance(t) + 12,
					      cm.height() + 2);
			p->setPen(QPen(QColor(0x4D, 0x41, 0x36), 1.0));
			p->setBrush(QColor(0x22, 0x1D, 0x19));
			p->drawRoundedRect(chipRect, chipRect.height() / 2.0, chipRect.height() / 2.0);
			p->setFont(chipFont);
			p->setPen(theme::peach);
			p->drawText(chipRect, Qt::AlignCenter, t);
			p->setFont(small);
			lx = int(chipRect.right()) + 8;
		}
		p->setPen(theme::text1);
		const int labelWidth = std::max(0, labelRight - lx);
		p->drawText(QRect(lx, y, labelWidth, g.line1), Qt::AlignLeft | Qt::AlignVCenter,
			    sm.elidedText(r->typeLabel, Qt::ElideRight, labelWidth));
		y += g.line1 + 3;

		// What happened.
		const QFont strong = strongFont(option.font);
		const QFontMetrics stm(strong);
		p->setFont(strong);
		p->setPen(theme::text0);
		for (const QString &line : g.summary) {
			p->drawText(QRect(x, y, right - x, stm.height()), Qt::AlignLeft | Qt::AlignVCenter, line);
			y += stm.lineSpacing();
		}
		// The message.
		if (!g.message.isEmpty()) {
			y += 3;
			const QFontMetrics fm(option.font);
			p->setFont(option.font);
			p->setPen(theme::text1);
			for (const QString &line : g.message) {
				p->drawText(QRect(x, y, right - x, fm.height()), Qt::AlignLeft | Qt::AlignVCenter, line);
				y += fm.lineSpacing();
			}
		}
		p->restore();
	}

private:
	struct Geometry {
		int line1 = 0;
		QStringList summary;
		QStringList message;
		int height = 0;
	};

	static QFont smallFont(const QFont &base)
	{
		QFont f = base;
		f.setPointSizeF(base.pointSizeF() > 0 ? base.pointSizeF() * 0.9 : 9.0);
		return f;
	}
	static QFont strongFont(const QFont &base)
	{
		QFont f = base;
		f.setWeight(QFont::DemiBold);
		return f;
	}

	static Geometry geometry(const ActivityRow &r, const QFont &font, int width)
	{
		Geometry g;
		const QFontMetrics sm(smallFont(font));
		const QFont strong = strongFont(font);
		const QFontMetrics stm(strong);
		const QFontMetrics fm(font);
		g.line1 = std::max(sm.height() + 4, 18);
		const int textWidth = std::max(80, width - 2 * kPadX - kIcon - kGap);
		g.summary = wrapLines(r.summary, strong, textWidth, kSummaryLines);
		g.message = wrapLines(r.message, font, textWidth, kMessageLines);
		int h = kPadY + g.line1 + 3 + int(g.summary.size()) * stm.lineSpacing();
		if (!g.message.isEmpty())
			h += 3 + int(g.message.size()) * fm.lineSpacing();
		g.height = std::max(h, kPadY + kIcon) + kPadY;
		return g;
	}

	QListView *m_view;
	ActivityFilter *m_filter;
};

QLabel *detailValue(QWidget *parent)
{
	auto *l = label(QString(), "Value", parent);
	l->setTextFormat(Qt::PlainText); // names and messages from Twitch are never rich text
	l->setWordWrap(true);
	l->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
	return l;
}

QLabel *detailLabel(const QString &text, QWidget *parent)
{
	return label(text, "Muted", parent);
}

} // namespace

// --- page -------------------------------------------------------------------------------------------

ActivityPage::ActivityPage(twitch::TwitchBroker *broker, QWidget *parent) : QWidget(parent), m_broker(broker)
{
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(28, 24, 28, 24);
	lay->setSpacing(14);

	auto *titleRow = new QHBoxLayout;
	titleRow->setSpacing(10);
	titleRow->addWidget(label(QStringLiteral("Activity"), "PageTitle", this));
	m_accountChip = chip(QString(), QString(), this);
	m_eventSubChip = chip(QString(), QString(), this);
	titleRow->addWidget(m_accountChip);
	titleRow->addWidget(m_eventSubChip);
	titleRow->addStretch(1);
	m_clearButton = button(QStringLiteral("Clear list"), QStringLiteral("ghost"), this);
	m_clearButton->setToolTip(QStringLiteral("Removes the events from this list. Nothing is deleted on Twitch."));
	m_testButton = button(QStringLiteral("Send test event"), QString(), this);
	m_testButton->setAccessibleName(QStringLiteral("Send test event"));
	m_testButton->setToolTip(QStringLiteral("Adds a fake event marked TEST to this list. Nothing is sent to or "
						"received from Twitch."));
	auto *menu = new QMenu(m_testButton);
	const struct {
		const char *key;
		const char *text;
	} kinds[] = {{"follow", "Test follow"},
		     {"sub", "Test subscription"},
		     {"resub", "Test resubscription"},
		     {"gift", "Test gifted subs"},
		     {"cheer", "Test cheer"},
		     {"raid", "Test raid"},
		     {"redemption", "Test channel points redemption"}};
	for (const auto &k : kinds) {
		QAction *action = menu->addAction(QString::fromLatin1(k.text));
		const QString key = QString::fromLatin1(k.key);
		connect(action, &QAction::triggered, this, [this, key]() { sendTestEvent(key); });
	}
	m_testButton->setMenu(menu);
	titleRow->addWidget(m_clearButton);
	titleRow->addWidget(m_testButton);
	lay->addLayout(titleRow);

	auto *intro = label(QStringLiteral("Channel activity from Twitch, newest first. It is kept in memory for this "
					   "session only (the last 200 events); nothing is saved to disk."),
			    "Muted", this);
	intro->setWordWrap(true);
	lay->addWidget(intro);

	m_model = new ActivityModel(this);
	m_filter = new ActivityFilter(this);
	m_filter->setSourceModel(m_model);

	m_body = new QWidget(this);
	auto *bodyLay = new QVBoxLayout(m_body);
	bodyLay->setContentsMargins(0, 0, 0, 0);
	bodyLay->setSpacing(12);

	// Filters and search.
	auto *filterRow = new QHBoxLayout;
	filterRow->setSpacing(6);
	m_categories = new QButtonGroup(this);
	m_categories->setExclusive(true);
	for (const Category &c : kCategories) {
		auto *b = new QPushButton(QString::fromLatin1(c.label), m_body);
		b->setProperty("toggle", true);
		b->setProperty("category", QString::fromLatin1(c.key));
		b->setCheckable(true);
		b->setFocusPolicy(Qt::StrongFocus);
		holdCheckedWidth(b);
		m_categories->addButton(b);
		filterRow->addWidget(b);
		if (qstrcmp(c.key, "all") == 0)
			b->setChecked(true);
	}
	connect(m_categories, &QButtonGroup::buttonClicked, this,
		[this](QAbstractButton *b) { setCategory(b->property("category").toString()); });
	filterRow->addSpacing(8);
	m_search = new QLineEdit(m_body);
	m_search->setPlaceholderText(QStringLiteral("Search activity"));
	m_search->setToolTip(QStringLiteral("Searches names, rewards, tiers and messages. Every word has to match."));
	m_search->setAccessibleName(QStringLiteral("Search activity"));
	m_search->setClearButtonEnabled(true);
	m_search->setMaxLength(100);
	m_search->setMinimumWidth(180);
	m_search->setMaximumWidth(320);
	m_search->addAction(icon(QStringLiteral("search")), QLineEdit::LeadingPosition);
	auto *searchTimer = new QTimer(this);
	searchTimer->setSingleShot(true);
	searchTimer->setInterval(120);
	connect(m_search, &QLineEdit::textChanged, searchTimer, qOverload<>(&QTimer::start));
	connect(searchTimer, &QTimer::timeout, this, [this]() {
		m_filter->setSearch(m_search->text());
		refreshEmptyState();
	});
	filterRow->addStretch(1);
	filterRow->addWidget(m_search, 1);
	bodyLay->addLayout(filterRow);

	auto *split = new QHBoxLayout;
	split->setSpacing(14);

	// The list.
	auto *card = panel(m_body, "Card");
	auto *cardLay = new QVBoxLayout(card);
	cardLay->setContentsMargins(6, 6, 6, 6);
	cardLay->setSpacing(0);
	m_listStack = new QStackedWidget(card);
	m_list = new QListView(m_listStack);
	m_list->setObjectName(QStringLiteral("ActivityList"));
	m_list->setAccessibleName(QStringLiteral("Channel activity"));
	m_list->setModel(m_filter);
	m_list->setItemDelegate(new ActivityDelegate(m_list, m_filter));
	m_list->setSelectionMode(QAbstractItemView::SingleSelection);
	m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
	m_list->verticalScrollBar()->setSingleStep(24);
	m_list->setResizeMode(QListView::Adjust);
	m_list->setUniformItemSizes(false);
	m_list->setMouseTracking(true);
	m_list->setFrameShape(QFrame::NoFrame);
	m_list->setStyleSheet(
		QStringLiteral("QListView#ActivityList { background: transparent; border: none; outline: 0; }"));
	m_list->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(m_list, &QListView::customContextMenuRequested, this, &ActivityPage::showRowMenu);
	m_listStack->addWidget(m_list);
	m_noMatch = new QWidget(m_listStack);
	{
		auto *v = new QVBoxLayout(m_noMatch);
		v->setContentsMargins(12, 18, 12, 18);
		v->setSpacing(10);
		m_noMatchText = label(QString(), "Muted", m_noMatch);
		m_noMatchText->setTextFormat(Qt::PlainText);
		m_noMatchText->setWordWrap(true);
		v->addWidget(m_noMatchText);
		auto *showAll = button(QStringLiteral("Show all events"), QString(), m_noMatch);
		connect(showAll, &QPushButton::clicked, this, [this]() {
			setSearchText(QString());
			setCategory(QStringLiteral("all"));
		});
		v->addWidget(showAll, 0, Qt::AlignLeft);
		v->addStretch(1);
	}
	m_listStack->addWidget(m_noMatch);
	cardLay->addWidget(m_listStack, 1);
	split->addWidget(card, 1);

	// Details of the selected event.
	auto *details = panel(m_body, "Card");
	details->setFixedWidth(330);
	auto *detailsLay = new QVBoxLayout(details);
	// 1 px in from the edge: the card's border and rounded corners stay visible.
	detailsLay->setContentsMargins(1, 6, 1, 6);
	m_detailsStack = new QStackedWidget(details);
	{
		auto *none = new QWidget(m_detailsStack);
		auto *v = new QVBoxLayout(none);
		v->setContentsMargins(17, 12, 17, 12);
		auto *hint = label(QStringLiteral("Select an event to see its details, replay its alert or show the "
						  "viewer's messages in Chat."),
				   "Hint", none);
		hint->setWordWrap(true);
		v->addWidget(hint);
		v->addStretch(1);
		m_detailsStack->addWidget(none);
	}
	m_detailsScroll = new QScrollArea(m_detailsStack);
	m_detailsScroll->setObjectName(QStringLiteral("ActivityDetailsScroll"));
	m_detailsScroll->setWidgetResizable(true);
	m_detailsScroll->setFrameShape(QFrame::NoFrame);
	m_detailsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_detailsScroll->setStyleSheet(QStringLiteral("QScrollArea#ActivityDetailsScroll, QWidget#ActivityDetails "
						      "{ background: transparent; }"));
	m_detailsScroll->viewport()->setAutoFillBackground(false);
	auto *content = new QWidget(m_detailsScroll);
	content->setObjectName(QStringLiteral("ActivityDetails"));
	auto *dv = new QVBoxLayout(content);
	dv->setContentsMargins(17, 10, 17, 10);
	dv->setSpacing(10);
	auto *typeRow = new QHBoxLayout;
	typeRow->setSpacing(8);
	m_detailIcon = new QLabel(content);
	m_detailIcon->setFixedSize(20, 20);
	typeRow->addWidget(m_detailIcon);
	m_detailType = label(QString(), "SectionTitle", content);
	typeRow->addWidget(m_detailType);
	m_detailTest = chip(QStringLiteral("TEST"), QStringLiteral("planned"), content);
	m_detailTest->setToolTip(QStringLiteral("A test event made in Spindle Studio. It did not come from Twitch."));
	typeRow->addWidget(m_detailTest);
	typeRow->addStretch(1);
	dv->addLayout(typeRow);
	m_detailSummary = detailValue(content);
	dv->addWidget(m_detailSummary);
	m_detailForm = new QFormLayout;
	m_detailForm->setHorizontalSpacing(12);
	m_detailForm->setVerticalSpacing(8);
	m_detailForm->setRowWrapPolicy(QFormLayout::DontWrapRows);
	m_detailForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	m_detailForm->setLabelAlignment(Qt::AlignLeft | Qt::AlignTop);
	m_detailViewer = detailValue(content);
	m_detailWhen = detailValue(content);
	m_detailAmount = detailValue(content);
	m_detailExtraLabel = detailLabel(QStringLiteral("Detail"), content);
	m_detailExtra = detailValue(content);
	m_detailMessageLabel = detailLabel(QStringLiteral("Message"), content);
	m_detailMessage = detailValue(content);
	m_detailSource = detailValue(content);
	m_detailForm->addRow(detailLabel(QStringLiteral("Viewer"), content), m_detailViewer);
	m_detailForm->addRow(detailLabel(QStringLiteral("When"), content), m_detailWhen);
	m_detailForm->addRow(detailLabel(QStringLiteral("Amount"), content), m_detailAmount);
	m_detailForm->addRow(m_detailExtraLabel, m_detailExtra);
	m_detailForm->addRow(m_detailMessageLabel, m_detailMessage);
	m_detailForm->addRow(detailLabel(QStringLiteral("Source"), content), m_detailSource);
	dv->addLayout(m_detailForm);
	dv->addSpacing(2);
	dv->addWidget(divider(content));
	dv->addSpacing(2);
	m_replay = button(QStringLiteral("Replay alert"), QString(), content);
	m_replay->setIcon(icon(QStringLiteral("play")));
	m_replay->setToolTip(QStringLiteral("Plays this event's alert again in Studio's alert scene. Nothing is sent to "
					    "Twitch."));
	connect(m_replay, &QPushButton::clicked, this, &ActivityPage::replaySelected);
	dv->addWidget(m_replay, 0, Qt::AlignLeft);
	m_replayWhy = label(QString(), "Hint", content);
	m_replayWhy->setWordWrap(true);
	m_replayWhy->setTextFormat(Qt::PlainText);
	dv->addWidget(m_replayWhy);
	m_showInChat = button(QStringLiteral("Show in Chat"), QString(), content);
	m_showInChat->setIcon(icon(QStringLiteral("chat")));
	m_showInChat->setToolTip(QStringLiteral("Opens Chat showing only this viewer's messages."));
	connect(m_showInChat, &QPushButton::clicked, this, &ActivityPage::showSelectedInChat);
	dv->addSpacing(4);
	dv->addWidget(m_showInChat, 0, Qt::AlignLeft);
	m_chatWhy = label(QString(), "Hint", content);
	m_chatWhy->setWordWrap(true);
	m_chatWhy->setTextFormat(Qt::PlainText);
	dv->addWidget(m_chatWhy);
	m_actionNote = label(QStringLiteral("Both stay in Spindle Studio. A replay shows on stream only while the alert "
					    "scene is on program; nothing is sent to Twitch."),
			     "Hint", content);
	m_actionNote->setWordWrap(true);
	dv->addSpacing(4);
	dv->addWidget(m_actionNote);
	dv->addStretch(1);
	m_detailsScroll->setWidget(content);
	m_detailsStack->addWidget(m_detailsScroll);
	detailsLay->addWidget(m_detailsStack);
	split->addWidget(details);
	bodyLay->addLayout(split, 1);
	lay->addWidget(m_body, 1);

	// Nothing listed yet.
	m_empty = panel(this, "Card");
	{
		auto *v = new QVBoxLayout(m_empty);
		v->setContentsMargins(20, 18, 20, 18);
		v->setSpacing(10);
		v->addWidget(label(QStringLiteral("No activity yet"), "SectionTitle", m_empty));
		m_emptyText = label(QString(), "Muted", m_empty);
		m_emptyText->setTextFormat(Qt::PlainText);
		m_emptyText->setWordWrap(true);
		v->addWidget(m_emptyText);
		m_openConnections = button(QStringLiteral("Open Settings › Connections"), QStringLiteral("primary"), m_empty);
		v->addWidget(m_openConnections, 0, Qt::AlignLeft);
		auto *testHint = label(QStringLiteral("Send test event shows how events look. Test events are marked TEST "
						      "and never come from Twitch."),
				       "Hint", m_empty);
		testHint->setWordWrap(true);
		v->addWidget(testHint);
		v->addStretch(1);
	}
	lay->addWidget(m_empty, 1);

	connect(m_clearButton, &QPushButton::clicked, this, [this]() { m_broker->clearRecentActivity(); });
	connect(m_openConnections, &QPushButton::clicked, this, &ActivityPage::openConnectionsRequested);
	connect(m_broker, &twitch::TwitchBroker::activity, this, [this](const ActivityEvent &e) {
		if (!twitch::listedInActivity(e))
			return;
		m_model->prepend(e, twitch::TwitchBroker::kRecentCapacity);
		refreshCounts();
		refreshEmptyState();
	});
	connect(m_broker, &twitch::TwitchBroker::activityCleared, this, [this]() {
		m_model->reset({}, twitch::TwitchBroker::kRecentCapacity);
		refreshCounts();
		refreshEmptyState();
		refreshDetails();
	});
	connect(m_list->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this]() { refreshDetails(); });
	auto refreshAll = [this]() {
		refreshHeader();
		refreshEmptyState();
	};
	connect(m_broker, &twitch::TwitchBroker::stateChanged, this, refreshAll);
	connect(m_broker, &twitch::TwitchBroker::eventSubStateChanged, this, refreshAll);
	connect(m_broker, &twitch::TwitchBroker::identityChanged, this, refreshAll);
	if (alerts::AlertEngine *alerts = alerts::AlertEngine::instance())
		connect(alerts, &alerts::AlertEngine::changed, this, &ActivityPage::refreshActions);

	rebuild();
	refreshHeader();
}

void ActivityPage::rebuild()
{
	m_model->reset(m_broker->recentActivity(), twitch::TwitchBroker::kRecentCapacity);
	refreshCounts();
	refreshEmptyState();
	refreshDetails();
}

int ActivityPage::rowCount() const
{
	return m_model->rowCount();
}

int ActivityPage::shownCount() const
{
	return m_filter->rowCount();
}

void ActivityPage::setCategory(const QString &key)
{
	m_filter->setCategory(key);
	for (QAbstractButton *b : m_categories->buttons())
		if (b->property("category").toString() == key && !b->isChecked())
			b->setChecked(true);
	refreshEmptyState();
}

QString ActivityPage::category() const
{
	return m_filter->category();
}

int ActivityPage::categoryCount(const QString &key) const
{
	return m_model->count(key);
}

void ActivityPage::setSearchText(const QString &text)
{
	{
		const QSignalBlocker block(m_search);
		m_search->setText(text);
	}
	m_filter->setSearch(text);
	refreshEmptyState();
}

bool ActivityPage::selectShown(int row)
{
	const QModelIndex index = m_filter->index(row, 0);
	if (!index.isValid())
		return false;
	m_list->setCurrentIndex(index);
	m_list->scrollTo(index);
	return true;
}

std::optional<ActivityEvent> ActivityPage::selectedEvent() const
{
	const QModelIndexList sel =
		m_list->selectionModel() ? m_list->selectionModel()->selectedIndexes() : QModelIndexList();
	if (sel.isEmpty())
		return std::nullopt;
	const ActivityRow *r = m_filter->rowFor(sel.first());
	if (!r)
		return std::nullopt;
	return r->event;
}

QString ActivityPage::detailsText() const
{
	if (m_detailsStack->currentIndex() != 1)
		return QString();
	QStringList out{m_detailType->text() + (m_detailTest->isHidden() ? QString() : QStringLiteral(" (TEST)")),
			m_detailSummary->text()};
	for (int i = 0; i < m_detailForm->rowCount(); ++i) {
		if (!m_detailForm->isRowVisible(i))
			continue;
		QLayoutItem *li = m_detailForm->itemAt(i, QFormLayout::LabelRole);
		QLayoutItem *fi = m_detailForm->itemAt(i, QFormLayout::FieldRole);
		auto *l = li ? qobject_cast<QLabel *>(li->widget()) : nullptr;
		auto *v = fi ? qobject_cast<QLabel *>(fi->widget()) : nullptr;
		if (l && v)
			out << QStringLiteral("%1: %2").arg(l->text(), v->text());
	}
	return out.join(QLatin1Char('\n'));
}

void ActivityPage::refreshCounts()
{
	for (QAbstractButton *b : m_categories->buttons()) {
		const QString key = b->property("category").toString();
		const Category *c = nullptr;
		for (const Category &k : kCategories)
			if (key == QLatin1String(k.key))
				c = &k;
		if (!c)
			continue;
		const int n = m_model->count(key);
		const QString label = QString::fromLatin1(c->label);
		const QString noun = QString::fromLatin1(c->noun);
		b->setText(n > 0 ? QStringLiteral("%1  %2").arg(label).arg(n) : label);
		b->setAccessibleName(QStringLiteral("Show %1, %2 listed").arg(noun).arg(n));
		b->setToolTip(QStringLiteral("Show %1 (%2 listed)").arg(noun).arg(n));
	}
}

void ActivityPage::refreshHeader()
{
	const ConnectionState s = m_broker->state();
	const twitch::TwitchIdentity id = m_broker->identity();
	if (s == ConnectionState::Connected || s == ConnectionState::Refreshing) {
		const QString name = id.displayName.isEmpty() ? id.login : id.displayName;
		m_accountChip->setText(QStringLiteral("Twitch · %1").arg(name));
		setTone(m_accountChip, QString());
	} else if (s == ConnectionState::Expired) {
		m_accountChip->setText(QStringLiteral("Twitch sign-in expired"));
		setTone(m_accountChip, QStringLiteral("warn"));
	} else {
		m_accountChip->setText(QStringLiteral("Twitch not connected"));
		setTone(m_accountChip, QString());
	}
	m_accountChip->setToolTip(m_broker->stateDetail());

	const EventSubState es = m_broker->eventSubState();
	m_eventSubChip->setText(eventSubChipText(es));
	setTone(m_eventSubChip, eventSubChipTone(es));
	m_eventSubChip->setToolTip(m_broker->eventSubDetail());
}

void ActivityPage::refreshEmptyState()
{
	const bool empty = m_model->rowCount() == 0;
	m_empty->setVisible(empty);
	m_body->setVisible(!empty);
	m_clearButton->setEnabled(!empty);
	if (!empty) {
		const bool none = m_filter->rowCount() == 0;
		m_listStack->setCurrentIndex(none ? 1 : 0);
		if (none) {
			QString noun = QStringLiteral("events");
			for (const Category &c : kCategories)
				if (m_filter->category() == QLatin1String(c.key))
					noun = QString::fromLatin1(c.noun);
			m_noMatchText->setText(m_filter->searching()
						       ? QStringLiteral("No %1 match \"%2\".").arg(noun, m_search->text().trimmed())
						       : QStringLiteral("No %1 in the list yet.").arg(noun));
		}
	}

	const ConnectionState s = m_broker->state();
	const bool connected = s == ConnectionState::Connected || s == ConnectionState::Refreshing;
	m_openConnections->setVisible(!connected);
	if (!connected) {
		m_emptyText->setText(QStringLiteral("Sign in with Twitch in Settings › Connections to see follows, "
						    "subscriptions, cheers, raids and channel point redemptions here."));
		return;
	}
	if (m_broker->eventSubState() == EventSubState::Live) {
		m_emptyText->setText(QStringLiteral("Connected and listening. New events appear here as they happen."));
		return;
	}
	const QString detail = m_broker->eventSubDetail();
	m_emptyText->setText(detail.isEmpty()
				     ? QStringLiteral("Signed in. Waiting for the event connection to Twitch.")
				     : QStringLiteral("Signed in. Waiting for the event connection to Twitch: %1").arg(detail));
}

void ActivityPage::refreshDetails()
{
	const std::optional<ActivityEvent> sel = selectedEvent();
	if (!sel) {
		m_detailsStack->setCurrentIndex(0);
		return;
	}
	const ActivityEvent &e = *sel;
	const ActivityRow r = makeActivityRow(e);
	m_detailsStack->setCurrentIndex(1);
	m_detailIcon->setPixmap(icon(r.iconName, e.fake ? theme::peach : theme::lilac).pixmap(QSize(18, 18)));
	m_detailType->setText(r.typeLabel);
	m_detailTest->setVisible(e.fake);
	m_detailSummary->setText(r.summary);

	const QString name = e.userName.trimmed();
	const QString login = e.userLogin.trimmed();
	QString viewer;
	if (!name.isEmpty() && !login.isEmpty() && name.compare(login, Qt::CaseInsensitive) != 0)
		viewer = QStringLiteral("%1 (@%2)").arg(name, login);
	else
		viewer = !name.isEmpty() ? name : login;
	m_detailViewer->setText(viewer);
	m_detailForm->setRowVisible(m_detailViewer, !viewer.isEmpty());
	m_detailWhen->setText(r.when);

	const QString t = e.type;
	const int n = e.amount;
	const QString count = QString::number(n);
	QString amount;
	if (t == QLatin1String("channel.cheer"))
		amount = QStringLiteral("%1 Bits").arg(count);
	else if (t == QLatin1String("channel.raid"))
		amount = QStringLiteral("%1 %2").arg(count, pluralWord(n, QStringLiteral("viewer"), QStringLiteral("viewers")));
	else if (t == QLatin1String("channel.subscription.gift"))
		amount = QStringLiteral("%1 %2").arg(count, pluralWord(n, QStringLiteral("sub"), QStringLiteral("subs")));
	else if (t == QLatin1String("channel.subscription.message") && n > 0)
		amount = QStringLiteral("%1 %2 in all")
				 .arg(count, pluralWord(n, QStringLiteral("month"), QStringLiteral("months")));
	else if (t == QLatin1String("channel.channel_points_custom_reward_redemption.add") && n > 0)
		amount = QStringLiteral("%1 points").arg(count);
	m_detailAmount->setText(amount);
	m_detailForm->setRowVisible(m_detailAmount, !amount.isEmpty());

	QString extraLabel = QStringLiteral("Detail");
	if (t == QLatin1String("channel.channel_points_custom_reward_redemption.add"))
		extraLabel = QStringLiteral("Reward");
	else if (categoryOf(t) == QLatin1String("subs"))
		extraLabel = QStringLiteral("Tier");
	m_detailExtraLabel->setText(extraLabel);
	m_detailExtra->setText(oneLine(e.detail).trimmed());
	m_detailForm->setRowVisible(m_detailExtra, !e.detail.trimmed().isEmpty());

	m_detailMessageLabel->setText(t == QLatin1String("channel.channel_points_custom_reward_redemption.add")
					      ? QStringLiteral("Input")
					      : QStringLiteral("Message"));
	m_detailMessage->setText(e.text.trimmed());
	m_detailForm->setRowVisible(m_detailMessage, !e.text.trimmed().isEmpty());

	m_detailSource->setText(e.fake ? QStringLiteral("Test event made in Spindle Studio. It did not come from Twitch.")
				       : QStringLiteral("Twitch (EventSub)"));
	setTone(m_detailSource, e.fake ? QStringLiteral("warn") : QString());
	refreshActions();
}

void ActivityPage::refreshActions()
{
	const std::optional<ActivityEvent> sel = selectedEvent();
	if (!sel)
		return;
	const QString kind = alertKindFor(sel->type);
	QString why;
	if (kind.isEmpty())
		why = QStringLiteral("This kind of event has no alert.");
	else if (alerts::AlertEngine *alerts = alerts::AlertEngine::instance())
		why = alerts->replayBlocker(kind);
	else
		why = QStringLiteral("Alerts are not available.");
	m_replay->setEnabled(why.isEmpty());
	m_replayWhy->setText(why.isEmpty() ? (sel->fake ? QStringLiteral("The replay is marked TEST, like the event.")
							: QStringLiteral("The replay is marked as a replay in the alert list."))
					   : why);
	setTone(m_replayWhy, QString());
	const bool hasViewer = !sel->userLogin.trimmed().isEmpty();
	m_showInChat->setEnabled(hasViewer);
	m_chatWhy->setText(hasViewer ? QString() : QStringLiteral("No viewer is named in this event."));
	m_chatWhy->setVisible(!hasViewer);
}

void ActivityPage::replaySelected()
{
	const std::optional<ActivityEvent> sel = selectedEvent();
	alerts::AlertEngine *alerts = alerts::AlertEngine::instance();
	if (!sel || !alerts)
		return;
	const QString kind = alertKindFor(sel->type);
	if (kind.isEmpty())
		return;
	// Live, viewers see a replay: asked first.
	Studio *studio = alerts->studio();
	if (studio && studio->engine()) {
		const engine::StreamPhase phase = studio->engine()->streamingStatus().phase;
		if (phase != engine::StreamPhase::Idle && phase != engine::StreamPhase::Failed &&
		    !confirm(this, QStringLiteral("Replay the alert on stream?"),
			     QStringLiteral("You are live: viewers see this alert again while the alert scene is on "
					    "program. Nothing is sent to Twitch."),
			     QStringLiteral("Replay alert"), false))
			return;
	}
	QString why;
	const QString name = sel->userName.isEmpty() ? sel->userLogin : sel->userName;
	if (!alerts->replayActivity(kind, name, sel->amount, sel->detail, sel->fake, &why)) {
		showError(this, QStringLiteral("Alert not replayed"), why);
		return;
	}
	m_replayWhy->setText(QStringLiteral("Queued: it plays after any alert already waiting."));
	setTone(m_replayWhy, QStringLiteral("ok"));
}

void ActivityPage::showSelectedInChat()
{
	const std::optional<ActivityEvent> sel = selectedEvent();
	if (!sel || sel->userLogin.trimmed().isEmpty())
		return;
	emit showInChatRequested(sel->userLogin.trimmed(), sel->userName.trimmed());
}

void ActivityPage::showRowMenu(const QPoint &pos)
{
	const QModelIndex under = m_list->indexAt(pos);
	const QModelIndex index = under.isValid() ? under : m_list->currentIndex();
	if (!index.isValid())
		return;
	m_list->setCurrentIndex(index);
	const std::optional<ActivityEvent> sel = selectedEvent();
	if (!sel)
		return;
	QMenu menu(this);
	QAction *replay = menu.addAction(icon(QStringLiteral("play")), QStringLiteral("Replay alert"), this,
					 &ActivityPage::replaySelected);
	replay->setEnabled(m_replay->isEnabled());
	QAction *chat = menu.addAction(icon(QStringLiteral("chat")), QStringLiteral("Show in Chat"), this,
				       &ActivityPage::showSelectedInChat);
	chat->setEnabled(m_showInChat->isEnabled());
	const QString name = sel->userName.isEmpty() ? sel->userLogin : sel->userName;
	if (!name.isEmpty()) {
		menu.addSeparator();
		menu.addAction(QStringLiteral("Copy name"), this, [name]() { QApplication::clipboard()->setText(name); });
	}
	// From the keyboard (Menu key) the menu opens below the current row.
	const QPoint at = under.isValid() ? m_list->viewport()->mapToGlobal(pos)
					  : m_list->viewport()->mapToGlobal(m_list->visualRect(index).bottomLeft());
	menu.exec(at);
}

void ActivityPage::sendTestEvent(const QString &kind)
{
	ActivityEvent e = events::makeTestEvent(kind);
	if (e.type.isEmpty())
		return;
	m_broker->injectFakeEvent(e); // the broker marks it fake; rows show TEST
}

} // namespace spindle::ui
