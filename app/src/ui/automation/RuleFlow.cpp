// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/automation/RuleFlow.hpp"

#include "alerts/AlertEngine.hpp"
#include "app/Studio.hpp"
#include "automation/Rewards.hpp"
#include "engine/BroadcastEngine.hpp"
#include "ui/Icons.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"
#include "ui/automation/RuleEditing.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolButton>
#include <QUuid>
#include <QVBoxLayout>

#include <algorithm>

namespace spindle::ui {

using namespace automation;
using ruleedit::indexOfData;

namespace {

constexpr int kIdRole = Qt::UserRole + 1;
constexpr int kSummaryRole = Qt::UserRole + 2;
constexpr int kStatusRole = Qt::UserRole + 3;
constexpr int kToneRole = Qt::UserRole + 4;
constexpr int kOffRole = Qt::UserRole + 5;
constexpr int kNewRole = Qt::UserRole + 6;

constexpr int kUndoLimit = 100;
constexpr int kMergeMs = 1200;
// Card geometry: margin, the lead column (step number and drag handle), the
// icon chip. The spine joining the cards runs through the icon chips.
constexpr int kCardMargin = 14;
constexpr int kLeadWidth = 22;
constexpr int kHeadSpacing = 10;
constexpr int kIconSize = 34;
constexpr int kSpineX = kCardMargin + 1 + kLeadWidth + kHeadSpacing + kIconSize / 2;
constexpr int kFieldIndent = kLeadWidth + kHeadSpacing + kIconSize + kHeadSpacing;
const char kMime[] = "application/x-spindle-flow-action";

QColor toneColor(const QString &tone)
{
	if (tone == QLatin1String("ok"))
		return theme::ok;
	if (tone == QLatin1String("warn"))
		return theme::warn;
	if (tone == QLatin1String("error"))
		return theme::rec;
	if (tone == QLatin1String("accent"))
		return theme::lilac;
	if (tone == QLatin1String("muted"))
		return theme::text2;
	return theme::text1;
}

// Status tones as chip tones.
QString chipTone(const QString &tone)
{
	if (tone == QLatin1String("ok"))
		return QStringLiteral("live");
	if (tone == QLatin1String("accent") || tone == QLatin1String("warn") || tone == QLatin1String("error"))
		return tone;
	return QString();
}

// What Save compares: the rule without its on/off switch, which acts at once.
QJsonObject shapeJson(const Rule &r)
{
	QJsonObject o = toJson(r);
	o.remove(QStringLiteral("enabled"));
	return o;
}

QString actionIcon(const QString &type)
{
	if (type == kActAlert)
		return QStringLiteral("alerts");
	if (type == kActScene)
		return QStringLiteral("scenes");
	if (type == kActSource)
		return QStringLiteral("eye");
	if (type == kActWait)
		return QStringLiteral("timeout");
	if (type == kActReply)
		return QStringLiteral("reply");
	if (type == kActRedemption)
		return QStringLiteral("star");
	return QStringLiteral("automation");
}

QString seconds(int s)
{
	if (s <= 0)
		return QString();
	if (s % 3600 == 0)
		return QStringLiteral("%1 h").arg(s / 3600);
	if (s >= 120 && s % 60 == 0)
		return QStringLiteral("%1 min").arg(s / 60);
	return QStringLiteral("%1 s").arg(s);
}

QString roleText(const QString &role)
{
	if (role == QLatin1String("subscriber"))
		return QStringLiteral("subscribers and up");
	if (role == QLatin1String("vip"))
		return QStringLiteral("VIPs and up");
	if (role == QLatin1String("moderator"))
		return QStringLiteral("moderators and you");
	if (role == QLatin1String("broadcaster"))
		return QStringLiteral("only you");
	return QStringLiteral("everyone");
}

QString conditionsText(const Rule &r)
{
	QStringList parts;
	if (triggerHasAmount(r.trigger.kind) && r.when.minAmount > 0)
		parts << QStringLiteral("at least %1 %2").arg(r.when.minAmount).arg(amountLabel(r.trigger.kind));
	if (r.isCommand() && r.when.minRole != QLatin1String("viewer"))
		parts << QStringLiteral("for %1").arg(roleText(r.when.minRole));
	if (!r.when.sceneUuid.isEmpty())
		parts << QStringLiteral("only while \"%1\" is on program").arg(r.when.sceneName);
	if (r.when.cooldownSec > 0)
		parts << QStringLiteral("%1 cooldown").arg(seconds(r.when.cooldownSec));
	if (r.when.userCooldownSec > 0)
		parts << QStringLiteral("%1 per viewer").arg(seconds(r.when.userCooldownSec));
	if (parts.isEmpty())
		return QStringLiteral("Always: no conditions.");
	QString text = parts.join(QStringLiteral(", "));
	text[0] = text[0].toUpper();
	return text + QLatin1Char('.');
}

QString traceLabel(const QString &result, QString *tone)
{
	if (result == QLatin1String("would")) {
		*tone = QStringLiteral("accent");
		return QStringLiteral("Would run");
	}
	if (result == QLatin1String("done")) {
		*tone = QStringLiteral("live");
		return QStringLiteral("Done");
	}
	if (result == QLatin1String("test")) {
		*tone = QStringLiteral("planned");
		return QStringLiteral("TEST only");
	}
	if (result == QLatin1String("failed")) {
		*tone = QStringLiteral("error");
		return QStringLiteral("Failed");
	}
	if (result == QLatin1String("uncertain")) {
		*tone = QStringLiteral("warn");
		return QStringLiteral("Uncertain");
	}
	if (result == QLatin1String("working")) {
		*tone = QStringLiteral("accent");
		return QStringLiteral("Running");
	}
	tone->clear();
	return QStringLiteral("Skipped");
}

QLabel *formLabel(const QString &text, QWidget *parent)
{
	auto *l = label(text, "Muted", parent);
	l->setMinimumWidth(112);
	return l;
}

QLabel *hintLabel(const QString &text, QWidget *parent)
{
	auto *l = label(text, "Hint", parent);
	l->setTextFormat(Qt::PlainText);
	l->setWordWrap(true);
	return l;
}

void compact(QWidget *w, int width)
{
	w->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
	w->setMinimumWidth(width);
}

QFormLayout *makeForm()
{
	auto *form = new QFormLayout;
	form->setContentsMargins(kFieldIndent, 0, 0, 0);
	form->setHorizontalSpacing(12);
	form->setVerticalSpacing(10);
	form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	form->setRowWrapPolicy(QFormLayout::WrapLongRows);
	form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
	return form;
}

// The vertical line joining two cards, through their icon chips; with a text
// it also names what follows ("Then, in order").
class Connector final : public QWidget {
public:
	explicit Connector(QWidget *parent, const QString &text = QString()) : QWidget(parent), m_text(text)
	{
		setAttribute(Qt::WA_TransparentForMouseEvents);
		setFocusPolicy(Qt::NoFocus);
		setMinimumHeight(m_text.isEmpty() ? 22 : 34);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		setAccessibleName(m_text);
	}
	void setText(const QString &text)
	{
		if (text == m_text)
			return;
		m_text = text;
		setAccessibleName(text);
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		const qreal x = kSpineX + 0.5;
		const qreal end = height() - 5.0;
		QColor c = theme::line.lighter(135);
		p.setPen(QPen(c, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.drawLine(QPointF(x, 1.0), QPointF(x, end));
		QPainterPath arrow;
		arrow.moveTo(x - 4.0, end - 4.0);
		arrow.lineTo(x, end);
		arrow.lineTo(x + 4.0, end - 4.0);
		p.drawPath(arrow);
		if (!m_text.isEmpty()) {
			QFont f = font();
			f.setWeight(QFont::DemiBold);
			p.setFont(f);
			p.setPen(theme::text1);
			const QRect r(int(x) + 16, 0, width() - int(x) - 16, height());
			p.drawText(r, Qt::AlignLeft | Qt::AlignVCenter,
				   QFontMetrics(f).elidedText(m_text, Qt::ElideRight, r.width()));
		}
	}

private:
	QString m_text;
};

// Rail rows: name, then trigger summary and status (in its tone).
class RailDelegate final : public QStyledItemDelegate {
public:
	using QStyledItemDelegate::QStyledItemDelegate;

	QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
	{
		QFont bold = option.font;
		bold.setWeight(QFont::DemiBold);
		return QSize(180, QFontMetrics(bold).height() + 2 * QFontMetrics(option.font).height() + 24);
	}

	void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
	{
		p->save();
		p->setRenderHint(QPainter::Antialiasing);
		const QRectF r = QRectF(option.rect).adjusted(2.0, 1.5, -2.0, -1.5);
		const bool selected = option.state & QStyle::State_Selected;
		const bool hover = option.state & QStyle::State_MouseOver;
		if (selected || hover) {
			p->setPen(Qt::NoPen);
			p->setBrush(selected ? theme::bg3 : theme::bg2);
			p->drawRoundedRect(r, 8.0, 8.0);
		}
		if (selected) {
			p->setBrush(theme::lilac);
			p->drawRoundedRect(QRectF(r.left() + 3.0, r.top() + 10.0, 3.0, r.height() - 20.0), 1.5, 1.5);
			if (option.state & QStyle::State_HasFocus) {
				p->setPen(QPen(theme::lilac, 1.0));
				p->setBrush(Qt::NoBrush);
				p->drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 8.0, 8.0);
			}
		}
		const bool off = index.data(kOffRole).toBool();
		QFont regular = option.font;
		QFont bold = regular;
		bold.setWeight(QFont::DemiBold);
		const QFontMetrics fm(regular);
		const QFontMetrics bm(bold);
		const QRect inner = option.rect.adjusted(14, 8, -10, -8);

		p->setFont(bold);
		p->setPen(off ? theme::text1 : theme::text0);
		p->drawText(QRect(inner.left(), inner.top(), inner.width(), bm.height()), Qt::AlignLeft | Qt::AlignVCenter,
			    bm.elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight, inner.width()));

		p->setFont(regular);
		const QRect line2(inner.left(), inner.top() + bm.height() + 3, inner.width(), fm.height());
		p->setPen(theme::text2);
		p->drawText(line2, Qt::AlignLeft | Qt::AlignVCenter,
			    fm.elidedText(index.data(kSummaryRole).toString(), Qt::ElideRight, line2.width()));
		const QRect line3(inner.left(), line2.bottom() + 3, inner.width(), fm.height());
		p->setPen(toneColor(index.data(kToneRole).toString()));
		p->drawText(line3, Qt::AlignLeft | Qt::AlignVCenter,
			    fm.elidedText(index.data(kStatusRole).toString(), Qt::ElideRight, line3.width()));
		p->restore();
	}
};

struct Card {
	QFrame *frame = nullptr;
	QWidget *lead = nullptr;
	QHBoxLayout *head = nullptr;
	QLabel *title = nullptr;
	QLabel *summary = nullptr;
	QFormLayout *form = nullptr;
};

Card makeCard(QWidget *parent, const QString &iconName, const QString &title)
{
	Card c;
	c.frame = new QFrame(parent);
	c.frame->setObjectName(QStringLiteral("FlowCard"));
	auto *v = new QVBoxLayout(c.frame);
	v->setContentsMargins(kCardMargin, 12, kCardMargin, 14);
	v->setSpacing(12);
	c.head = new QHBoxLayout;
	c.head->setSpacing(kHeadSpacing);
	c.lead = new QWidget(c.frame);
	c.lead->setFixedWidth(kLeadWidth);
	c.head->addWidget(c.lead);
	auto *chipIcon = new QLabel(c.frame);
	chipIcon->setObjectName(QStringLiteral("FlowIcon"));
	chipIcon->setFixedSize(kIconSize, kIconSize);
	chipIcon->setAlignment(Qt::AlignCenter);
	chipIcon->setPixmap(icon(iconName, theme::lilac).pixmap(QSize(18, 18)));
	c.head->addWidget(chipIcon, 0, Qt::AlignTop);
	auto *titles = new QVBoxLayout;
	titles->setSpacing(2);
	c.title = label(title, "PanelTitle", c.frame);
	c.summary = label(QString(), "Muted", c.frame);
	c.summary->setTextFormat(Qt::PlainText);
	c.summary->setWordWrap(true);
	titles->addWidget(c.title);
	titles->addWidget(c.summary);
	c.head->addLayout(titles, 1);
	v->addLayout(c.head);
	c.form = makeForm();
	v->addLayout(c.form);
	return c;
}

enum class Settle { Save, Discard, Keep };

Settle askSettle(QWidget *parent, const QString &name, bool isNew, const QStringList &blockers)
{
	QDialog dlg(parent);
	dlg.setObjectName(QStringLiteral("FlowSettleDialog"));
	dlg.setWindowTitle(QStringLiteral("Unsaved changes"));
	dlg.setModal(true);
	auto *lay = new QVBoxLayout(&dlg);
	lay->setContentsMargins(20, 18, 20, 16);
	lay->setSpacing(12);
	lay->addWidget(label(QStringLiteral("Unsaved changes"), "SectionTitle", &dlg));
	const QString what = isNew ? (name.trimmed().isEmpty() ? QStringLiteral("This new rule is not saved.")
							       : QStringLiteral("The new rule \"%1\" is not saved.").arg(name))
				   : QStringLiteral("\"%1\" has changes that are not saved.").arg(name);
	auto *body = label(what + QStringLiteral(" Save them, discard them, or keep editing."), "Muted", &dlg);
	body->setTextFormat(Qt::PlainText);
	body->setWordWrap(true);
	body->setMinimumWidth(380);
	lay->addWidget(body);
	if (!blockers.isEmpty()) {
		auto *why = hintLabel(QStringLiteral("It can't be saved yet: %1").arg(blockers.join(QLatin1Char(' '))), &dlg);
		setTone(why, QStringLiteral("warn"));
		lay->addWidget(why);
	}
	auto *buttons = new QDialogButtonBox(&dlg);
	// Styled from creation: a variant set after the box has polished them is not drawn.
	auto *keep = button(QStringLiteral("Keep editing"), QString(), &dlg);
	auto *discard = button(QStringLiteral("Discard changes"), QStringLiteral("danger"), &dlg);
	auto *save = button(QStringLiteral("Save"), QStringLiteral("primary"), &dlg);
	keep->setObjectName(QStringLiteral("FlowSettleKeep"));
	discard->setObjectName(QStringLiteral("FlowSettleDiscard"));
	save->setObjectName(QStringLiteral("FlowSettleSave"));
	buttons->addButton(keep, QDialogButtonBox::RejectRole);
	buttons->addButton(discard, QDialogButtonBox::DestructiveRole);
	buttons->addButton(save, QDialogButtonBox::AcceptRole);
	save->setEnabled(blockers.isEmpty());
	// Safe default: Enter and Escape keep editing.
	keep->setDefault(true);
	keep->setFocus();
	Settle result = Settle::Keep;
	QObject::connect(discard, &QPushButton::clicked, &dlg, [&]() {
		result = Settle::Discard;
		dlg.accept();
	});
	QObject::connect(save, &QPushButton::clicked, &dlg, [&]() {
		result = Settle::Save;
		dlg.accept();
	});
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	lay->addWidget(buttons);
	applyDarkTitleBar(&dlg);
	dlg.exec();
	return result;
}

Studio *studioNow()
{
	return ruleedit::studio();
}

} // namespace

// --- construction ----------------------------------------------------------------------------------

RuleFlow::RuleFlow(AutomationEngine *engine, RewardsService *rewards, QWidget *parent)
	: QFrame(parent),
	  m_engine(engine),
	  m_rewards(rewards)
{
	setObjectName(QStringLiteral("AutomationFlow"));
	const QString line = theme::line.name();
	setStyleSheet(
		QStringLiteral(
			"QFrame#FlowBoard { background: %1; border: 1px solid %2; border-radius: 10px; }"
			"QWidget#FlowCanvas { background: transparent; }"
			"QFrame#FlowCard { background: %3; border: 1px solid %2; border-radius: 10px; }"
			"QFrame#FlowCard[active=\"true\"] { border-color: #5b5278; }"
			"QFrame#FlowCard[dragging=\"true\"] { border: 1px dashed %6; background: %4; }"
			"QLabel#FlowIcon { background: %4; border-radius: 9px; }"
			"QLabel#FlowStep { background: %5; color: %7; border-radius: 11px; font-weight: 600; }"
			"QLabel#FlowGrip { border-radius: 6px; }"
			"QLabel#FlowGrip:hover { background: %4; }"
			"QToolButton#FlowAdd { background: transparent; border: 1px dashed %8; border-radius: 10px; color: %9;"
			" padding: 10px 14px; text-align: left; }"
			"QToolButton#FlowAdd:hover, QToolButton#FlowAdd:focus { border-color: %6; color: %7; background: %3; }"
			"QToolButton#FlowAdd:disabled { color: %10; border-color: %2; }"
			"QToolButton#FlowAdd::menu-indicator { image: none; width: 0px; }"
			"QFrame#FlowDropLine { background: %6; border: none; border-radius: 2px; }"
			"QLineEdit#FlowName { font-size: 13pt; font-weight: 600; background: transparent;"
			" border: 1px solid transparent; border-radius: 6px; padding: 3px 6px; }"
			"QLineEdit#FlowName:hover { border-color: %2; }"
			"QLineEdit#FlowName:focus { border-color: %6; background: %4; }"
			"QListWidget#AutomationFlowRail { background: %3; border: 1px solid %2; border-radius: 10px;"
			" padding: 4px; outline: 0; }"
			"QListWidget#AutomationFlowRail:focus { border-color: %6; }"
			"QFrame#FlowPreview { background: transparent; border: 1px solid %2; border-radius: 10px; }"
			"QFrame#FlowFooter { border-top: 1px solid %2; }")
			.arg(theme::bg0.name(), line, theme::bg1.name(), theme::bg3.name(), theme::bg4.name(),
			     theme::lilac.name(), theme::text0.name(), theme::line.lighter(140).name(), theme::text1.name(),
			     theme::text2.name()));

	auto *outer = new QHBoxLayout(this);
	outer->setContentsMargins(0, 0, 0, 0);
	outer->setSpacing(14);
	buildRail(this);
	outer->addWidget(m_railBox);

	m_stack = new QStackedWidget(this);
	m_empty = label(QString(), "Hint", m_stack);
	m_empty->setAlignment(Qt::AlignCenter);
	m_empty->setWordWrap(true);
	m_empty->setTextFormat(Qt::PlainText);
	m_empty->setContentsMargins(24, 24, 24, 24);
	m_stack->addWidget(m_empty);

	auto *editor = new QWidget(m_stack);
	auto *ev = new QVBoxLayout(editor);
	ev->setContentsMargins(0, 0, 0, 0);
	ev->setSpacing(10);
	ev->addWidget(buildHeader(editor));

	auto *board = new QFrame(editor);
	board->setObjectName(QStringLiteral("FlowBoard"));
	auto *bl = new QVBoxLayout(board);
	bl->setContentsMargins(1, 1, 1, 1);
	m_scroll = new QScrollArea(board);
	m_scroll->setFrameShape(QFrame::NoFrame);
	m_scroll->setWidgetResizable(true);
	m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_scroll->viewport()->setAutoFillBackground(false);
	auto *canvas = new QWidget(m_scroll);
	canvas->setObjectName(QStringLiteral("FlowCanvas"));
	auto *ch = new QHBoxLayout(canvas);
	ch->setContentsMargins(18, 18, 18, 24);
	ch->setSpacing(0);
	auto *column = new QWidget(canvas);
	column->setObjectName(QStringLiteral("FlowColumn"));
	column->setMaximumWidth(780);
	auto *cv = new QVBoxLayout(column);
	cv->setContentsMargins(0, 0, 0, 0);
	cv->setSpacing(0);
	// What the rule changes and what the mode means for it, first thing on the board.
	auto *preview = new QFrame(column);
	preview->setObjectName(QStringLiteral("FlowPreview"));
	auto *pv = new QVBoxLayout(preview);
	pv->setContentsMargins(kCardMargin, 10, kCardMargin, 12);
	pv->setSpacing(6);
	auto *chips = new QHBoxLayout;
	chips->setSpacing(8);
	auto *previewTitle = label(QStringLiteral("What it changes"), "PanelTitle", preview);
	chips->addWidget(previewTitle);
	m_streamChip = chip(QStringLiteral("On stream"), QStringLiteral("warn"), preview);
	m_twitchChip = chip(QStringLiteral("Writes to Twitch"), QStringLiteral("accent"), preview);
	chips->addWidget(m_streamChip);
	chips->addWidget(m_twitchChip);
	chips->addStretch(1);
	pv->addLayout(chips);
	m_effects = hintLabel(QString(), preview);
	m_effects->setAccessibleName(QStringLiteral("What this rule changes"));
	pv->addWidget(m_effects);
	cv->addWidget(preview);
	cv->addSpacing(14);

	m_triggerCard = buildTriggerCard(column);
	cv->addWidget(m_triggerCard);
	cv->addWidget(new Connector(column));
	m_conditionsCard = buildConditionsCard(column);
	cv->addWidget(m_conditionsCard);
	m_actionsTitle = new Connector(column, QStringLiteral("Then, in order"));
	cv->addWidget(m_actionsTitle);

	m_actionsBox = new QWidget(column);
	m_actionsBox->setObjectName(QStringLiteral("FlowActions"));
	m_actionsBox->setAcceptDrops(true);
	m_actionsBox->installEventFilter(this);
	m_actionsLay = new QVBoxLayout(m_actionsBox);
	m_actionsLay->setContentsMargins(0, 0, 0, 0);
	m_actionsLay->setSpacing(0);
	m_dropLine = new QFrame(m_actionsBox);
	m_dropLine->setObjectName(QStringLiteral("FlowDropLine"));
	m_dropLine->hide();
	cv->addWidget(m_actionsBox);
	m_addConnector = new Connector(column);
	cv->addWidget(m_addConnector);

	m_addAction = new QToolButton(column);
	m_addAction->setObjectName(QStringLiteral("FlowAdd"));
	m_addAction->setText(QStringLiteral("Add action"));
	m_addAction->setIcon(icon(QStringLiteral("plus"), theme::lilac));
	m_addAction->setIconSize(QSize(18, 18));
	m_addAction->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
	m_addAction->setPopupMode(QToolButton::InstantPopup);
	m_addAction->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	m_addAction->setMinimumHeight(46);
	m_addAction->setFocusPolicy(Qt::StrongFocus);
	m_addAction->setAccessibleName(QStringLiteral("Add an action at the end"));
	auto *menu = new QMenu(m_addAction);
	menu->setToolTipsVisible(true);
	connect(menu, &QMenu::aboutToShow, this, [this, menu]() {
		menu->clear();
		const bool full = m_draft.actions.size() >= kMaxActions;
		const bool hasRedemption = std::any_of(m_draft.actions.cbegin(), m_draft.actions.cend(),
						       [](const Action &a) { return a.type == kActRedemption; });
		for (const QString &k : actionKeys()) {
			QAction *act = menu->addAction(icon(actionIcon(k)), actionLabel(k), this, [this, k]() { addAction(k); });
			if (full) {
				act->setEnabled(false);
				act->setToolTip(QStringLiteral("A rule has at most %1 actions.").arg(kMaxActions));
			} else if (k == kActRedemption && m_draft.trigger.kind != QLatin1String("redemption")) {
				act->setEnabled(false);
				act->setToolTip(QStringLiteral("Only for a channel point reward trigger."));
			} else if (k == kActRedemption && hasRedemption) {
				act->setEnabled(false);
				act->setToolTip(QStringLiteral("The rule already completes the redemption."));
			} else if (actionAffectsBroadcast(k)) {
				act->setToolTip(QStringLiteral("Changes what viewers see or hear."));
			} else if (actionWritesTwitch(k)) {
				act->setToolTip(QStringLiteral("Writes to Twitch (never for TEST events or traces)."));
			}
		}
	});
	m_addAction->setMenu(menu);
	cv->addWidget(m_addAction);
	cv->addStretch(1);

	ch->addStretch(1);
	ch->addWidget(column, 100);
	ch->addStretch(1);
	m_scroll->setWidget(canvas);
	bl->addWidget(m_scroll);
	ev->addWidget(board, 1);

	auto *footer = new QFrame(editor);
	footer->setObjectName(QStringLiteral("FlowFooter"));
	auto *fv = new QVBoxLayout(footer);
	fv->setContentsMargins(2, 8, 2, 0);
	fv->setSpacing(4);
	m_problems = hintLabel(QString(), footer);
	m_traceLabel = hintLabel(QString(), footer);
	m_traceLabel->setAccessibleName(QStringLiteral("Last trace"));
	fv->addWidget(m_problems);
	fv->addWidget(m_traceLabel);
	ev->addWidget(footer);
	m_stack->addWidget(editor);
	outer->addWidget(m_stack, 1);

	// Undo, redo and save while working anywhere in the editor. A focused
	// text field keeps Ctrl+Z for its own text.
	auto shortcut = [this](const QKeySequence &seq, auto fn) {
		auto *s = new QShortcut(seq, m_stack);
		s->setContext(Qt::WidgetWithChildrenShortcut);
		connect(s, &QShortcut::activated, this, fn);
	};
	shortcut(QKeySequence(Qt::CTRL | Qt::Key_Z), [this]() { undo(); });
	shortcut(QKeySequence(Qt::CTRL | Qt::Key_Y), [this]() { redo(); });
	shortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), [this]() { redo(); });
	shortcut(QKeySequence(Qt::CTRL | Qt::Key_S), [this]() {
		if (!m_save->isEnabled())
			return;
		QString why;
		if (!save(&why))
			showError(this, QStringLiteral("Rule not saved"), why);
	});

	connect(m_engine, &AutomationEngine::rulesChanged, this, &RuleFlow::engineRulesChanged);
	connect(m_engine, &AutomationEngine::modeChanged, this, [this]() {
		refreshRail();
		refreshDerived();
	});
	connect(m_engine, &AutomationEngine::auditChanged, this, [this]() {
		if (!m_traceWaiting)
			return;
		pickTrace();
		refreshDerived();
	});
	if (m_rewards)
		connect(m_rewards.data(), &RewardsService::rewardsChanged, this, [this]() {
			if (m_stack->currentIndex() == 1) {
				m_loading = true;
				ruleedit::fillRewards(m_rewardBox, m_rewards, m_draft.trigger);
				m_loading = false;
				applyTriggerRows();
				refreshDerived();
			}
			refreshRail();
		});
	// The card holding the focus is outlined, so keyboard users see where they are.
	connect(qApp, &QApplication::focusChanged, this, [this](QWidget *, QWidget *now) {
		QVector<QFrame *> all = m_cards;
		all << m_triggerCard << m_conditionsCard;
		for (QFrame *card : all) {
			if (!card)
				continue;
			const bool active = now && card->isAncestorOf(now);
			if (card->property("active").toBool() != active) {
				card->setProperty("active", active);
				repolish(card);
			}
		}
	});

	clearEditor();
}

void RuleFlow::refreshStatus()
{
	if (m_stack->currentIndex() == 1)
		applyTriggerRows();
	refreshRail();
	refreshDerived();
}

void RuleFlow::setStatusProvider(StatusFn fn)
{
	m_status = std::move(fn);
	refreshRail();
	refreshDerived();
}

void RuleFlow::buildRail(QWidget *parent)
{
	m_railBox = new QWidget(parent);
	auto *v = new QVBoxLayout(m_railBox);
	v->setContentsMargins(0, 0, 0, 0);
	v->setSpacing(8);
	auto *head = new QHBoxLayout;
	head->setContentsMargins(4, 0, 4, 0);
	head->addWidget(label(QStringLiteral("Rules"), "PanelTitle", m_railBox));
	m_railCount = label(QString(), "Muted", m_railBox);
	head->addWidget(m_railCount);
	head->addStretch(1);
	v->addLayout(head);
	m_rail = new QListWidget(m_railBox);
	m_rail->setObjectName(QStringLiteral("AutomationFlowRail"));
	m_rail->setAccessibleName(QStringLiteral("Rules"));
	m_rail->setAccessibleDescription(QStringLiteral("Choose a rule to see its steps. Up and Down move between rules."));
	m_rail->setItemDelegate(new RailDelegate(m_rail));
	m_rail->setMouseTracking(true);
	m_rail->setUniformItemSizes(true);
	m_rail->setSelectionMode(QAbstractItemView::SingleSelection);
	m_rail->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
	m_rail->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_rail->setFocusPolicy(Qt::StrongFocus);
	connect(m_rail, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *current) {
		if (m_railFilling || !current || current->data(kNewRole).toBool())
			return;
		const QString id = current->data(kIdRole).toString();
		// Not inside the list's own signal: opening may ask about unsaved
		// changes and refill the rail.
		QTimer::singleShot(0, this, [this, id]() {
			if (!openRule(id))
				refreshRail();
		});
	});
	v->addWidget(m_rail, 1);
	m_railBox->setFixedWidth(256);
}

QWidget *RuleFlow::buildHeader(QWidget *parent)
{
	// Kept short so the board keeps the height: the name, the status, the
	// on/off switch and the commands. What the rule changes is shown at the
	// top of the board.
	auto *head = new QWidget(parent);
	auto *v = new QVBoxLayout(head);
	v->setContentsMargins(0, 0, 0, 0);
	v->setSpacing(6);

	m_headRow = new QHBoxLayout;
	m_headRow->setSpacing(10);
	m_name = new QLineEdit(head);
	m_name->setObjectName(QStringLiteral("FlowName"));
	m_name->setMaxLength(80);
	m_name->setPlaceholderText(QStringLiteral("Name the rule"));
	m_name->setAccessibleName(QStringLiteral("Rule name"));
	m_name->setMinimumWidth(160);
	connect(m_name, &QLineEdit::textChanged, this, [this](const QString &t) {
		if (m_loading)
			return;
		m_draft.name = t;
		commit(QStringLiteral("name"));
		syncNewRailItem();
		refreshDerived();
	});
	m_headRow->addWidget(m_name, 1);
	m_statusChip = chip(QString(), QString(), head);
	m_statusChip->setAccessibleName(QStringLiteral("Rule status"));
	m_headRow->addWidget(m_statusChip);
	m_dirtyChip = chip(QStringLiteral("Unsaved changes"), QStringLiteral("warn"), head);
	m_dirtyChip->hide();
	m_headRow->addWidget(m_dirtyChip);
	m_enabled = new QCheckBox(QStringLiteral("Turned on"), head);
	m_enabled->setAccessibleName(QStringLiteral("Rule turned on"));
	connect(m_enabled, &QCheckBox::toggled, this, [this](bool on) {
		if (m_loading || m_isNew)
			return;
		QString why;
		if (!m_engine->setRuleEnabled(m_draft.id, on, &why)) {
			{
				const QSignalBlocker block(m_enabled);
				m_enabled->setChecked(!on);
			}
			showError(this, QStringLiteral("Rule not changed"), why);
		}
		// rulesChanged brings the new state into the draft.
	});
	m_headRow->addWidget(m_enabled);
	v->addLayout(m_headRow);

	m_commandBar = new QWidget(head);
	auto *bar = new QHBoxLayout(m_commandBar);
	bar->setContentsMargins(0, 0, 0, 0);
	bar->setSpacing(8);
	m_undoButton = toolButton(QStringLiteral("undo"), QStringLiteral("Undo (Ctrl+Z)"), m_commandBar);
	m_redoButton = toolButton(QStringLiteral("redo"), QStringLiteral("Redo (Ctrl+Y)"), m_commandBar);
	connect(m_undoButton, &QToolButton::clicked, this, [this]() { undo(); });
	connect(m_redoButton, &QToolButton::clicked, this, [this]() { redo(); });
	bar->addWidget(m_undoButton);
	bar->addWidget(m_redoButton);
	bar->addStretch(1);
	m_trace = button(QStringLiteral("Trace (dry run)"), QString(), m_commandBar);
	m_trace->setIcon(icon(QStringLiteral("route")));
	connect(m_trace, &QPushButton::clicked, this, [this]() { trace(); });
	m_revert = button(QStringLiteral("Revert"), QStringLiteral("ghost"), m_commandBar);
	m_revert->setToolTip(QStringLiteral("Go back to the saved rule (undo brings your changes back)"));
	connect(m_revert, &QPushButton::clicked, this, &RuleFlow::revert);
	m_save = button(QStringLiteral("Save"), QStringLiteral("primary"), m_commandBar);
	m_save->setToolTip(QStringLiteral("Save the rule (Ctrl+S)"));
	connect(m_save, &QPushButton::clicked, this, [this]() {
		QString why;
		if (!save(&why))
			showError(this, QStringLiteral("Rule not saved"), why);
	});
	bar->addWidget(m_trace);
	bar->addWidget(m_revert);
	bar->addWidget(m_save);
	m_commandRow = new QHBoxLayout;
	m_commandRow->setContentsMargins(0, 0, 0, 0);
	m_commandRow->addWidget(m_commandBar);
	v->addLayout(m_commandRow);

	m_modeLine = hintLabel(QString(), head);
	setTone(m_modeLine, QStringLiteral("warn"));
	m_modeLine->hide();
	v->addWidget(m_modeLine);
	m_noteLabel = hintLabel(QString(), head);
	setTone(m_noteLabel, QStringLiteral("warn"));
	m_noteLabel->hide();
	v->addWidget(m_noteLabel);
	return head;
}

void RuleFlow::placeCommandBar()
{
	if (!m_commandBar || !m_headRow)
		return;
	// Beside the name when everything fits with room for the name to read.
	const int need = m_commandBar->sizeHint().width() + m_enabled->sizeHint().width() + m_statusChip->sizeHint().width() +
			 m_dirtyChip->sizeHint().width() + 260;
	const bool wide = m_stack->width() >= need;
	const bool inHead = m_headRow->indexOf(m_commandBar) >= 0;
	if (wide == inHead)
		return;
	if (wide) {
		m_commandRow->removeWidget(m_commandBar);
		m_headRow->addSpacing(6);
		m_headRow->addWidget(m_commandBar);
	} else {
		m_headRow->removeWidget(m_commandBar);
		// The spacing added with it.
		if (QLayoutItem *gap = m_headRow->takeAt(m_headRow->count() - 1))
			delete gap;
		m_commandRow->addWidget(m_commandBar);
	}
}

QFrame *RuleFlow::buildTriggerCard(QWidget *parent)
{
	Card c = makeCard(parent, QStringLiteral("activity"), QStringLiteral("When"));
	m_triggerSummary = c.summary;
	m_triggerForm = c.form;

	m_triggerBox = new QComboBox(c.frame);
	for (const QString &k : triggerKeys())
		m_triggerBox->addItem(triggerLabel(k), k);
	m_triggerBox->setAccessibleName(QStringLiteral("When"));
	connect(m_triggerBox, &QComboBox::currentIndexChanged, this, [this]() { triggerEdited(QStringLiteral("trigger")); });
	c.form->addRow(formLabel(QStringLiteral("Trigger"), c.frame), m_triggerBox);

	m_rewardRow = new QWidget(c.frame);
	auto *rv = new QVBoxLayout(m_rewardRow);
	rv->setContentsMargins(0, 0, 0, 0);
	rv->setSpacing(4);
	m_rewardBox = new QComboBox(m_rewardRow);
	m_rewardBox->setAccessibleName(QStringLiteral("Reward"));
	connect(m_rewardBox, &QComboBox::currentIndexChanged, this, [this]() { triggerEdited(QStringLiteral("reward")); });
	m_rewardId = hintLabel(QString(), m_rewardRow);
	m_rewardId->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
	m_rewardId->setAccessibleName(QStringLiteral("Reward ID"));
	m_rewardOwner = hintLabel(QString(), m_rewardRow);
	rv->addWidget(m_rewardBox);
	rv->addWidget(m_rewardId);
	rv->addWidget(m_rewardOwner);
	c.form->addRow(formLabel(QStringLiteral("Reward"), c.frame), m_rewardRow);

	m_commandEdit = new QLineEdit(c.frame);
	m_commandEdit->setPlaceholderText(QStringLiteral("!lurk"));
	m_commandEdit->setMaxLength(26);
	m_commandEdit->setAccessibleName(QStringLiteral("Command"));
	compact(m_commandEdit, 180);
	connect(m_commandEdit, &QLineEdit::textChanged, this, [this]() { triggerEdited(QStringLiteral("command")); });
	c.form->addRow(formLabel(QStringLiteral("Command"), c.frame), m_commandEdit);
	return c.frame;
}

QFrame *RuleFlow::buildConditionsCard(QWidget *parent)
{
	Card c = makeCard(parent, QStringLiteral("filter"), QStringLiteral("Only if"));
	m_conditionsSummary = c.summary;
	m_conditionsForm = c.form;

	m_amount = new QSpinBox(c.frame);
	m_amount->setRange(0, 1000000);
	m_amount->setSpecialValueText(QStringLiteral("Any amount"));
	m_amount->setAccessibleName(QStringLiteral("At least"));
	compact(m_amount, 170);
	connect(m_amount, &QSpinBox::valueChanged, this, [this]() { conditionsEdited(QStringLiteral("amount")); });
	c.form->addRow(formLabel(QStringLiteral("At least"), c.frame), m_amount);

	m_role = new QComboBox(c.frame);
	ruleedit::fillRoles(m_role, QStringLiteral("viewer"));
	m_role->setAccessibleName(QStringLiteral("Who can use it"));
	connect(m_role, &QComboBox::currentIndexChanged, this, [this]() { conditionsEdited(QStringLiteral("role")); });
	c.form->addRow(formLabel(QStringLiteral("Who can use it"), c.frame), m_role);

	m_sceneBox = new QComboBox(c.frame);
	m_sceneBox->setAccessibleName(QStringLiteral("Only while this scene is on program"));
	connect(m_sceneBox, &QComboBox::currentIndexChanged, this, [this]() { conditionsEdited(QStringLiteral("scene")); });
	c.form->addRow(formLabel(QStringLiteral("Only on scene"), c.frame), m_sceneBox);

	auto cooldown = [&c](const QString &name) {
		auto *s = new QSpinBox(c.frame);
		s->setRange(0, 86400);
		s->setSuffix(QStringLiteral(" s"));
		s->setSpecialValueText(QStringLiteral("None"));
		s->setAccessibleName(name);
		compact(s, 120);
		return s;
	};
	m_cooldown = cooldown(QStringLiteral("Cooldown for everyone"));
	m_userCooldown = cooldown(QStringLiteral("Cooldown per viewer"));
	connect(m_cooldown, &QSpinBox::valueChanged, this, [this]() { conditionsEdited(QStringLiteral("cooldown")); });
	connect(m_userCooldown, &QSpinBox::valueChanged, this,
		[this]() { conditionsEdited(QStringLiteral("userCooldown")); });
	c.form->addRow(formLabel(QStringLiteral("Cooldown"), c.frame), m_cooldown);
	c.form->addRow(formLabel(QStringLiteral("Per viewer"), c.frame), m_userCooldown);
	return c.frame;
}

// --- opening and leaving rules ---------------------------------------------------------------------

Rule RuleFlow::blankRule() const
{
	Rule r;
	r.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
	r.trigger.kind = QStringLiteral("follow");
	return r;
}

bool RuleFlow::isDirty() const
{
	if (m_stack->currentIndex() != 1)
		return false;
	return shapeJson(m_draft) != shapeJson(m_baseline);
}

bool RuleFlow::openRule(const QString &id)
{
	const auto found = m_engine->rule(id);
	if (!found)
		return false;
	if (m_stack->currentIndex() == 1 && !m_isNew && m_draft.id == id) {
		refreshRail();
		return true;
	}
	if (!settleChanges())
		return false;
	load(*found, false);
	return true;
}

bool RuleFlow::newRule()
{
	if (m_engine->readOnly()) {
		showError(this, QStringLiteral("Rules can't be changed"), m_engine->loadProblem());
		return false;
	}
	if (!settleChanges())
		return false;
	load(blankRule(), true);
	m_name->setFocus(Qt::OtherFocusReason);
	return true;
}

bool RuleFlow::settleChanges()
{
	if (!isDirty())
		return true;
	const QStringList blockers = checkRuleShape(m_draft);
	switch (askSettle(this, m_draft.name, m_isNew, blockers)) {
	case Settle::Save: {
		QString why;
		if (save(&why))
			return true;
		showError(this, QStringLiteral("Rule not saved"), why);
		return false;
	}
	case Settle::Discard:
		if (m_isNew) {
			clearEditor();
		} else {
			const bool enabled = m_draft.enabled;
			m_draft = m_baseline;
			m_draft.enabled = enabled;
			m_committed = m_draft;
			m_undo.clear();
			m_redo.clear();
			m_note.clear();
			rebuild();
		}
		return true;
	case Settle::Keep:
		break;
	}
	return false;
}

void RuleFlow::load(const Rule &rule, bool isNew)
{
	m_draft = rule;
	m_baseline = rule;
	m_committed = rule;
	m_isNew = isNew;
	m_undo.clear();
	m_redo.clear();
	m_lastField.clear();
	m_note.clear();
	m_traceEntry.reset();
	m_tracedDraft = QJsonObject();
	m_traceWaiting = false;
	m_traceRefused.clear();
	m_stack->setCurrentIndex(1);
	rebuild();
	m_scroll->verticalScrollBar()->setValue(0);
	refreshRail();
	emit currentChanged(m_draft.id);
}

void RuleFlow::clearEditor()
{
	m_draft = Rule();
	m_baseline = m_draft;
	m_committed = m_draft;
	m_isNew = false;
	m_undo.clear();
	m_redo.clear();
	m_note.clear();
	m_traceEntry.reset();
	m_traceWaiting = false;
	m_traceRefused.clear();
	m_stack->setCurrentIndex(0);
	if (m_wasDirty) {
		m_wasDirty = false;
		emit dirtyChanged(false);
	}
	refreshRail();
	emit currentChanged(QString());
}

void RuleFlow::rebuild()
{
	m_loading = true;
	m_name->setText(m_draft.name);
	m_enabled->setChecked(m_draft.enabled);
	m_triggerBox->setCurrentIndex(std::max(0, indexOfData(m_triggerBox, m_draft.trigger.kind)));
	ruleedit::fillRewards(m_rewardBox, m_rewards, m_draft.trigger);
	m_commandEdit->setText(m_draft.trigger.command.isEmpty() ? QString() : QLatin1Char('!') + m_draft.trigger.command);
	m_amount->setValue(m_draft.when.minAmount);
	ruleedit::fillRoles(m_role, m_draft.when.minRole);
	ruleedit::fillScenes(m_sceneBox, m_draft.when.sceneUuid, true, m_draft.when.sceneName);
	m_cooldown->setValue(m_draft.when.cooldownSec);
	m_userCooldown->setValue(m_draft.when.userCooldownSec);
	const bool editable = !m_engine->readOnly();
	m_name->setReadOnly(!editable);
	m_triggerCard->setEnabled(editable);
	m_conditionsCard->setEnabled(editable);
	m_loading = false;
	applyTriggerRows();
	rebuildActions();
	refreshDerived();
}

void RuleFlow::applyTriggerRows()
{
	const QString k = m_draft.trigger.kind;
	const bool isCommand = k == QLatin1String("command");
	const bool isReward = k == QLatin1String("redemption");
	const bool amount = triggerHasAmount(k);
	m_triggerForm->setRowVisible(m_rewardRow, isReward);
	m_triggerForm->setRowVisible(m_commandEdit, isCommand);
	m_conditionsForm->setRowVisible(m_amount, amount);
	m_conditionsForm->setRowVisible(m_role, isCommand);
	if (amount) {
		const QSignalBlocker block(m_amount);
		m_amount->setSuffix(QLatin1Char(' ') + amountLabel(k));
	}
	if (!isReward)
		return;
	const QString id = m_draft.trigger.rewardId;
	if (id.isEmpty()) {
		m_rewardId->setText(QStringLiteral("Any reward: the rule runs for every redemption."));
		m_rewardOwner->hide();
		return;
	}
	m_rewardId->setText(QStringLiteral("Reward ID %1. Twitch fixes it; the title can change.").arg(id));
	const auto r = m_rewards ? m_rewards->reward(id) : std::nullopt;
	if (r) {
		m_rewardOwner->setText(r->manageable ? QStringLiteral("Created by Spindle Studio: it can mark redemptions "
								      "fulfilled or refund them.")
						     : QStringLiteral("Created elsewhere: Studio can react to it, but only "
								      "the app that created it can complete its redemptions."));
		setTone(m_rewardOwner, QString());
	} else if (m_rewards && m_rewards->known()) {
		m_rewardOwner->setText(QStringLiteral("Not in the channel's current rewards."));
		setTone(m_rewardOwner, QStringLiteral("warn"));
	} else {
		m_rewardOwner->setText(QStringLiteral("Refresh Channel points to see who created it."));
		setTone(m_rewardOwner, QString());
	}
	m_rewardOwner->show();
}

// --- editing ---------------------------------------------------------------------------------------

void RuleFlow::commit(const QString &field)
{
	if (shapeJson(m_draft) == shapeJson(m_committed))
		return;
	const bool merge = !field.startsWith(QLatin1String("struct:")) && field == m_lastField && m_lastEdit.isValid() &&
			   m_lastEdit.elapsed() < kMergeMs && !m_undo.isEmpty();
	if (!merge) {
		m_undo.append(m_committed);
		if (m_undo.size() > kUndoLimit)
			m_undo.removeFirst();
	}
	m_committed = m_draft;
	m_redo.clear();
	m_lastField = field;
	m_lastEdit.restart();
}

void RuleFlow::setName(const QString &name)
{
	m_name->setText(name); // textChanged records the edit
}

void RuleFlow::setTrigger(const QString &kind)
{
	const int i = indexOfData(m_triggerBox, kind);
	if (i >= 0)
		m_triggerBox->setCurrentIndex(i);
}

void RuleFlow::triggerEdited(const QString &field)
{
	if (m_loading)
		return;
	// The same rules as the List view's rule dialog (RuleDialog::triggerEdited).
	m_draft.trigger.kind = m_triggerBox->currentData().toString();
	const QString k = m_draft.trigger.kind;
	const bool isCommand = k == QLatin1String("command");
	if (k == QLatin1String("redemption")) {
		m_draft.trigger.rewardId = m_rewardBox->currentData().toString();
		const auto r = m_rewards ? m_rewards->reward(m_draft.trigger.rewardId) : std::nullopt;
		if (r)
			m_draft.trigger.rewardTitle = r->title;
		else if (m_draft.trigger.rewardId.isEmpty())
			m_draft.trigger.rewardTitle.clear();
	}
	if (isCommand)
		m_draft.trigger.command = normaliseCommand(m_commandEdit->text());
	// Conditions that do not apply to this trigger are not kept.
	m_draft.when.minAmount = triggerHasAmount(k) ? m_amount->value() : 0;
	m_draft.when.minRole = isCommand ? m_role->currentData().toString() : QStringLiteral("viewer");
	applyTriggerRows();
	commit(field);
	refreshDerived();
}

void RuleFlow::conditionsEdited(const QString &field)
{
	if (m_loading)
		return;
	// The same rules as RuleDialog::conditionsEdited.
	m_draft.when.minAmount = triggerHasAmount(m_draft.trigger.kind) ? m_amount->value() : 0;
	m_draft.when.minRole = m_draft.isCommand() ? m_role->currentData().toString() : QStringLiteral("viewer");
	m_draft.when.sceneUuid = m_sceneBox->currentData().toString();
	m_draft.when.sceneName = m_draft.when.sceneUuid.isEmpty() ? QString() : ruleedit::pickedName(m_sceneBox);
	m_draft.when.cooldownSec = m_cooldown->value();
	m_draft.when.userCooldownSec = m_userCooldown->value();
	commit(field);
	refreshDerived();
}

Action RuleFlow::defaultAction(const QString &type) const
{
	// What the List view's dialog resolves for a new action: the first scene,
	// the first source of the first scene, the follow alert, two seconds.
	Action a;
	a.type = type;
	Studio *s = studioNow();
	const QVector<engine::SceneInfo> scenes = s && s->engine() ? s->engine()->scenes() : QVector<engine::SceneInfo>();
	if (type == kActAlert) {
		a.alertKind = QStringLiteral("follow");
	} else if (type == kActScene || type == kActSource) {
		if (!scenes.isEmpty()) {
			a.sceneUuid = scenes.first().uuid;
			a.sceneName = scenes.first().name;
		}
		if (type == kActSource && !a.sceneUuid.isEmpty()) {
			const auto items = s->engine()->sceneItems(a.sceneUuid);
			if (!items.isEmpty()) {
				a.itemId = items.first().id;
				a.itemName = items.first().name;
			}
		}
	} else if (type == kActWait) {
		a.durationMs = 2000;
	} else if (type == kActReply) {
		a.text = QStringLiteral("Thanks {user}!");
	} else if (type == kActRedemption) {
		a.status = QStringLiteral("fulfill");
	}
	return a;
}

void RuleFlow::addAction(const QString &type)
{
	if (m_stack->currentIndex() != 1 || m_draft.actions.size() >= kMaxActions || m_engine->readOnly())
		return;
	// The redemption status is the outcome: it always goes last.
	int at = int(m_draft.actions.size());
	if (type != kActRedemption && !m_draft.actions.isEmpty() && m_draft.actions.last().type == kActRedemption)
		at = int(m_draft.actions.size()) - 1;
	m_draft.actions.insert(at, defaultAction(type));
	commit(QStringLiteral("struct:add"));
	rebuildActions();
	refreshDerived();
	focusCard(at, nullptr);
}

void RuleFlow::moveAction(int from, int to)
{
	const int n = int(m_draft.actions.size());
	if (from < 0 || from >= n || to < 0 || to >= n || from == to)
		return;
	m_draft.actions.move(from, to);
	commit(QStringLiteral("struct:move"));
	rebuildActions();
	refreshDerived();
}

void RuleFlow::removeAction(int index)
{
	if (index < 0 || index >= m_draft.actions.size())
		return;
	m_draft.actions.removeAt(index);
	commit(QStringLiteral("struct:remove"));
	rebuildActions();
	refreshDerived();
	if (m_draft.actions.isEmpty())
		m_addAction->setFocus(Qt::OtherFocusReason);
	else
		focusCard(std::min(index, int(m_draft.actions.size()) - 1), "FlowRemove");
}

void RuleFlow::actionEdited(int index, const QString &field)
{
	if (index < 0 || index >= m_draft.actions.size() || index >= m_cards.size())
		return;
	const Action &a = m_draft.actions.at(index);
	m_cardSummary[index]->setText(describeAction(a));
	m_cards[index]->setAccessibleName(
		QStringLiteral("Action %1 of %2: %3").arg(index + 1).arg(m_draft.actions.size()).arg(describeAction(a)));
	commit(QStringLiteral("action%1.%2").arg(index).arg(field));
	refreshDerived();
}

namespace {
// Where the keyboard focus was among the action cards, to put it back after
// the cards are rebuilt (undo, redo, revert).
struct FocusMemo {
	int card = -1;
	QString name;
};

FocusMemo rememberFocus(const QVector<QFrame *> &cards)
{
	QWidget *f = QApplication::focusWidget();
	for (int i = 0; f && i < cards.size(); ++i)
		if (cards.at(i)->isAncestorOf(f))
			return {i, f->accessibleName()};
	return {};
}
} // namespace

void RuleFlow::restoreFocus(int card, const QString &name)
{
	if (card < 0 || m_cards.isEmpty())
		return;
	const int i = std::min(card, int(m_cards.size()) - 1);
	for (QWidget *w : m_cards.at(i)->findChildren<QWidget *>())
		if (!name.isEmpty() && w->accessibleName() == name && w->isEnabled()) {
			w->setFocus(Qt::OtherFocusReason);
			return;
		}
	focusCard(i, nullptr);
}

bool RuleFlow::undo()
{
	if (m_undo.isEmpty() || m_stack->currentIndex() != 1)
		return false;
	const FocusMemo focus = rememberFocus(m_cards);
	const bool enabled = m_draft.enabled; // the switch acts at once; undo leaves it
	m_redo.append(m_draft);
	m_draft = m_undo.takeLast();
	m_draft.enabled = enabled;
	m_committed = m_draft;
	m_lastField.clear();
	rebuild();
	restoreFocus(focus.card, focus.name);
	return true;
}

bool RuleFlow::redo()
{
	if (m_redo.isEmpty() || m_stack->currentIndex() != 1)
		return false;
	const FocusMemo focus = rememberFocus(m_cards);
	const bool enabled = m_draft.enabled;
	m_undo.append(m_draft);
	m_draft = m_redo.takeLast();
	m_draft.enabled = enabled;
	m_committed = m_draft;
	m_lastField.clear();
	rebuild();
	restoreFocus(focus.card, focus.name);
	return true;
}

void RuleFlow::revert()
{
	if (!isDirty())
		return;
	// Undoable: Revert is one more step back.
	const bool enabled = m_draft.enabled;
	m_undo.append(m_draft);
	if (m_undo.size() > kUndoLimit)
		m_undo.removeFirst();
	m_redo.clear();
	const FocusMemo focus = rememberFocus(m_cards);
	m_draft = m_baseline;
	m_draft.enabled = enabled;
	m_committed = m_draft;
	m_lastField.clear();
	rebuild();
	restoreFocus(focus.card, focus.name);
}

bool RuleFlow::save(QString *why)
{
	auto no = [why](const QString &w) {
		if (why)
			*why = w;
		return false;
	};
	if (m_stack->currentIndex() != 1)
		return no(QStringLiteral("No rule is open."));
	if (m_engine->readOnly())
		return no(m_engine->loadProblem());
	Rule r = m_draft;
	// On/off is not part of Save: a new rule is saved turned off, a saved
	// one keeps the switch as it is now.
	const auto before = m_isNew ? std::nullopt : m_engine->rule(r.id);
	r.enabled = before ? before->enabled : false;
	QString w;
	QString id;
	m_saving = true;
	const bool ok = m_engine->saveRule(r, &w, &id);
	m_saving = false;
	if (!ok) {
		refreshDerived();
		return no(w);
	}
	const bool wasNew = m_isNew;
	if (const auto saved = m_engine->rule(id)) {
		m_draft = *saved;
		m_baseline = *saved;
		m_committed = *saved;
	}
	m_isNew = false;
	m_note = m_draft.isCommand() ? QStringLiteral("Saved as a chat command: it is listed on the Chat commands tab.")
				     : QString();
	m_lastField.clear();
	if (m_name->text() != m_draft.name) {
		m_loading = true;
		m_name->setText(m_draft.name); // the engine tidies spaces
		m_loading = false;
	}
	refreshRail();
	refreshDerived();
	if (wasNew)
		emit currentChanged(m_draft.id);
	return true;
}

// --- the engine and the rail -----------------------------------------------------------------------

void RuleFlow::engineRulesChanged()
{
	if (m_saving) {
		refreshRail();
		return;
	}
	if (m_stack->currentIndex() == 1 && !m_isNew) {
		const auto saved = m_engine->rule(m_draft.id);
		if (!saved) {
			if (isDirty()) {
				// Keep the owner's work: it can be saved again as a new rule.
				m_isNew = true;
				m_baseline = blankRule();
				m_baseline.id = m_draft.id;
				m_note = QStringLiteral("This rule was deleted elsewhere. Save to keep your version as a new rule, "
							"or choose another rule to let it go.");
			} else {
				clearEditor();
				return;
			}
		} else {
			const bool dirty = isDirty();
			m_draft.enabled = saved->enabled;
			m_baseline.enabled = saved->enabled;
			m_committed.enabled = saved->enabled;
			if (shapeJson(*saved) != shapeJson(m_baseline)) {
				if (!dirty) {
					m_draft = *saved;
					m_baseline = *saved;
					m_committed = *saved;
					m_undo.clear();
					m_redo.clear();
					m_note = QStringLiteral("Reloaded: the rule was changed elsewhere.");
					rebuild();
				} else {
					m_baseline = *saved;
					m_note = QStringLiteral("This rule was changed elsewhere. Save keeps your version; Revert "
								"loads the saved one.");
				}
			}
			const QSignalBlocker block(m_enabled);
			m_enabled->setChecked(m_draft.enabled);
		}
	}
	refreshRail();
	refreshDerived();
}

void RuleFlow::refreshRail()
{
	m_railFilling = true;
	const int scroll = m_rail->verticalScrollBar()->value();
	m_rail->clear();
	const bool open = m_stack->currentIndex() == 1;
	const bool dirty = open && isDirty();
	QListWidgetItem *current = nullptr;
	int count = 0;
	auto actionCount = [](const Rule &r) {
		return r.actions.size() == 1 ? QStringLiteral("1 action")
					     : QStringLiteral("%1 actions").arg(r.actions.size());
	};
	for (const Rule &r : m_engine->rules()) {
		if (r.isCommand() && !(open && r.id == m_draft.id))
			continue;
		++count;
		const QString name = r.name.isEmpty() ? QStringLiteral("(no name)") : r.name;
		auto *it = new QListWidgetItem(name, m_rail);
		QString tone, tip;
		QString status = m_status ? m_status(r, &tone, &tip)
					  : (r.enabled ? QStringLiteral("Turned on") : QStringLiteral("Turned off"));
		if (open && !m_isNew && r.id == m_draft.id && dirty) {
			status = QStringLiteral("Unsaved changes");
			tone = QStringLiteral("warn");
		}
		const QString summary = describeTrigger(r) + QStringLiteral(" · ") + actionCount(r);
		it->setData(kIdRole, r.id);
		it->setData(kSummaryRole, summary);
		it->setData(kStatusRole, status);
		it->setData(kToneRole, tone);
		it->setData(kOffRole, !r.enabled);
		it->setToolTip(QStringLiteral("%1\n%2\n%3").arg(name, summary, tip.isEmpty() ? status : tip));
		it->setData(Qt::AccessibleTextRole, QStringLiteral("%1. %2. %3.").arg(name, summary, status));
		if (open && !m_isNew && r.id == m_draft.id)
			current = it;
	}
	if (open && m_isNew) {
		auto *it = new QListWidgetItem(m_rail);
		it->setData(kNewRole, true);
		it->setData(kIdRole, m_draft.id);
		it->setData(kStatusRole, QStringLiteral("Not saved"));
		it->setData(kToneRole, QStringLiteral("warn"));
		current = it;
	}
	m_railCount->setText(count == 0 ? QString() : QString::number(count));
	if (current)
		m_rail->setCurrentItem(current);
	else
		m_rail->setCurrentRow(-1);
	m_rail->verticalScrollBar()->setValue(scroll);
	if (current)
		m_rail->scrollToItem(current);
	m_railFilling = false;
	syncNewRailItem();
	m_empty->setText(count == 0 ? QStringLiteral("No rules yet.\nMake a new rule or add a starter. Rules are saved "
						     "turned off until you turn them on.")
				    : QStringLiteral("Choose a rule to see its steps, or make a new rule."));
}

void RuleFlow::syncNewRailItem()
{
	if (!m_isNew)
		return;
	for (int i = 0; i < m_rail->count(); ++i) {
		QListWidgetItem *it = m_rail->item(i);
		if (!it->data(kNewRole).toBool())
			continue;
		const QString name = m_draft.name.trimmed().isEmpty() ? QStringLiteral("New rule") : m_draft.name;
		const QString summary = describeTrigger(m_draft) + QStringLiteral(" · ") +
					(m_draft.actions.size() == 1 ? QStringLiteral("1 action")
								     : QStringLiteral("%1 actions").arg(m_draft.actions.size()));
		it->setText(name);
		it->setData(kSummaryRole, summary);
		it->setToolTip(QStringLiteral("%1\n%2\nNot saved").arg(name, summary));
		it->setData(Qt::AccessibleTextRole, QStringLiteral("%1. %2. Not saved.").arg(name, summary));
	}
}

// --- action cards ----------------------------------------------------------------------------------

void RuleFlow::rebuildActions()
{
	while (QLayoutItem *item = m_actionsLay->takeAt(0)) {
		if (QWidget *w = item->widget()) {
			// Possibly the sender of the click being handled: deleted later.
			w->hide();
			w->deleteLater();
		}
		delete item;
	}
	m_cards.clear();
	m_cardTrace.clear();
	m_cardSummary.clear();
	m_cardPreview.clear();
	for (int i = 0; i < m_draft.actions.size(); ++i) {
		if (i > 0)
			m_actionsLay->addWidget(new Connector(m_actionsBox));
		m_actionsLay->addWidget(makeActionCard(i));
	}
	m_addConnector->setVisible(!m_draft.actions.isEmpty());
	m_dropLine->raise();
	refreshTrace();
}

QFrame *RuleFlow::makeActionCard(int i)
{
	const Action a = m_draft.actions.at(i);
	const int n = int(m_draft.actions.size());
	const bool editable = !m_engine->readOnly();
	Card c = makeCard(m_actionsBox, actionIcon(a.type), actionLabel(a.type));
	QFrame *card = c.frame;
	card->setProperty("flowIndex", i);
	card->setAccessibleName(QStringLiteral("Action %1 of %2: %3").arg(i + 1).arg(n).arg(describeAction(a)));
	c.summary->setText(describeAction(a));

	auto *lead = new QVBoxLayout(c.lead);
	lead->setContentsMargins(0, 0, 0, 0);
	lead->setSpacing(6);
	auto *step = new QLabel(QString::number(i + 1), c.lead);
	step->setObjectName(QStringLiteral("FlowStep"));
	step->setAlignment(Qt::AlignCenter);
	step->setFixedSize(kLeadWidth, kLeadWidth);
	lead->addWidget(step, 0, Qt::AlignHCenter);
	auto *grip = new QLabel(c.lead);
	grip->setObjectName(QStringLiteral("FlowGrip"));
	grip->setPixmap(icon(QStringLiteral("grip"), theme::text2).pixmap(QSize(16, 16)));
	grip->setAlignment(Qt::AlignCenter);
	grip->setFixedSize(kLeadWidth, kLeadWidth);
	grip->setCursor(Qt::OpenHandCursor);
	grip->setToolTip(QStringLiteral("Drag to reorder. With the keyboard: Ctrl+Up and Ctrl+Down, or the arrow buttons."));
	grip->setAccessibleName(QStringLiteral("Drag handle for action %1").arg(i + 1));
	grip->setProperty("flowGrip", i);
	grip->installEventFilter(this);
	grip->setVisible(n > 1 && editable);
	lead->addWidget(grip, 0, Qt::AlignHCenter);
	lead->addStretch(1);

	auto *badge = chip(QString(), QString(), card);
	badge->setObjectName(QStringLiteral("FlowTrace"));
	badge->hide();
	c.head->addWidget(badge, 0, Qt::AlignTop);
	auto *up = toolButton(QStringLiteral("up"), QStringLiteral("Move up (Ctrl+Up)"), card);
	up->setObjectName(QStringLiteral("FlowUp"));
	up->setAccessibleName(QStringLiteral("Move action %1 up").arg(i + 1));
	up->setEnabled(editable && i > 0);
	auto *down = toolButton(QStringLiteral("down"), QStringLiteral("Move down (Ctrl+Down)"), card);
	down->setObjectName(QStringLiteral("FlowDown"));
	down->setAccessibleName(QStringLiteral("Move action %1 down").arg(i + 1));
	down->setEnabled(editable && i + 1 < n);
	auto *remove = toolButton(QStringLiteral("trash"), QStringLiteral("Remove this action (Ctrl+Z brings it back)"), card);
	remove->setObjectName(QStringLiteral("FlowRemove"));
	remove->setAccessibleName(QStringLiteral("Remove action %1").arg(i + 1));
	remove->setEnabled(editable);
	c.head->addWidget(up, 0, Qt::AlignTop);
	c.head->addWidget(down, 0, Qt::AlignTop);
	c.head->addWidget(remove, 0, Qt::AlignTop);
	connect(up, &QToolButton::clicked, this, [this, i]() {
		moveAction(i, i - 1);
		focusCard(i - 1, "FlowUp");
	});
	connect(down, &QToolButton::clicked, this, [this, i]() {
		moveAction(i, i + 1);
		focusCard(i + 1, "FlowDown");
	});
	connect(remove, &QToolButton::clicked, this, [this, i]() { removeAction(i); });
	if (editable) {
		auto *moveUp = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Up), card);
		moveUp->setContext(Qt::WidgetWithChildrenShortcut);
		connect(moveUp, &QShortcut::activated, this, [this, i]() {
			if (i <= 0)
				return;
			moveAction(i, i - 1);
			focusCard(i - 1, "FlowUp");
		});
		auto *moveDown = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Down), card);
		moveDown->setContext(Qt::WidgetWithChildrenShortcut);
		connect(moveDown, &QShortcut::activated, this, [this, i]() {
			if (i + 1 >= m_draft.actions.size())
				return;
			moveAction(i, i + 1);
			focusCard(i + 1, "FlowDown");
		});
	}

	QLabel *preview = nullptr;
	QFormLayout *f = c.form;
	if (a.type == kActAlert) {
		auto *box = new QComboBox(card);
		for (const QString &k : alerts::alertKindKeys())
			box->addItem(alerts::alertKindLabel(k), k);
		if (indexOfData(box, a.alertKind) < 0) {
			if (a.alertKind.isEmpty())
				box->insertItem(0, QStringLiteral("Choose an alert…"), QString());
			else
				box->addItem(QStringLiteral("%1 (no such alert)").arg(a.alertKind), a.alertKind);
		}
		box->setCurrentIndex(std::max(0, indexOfData(box, a.alertKind)));
		box->setAccessibleName(QStringLiteral("Alert to play"));
		f->addRow(formLabel(QStringLiteral("Alert"), card), box);
		f->addRow(new QLabel(card), hintLabel(QStringLiteral("Plays the clip mapped on the Alerts page, with the "
								     "viewer's name, after any alert already playing."),
							      card));
		connect(box, &QComboBox::currentIndexChanged, this, [this, i, box]() {
			if (m_loading)
				return;
			m_draft.actions[i].alertKind = box->currentData().toString();
			actionEdited(i, QStringLiteral("alert"));
		});
	} else if (a.type == kActScene) {
		auto *box = new QComboBox(card);
		ruleedit::fillScenes(box, a.sceneUuid, false, a.sceneName);
		if (a.sceneUuid.isEmpty()) {
			box->insertItem(0, QStringLiteral("Choose a scene…"), QString());
			box->setCurrentIndex(0);
		}
		box->setAccessibleName(QStringLiteral("Scene to switch to"));
		f->addRow(formLabel(QStringLiteral("Scene"), card), box);
		connect(box, &QComboBox::currentIndexChanged, this, [this, i, box]() {
			if (m_loading)
				return;
			Action &x = m_draft.actions[i];
			x.sceneUuid = box->currentData().toString();
			x.sceneName = x.sceneUuid.isEmpty() ? QString() : ruleedit::pickedName(box);
			actionEdited(i, QStringLiteral("scene"));
		});
	} else if (a.type == kActSource) {
		auto *sceneBox = new QComboBox(card);
		ruleedit::fillScenes(sceneBox, a.sceneUuid, false, a.sceneName);
		if (a.sceneUuid.isEmpty()) {
			sceneBox->insertItem(0, QStringLiteral("Choose a scene…"), QString());
			sceneBox->setCurrentIndex(0);
		}
		sceneBox->setAccessibleName(QStringLiteral("Scene of the source"));
		auto *sourceBox = new QComboBox(card);
		ruleedit::fillSources(sourceBox, a.sceneUuid, a.itemId, a.itemName);
		if (a.itemId == 0) {
			sourceBox->insertItem(0, QStringLiteral("Choose a source…"), QVariant::fromValue<qlonglong>(0));
			sourceBox->setCurrentIndex(0);
		}
		sourceBox->setAccessibleName(QStringLiteral("Source to show or hide"));
		auto *visibility = new QComboBox(card);
		visibility->addItem(QStringLiteral("Show it"), true);
		visibility->addItem(QStringLiteral("Hide it"), false);
		visibility->setCurrentIndex(a.visible ? 0 : 1);
		visibility->setAccessibleName(QStringLiteral("Show or hide"));
		compact(visibility, 140);
		auto *showFor = new QSpinBox(card);
		showFor->setRange(0, kMaxShowMs / 1000);
		showFor->setSuffix(QStringLiteral(" s"));
		showFor->setSpecialValueText(QStringLiteral("Leave it so"));
		showFor->setValue(a.durationMs / 1000);
		showFor->setAccessibleName(QStringLiteral("Put back after"));
		compact(showFor, 140);
		f->addRow(formLabel(QStringLiteral("In scene"), card), sceneBox);
		f->addRow(formLabel(QStringLiteral("Source"), card), sourceBox);
		f->addRow(formLabel(QStringLiteral("Do"), card), visibility);
		f->addRow(formLabel(QStringLiteral("Put back after"), card), showFor);
		connect(sceneBox, &QComboBox::currentIndexChanged, this, [this, i, sceneBox, sourceBox]() {
			if (m_loading)
				return;
			Action &x = m_draft.actions[i];
			x.sceneUuid = sceneBox->currentData().toString();
			x.sceneName = x.sceneUuid.isEmpty() ? QString() : ruleedit::pickedName(sceneBox);
			// As the dialog does: the scene's first source.
			ruleedit::fillSources(sourceBox, x.sceneUuid, 0);
			x.itemId = sourceBox->currentData().toLongLong();
			x.itemName = x.itemId == 0 ? QString() : ruleedit::pickedName(sourceBox);
			actionEdited(i, QStringLiteral("sourceScene"));
		});
		connect(sourceBox, &QComboBox::currentIndexChanged, this, [this, i, sourceBox]() {
			if (m_loading)
				return;
			Action &x = m_draft.actions[i];
			x.itemId = sourceBox->currentData().toLongLong();
			x.itemName = x.itemId == 0 ? QString() : ruleedit::pickedName(sourceBox);
			actionEdited(i, QStringLiteral("source"));
		});
		connect(visibility, &QComboBox::currentIndexChanged, this, [this, i, visibility]() {
			if (m_loading)
				return;
			m_draft.actions[i].visible = visibility->currentData().toBool();
			actionEdited(i, QStringLiteral("visible"));
		});
		connect(showFor, &QSpinBox::valueChanged, this, [this, i](int v) {
			if (m_loading)
				return;
			m_draft.actions[i].durationMs = v * 1000;
			actionEdited(i, QStringLiteral("showFor"));
		});
	} else if (a.type == kActWait) {
		auto *wait = new QDoubleSpinBox(card);
		wait->setRange(0.1, kMaxWaitMs / 1000.0);
		wait->setDecimals(1);
		wait->setSingleStep(0.5);
		wait->setSuffix(QStringLiteral(" s"));
		wait->setValue(std::max(100, a.durationMs) / 1000.0);
		wait->setAccessibleName(QStringLiteral("Wait, in seconds"));
		compact(wait, 130);
		f->addRow(formLabel(QStringLiteral("Wait"), card), wait);
		connect(wait, &QDoubleSpinBox::valueChanged, this, [this, i](double v) {
			if (m_loading)
				return;
			m_draft.actions[i].durationMs = qRound(v * 1000);
			actionEdited(i, QStringLiteral("wait"));
		});
	} else if (a.type == kActReply) {
		auto *edit = new QLineEdit(a.text, card);
		edit->setMaxLength(kMaxTemplateChars);
		edit->setPlaceholderText(QStringLiteral("Thanks {user}!"));
		edit->setAccessibleName(QStringLiteral("Bot reply"));
		f->addRow(formLabel(QStringLiteral("Bot says"), card), edit);
		preview = hintLabel(ruleedit::templatePreview(a.text, m_draft), card);
		f->addRow(new QLabel(card), preview);
		f->addRow(new QLabel(card), hintLabel(QStringLiteral("Sent by the bot account, which has to be connected. "
								     "TEST events and traces never send it."),
						      card));
		connect(edit, &QLineEdit::textChanged, this, [this, i](const QString &t) {
			if (m_loading)
				return;
			m_draft.actions[i].text = t;
			actionEdited(i, QStringLiteral("reply"));
		});
	} else if (a.type == kActRedemption) {
		auto *status = new QComboBox(card);
		status->addItem(QStringLiteral("Mark it fulfilled"), QStringLiteral("fulfill"));
		status->addItem(QStringLiteral("Refund the points"), QStringLiteral("cancel"));
		status->setCurrentIndex(a.status == QLatin1String("cancel") ? 1 : 0);
		status->setAccessibleName(QStringLiteral("Redemption status"));
		f->addRow(formLabel(QStringLiteral("Redemption"), card), status);
		f->addRow(new QLabel(card), hintLabel(QStringLiteral("Runs only after every action before it worked. If one "
								     "failed, the redemption stays in Twitch's queue for "
								     "you. Only for a reward Spindle Studio created."),
						      card));
		connect(status, &QComboBox::currentIndexChanged, this, [this, i, status]() {
			if (m_loading)
				return;
			m_draft.actions[i].status = status->currentData().toString();
			actionEdited(i, QStringLiteral("status"));
		});
	}
	for (QWidget *w : card->findChildren<QWidget *>())
		if (qobject_cast<QComboBox *>(w) || qobject_cast<QAbstractSpinBox *>(w) || qobject_cast<QLineEdit *>(w))
			w->setEnabled(editable);

	m_cards.append(card);
	m_cardTrace.append(badge);
	m_cardSummary.append(c.summary);
	m_cardPreview.append(preview);
	return card;
}

void RuleFlow::focusCard(int index, const char *control)
{
	if (index < 0 || index >= m_cards.size())
		return;
	QFrame *card = m_cards.at(index);
	QWidget *target = nullptr;
	if (control) {
		auto *w = card->findChild<QWidget *>(QLatin1String(control));
		if (w && w->isEnabled())
			target = w;
		// At the top or the bottom, the other move button.
		const char *other = qstrcmp(control, "FlowUp") == 0     ? "FlowDown"
				    : qstrcmp(control, "FlowDown") == 0 ? "FlowUp"
									: nullptr;
		if (!target && other) {
			auto *o = card->findChild<QWidget *>(QLatin1String(other));
			if (o && o->isEnabled())
				target = o;
		}
	}
	if (!target)
		for (QWidget *w : card->findChildren<QWidget *>())
			if (w->isEnabled() && w->focusPolicy() & Qt::TabFocus &&
			    (qobject_cast<QComboBox *>(w) || qobject_cast<QAbstractSpinBox *>(w) ||
			     qobject_cast<QLineEdit *>(w))) {
				target = w;
				break;
			}
	if (!target)
		target = card->findChild<QWidget *>(QStringLiteral("FlowRemove"));
	if (target)
		target->setFocus(Qt::OtherFocusReason);
	// After the new cards are laid out.
	QPointer<QFrame> guard(card);
	QTimer::singleShot(0, this, [this, guard]() {
		if (guard)
			m_scroll->ensureWidgetVisible(guard, 0, 40);
	});
}

// --- derived state ---------------------------------------------------------------------------------

void RuleFlow::refreshDerived()
{
	if (m_stack->currentIndex() != 1)
		return;
	const bool dirty = isDirty();
	const bool editable = !m_engine->readOnly();
	const QStringList shape = checkRuleShape(m_draft);
	QStringList all = m_engine->problems(m_draft);
	if (m_draft.writesTwitch() && !m_draft.isCommand() && m_draft.trigger.kind == QLatin1String("manual"))
		all << QStringLiteral("Run tests never write to Twitch, so this rule's bot reply is only traced.");
	all.removeDuplicates();
	if (all.isEmpty()) {
		m_problems->setText(QStringLiteral("Checks pass: nothing is missing."));
		setTone(m_problems, QStringLiteral("ok"));
	} else {
		m_problems->setText(all.join(QLatin1Char('\n')));
		setTone(m_problems, shape.isEmpty() ? QStringLiteral("warn") : QStringLiteral("error"));
	}
	m_problems->setAccessibleName(shape.isEmpty() ? QStringLiteral("Checks") : QStringLiteral("Problems to fix"));

	m_save->setEnabled(editable && dirty && shape.isEmpty());
	m_save->setToolTip(!shape.isEmpty() ? QStringLiteral("Fix the problems below first.")
					    : QStringLiteral("Save the rule (Ctrl+S)"));
	m_revert->setEnabled(dirty);
	m_undoButton->setEnabled(canUndo());
	m_redoButton->setEnabled(canRedo());
	m_trace->setEnabled(shape.isEmpty() && !m_traceWaiting);
	m_trace->setToolTip(shape.isEmpty()
				    ? QStringLiteral("Runs this rule, saved or not, as a TEST dry run: each step shows what "
						     "it would do. Nothing happens on stream or on Twitch, even when armed.")
				    : QStringLiteral("Fix the problems below first."));
	m_dirtyChip->setVisible(dirty);
	placeCommandBar();

	QString tone, tip;
	QString status;
	if (m_isNew) {
		status = QStringLiteral("Not saved");
		tone = QStringLiteral("warn");
		tip = QStringLiteral("New rules are saved turned off.");
	} else if (const auto saved = m_engine->rule(m_draft.id)) {
		status = m_status ? m_status(*saved, &tone, &tip)
				  : (saved->enabled ? QStringLiteral("Turned on") : QStringLiteral("Turned off"));
	}
	m_statusChip->setText(status);
	m_statusChip->setToolTip(tip.isEmpty() ? status : tip);
	m_statusChip->setProperty("tone", chipTone(tone));
	repolish(m_statusChip);
	m_statusChip->setVisible(!status.isEmpty());

	{
		const QSignalBlocker block(m_enabled);
		m_enabled->setChecked(m_draft.enabled);
	}
	m_enabled->setEnabled(!m_isNew && editable);
	m_enabled->setToolTip(m_isNew ? QStringLiteral("Save the rule first. New rules are saved turned off.")
				      : QStringLiteral("Turns the saved rule on or off at once. Unsaved changes are not "
						       "part of it until you save."));

	// What it changes, what it needs, and what Save would do now.
	QStringList stream;
	QStringList twitch;
	for (const Action &a : m_draft.actions) {
		if (actionAffectsBroadcast(a.type))
			stream << describeAction(a);
		if (a.type == kActReply)
			twitch << QStringLiteral("a bot reply in chat (needs the bot account connected)");
		if (a.type == kActRedemption)
			twitch << QStringLiteral("the redemption's status (only for a reward Spindle Studio created)");
	}
	twitch.removeDuplicates();
	m_streamChip->setVisible(!stream.isEmpty());
	m_streamChip->setToolTip(QStringLiteral("Changes what viewers see or hear:\n• %1").arg(stream.join(QStringLiteral("\n• "))));
	m_twitchChip->setVisible(!twitch.isEmpty());
	m_twitchChip->setToolTip(QStringLiteral("Writes to Twitch:\n• %1").arg(twitch.join(QStringLiteral("\n• "))));
	QStringList lines;
	if (!stream.isEmpty())
		lines << QStringLiteral("On stream: %1.").arg(stream.join(QStringLiteral("; ")));
	if (!twitch.isEmpty())
		lines << QStringLiteral("On Twitch: %1.").arg(twitch.join(QStringLiteral("; ")));
	if (lines.isEmpty())
		lines << (m_draft.actions.isEmpty() ? QStringLiteral("Add an action to say what the rule does.")
						    : QStringLiteral("Nothing on stream or on Twitch."));
	// Armed with this rule on, Save acts at once: said in the header, beside Save.
	const bool liveSave = m_engine->mode() == Mode::Armed && !m_isNew && m_draft.enabled;
	m_modeLine->setText(liveSave ? QStringLiteral("Automation is armed and this rule is on: saving puts your changes "
						      "live at once.")
				     : QString());
	m_modeLine->setVisible(liveSave);
	switch (m_engine->mode()) {
	case Mode::Armed:
		lines << (liveSave ? QStringLiteral("Armed: it runs for real when its trigger comes.")
				   : QStringLiteral("Automation is armed; this rule is off, so it runs only from Run test or "
						    "Trace."));
		break;
	case Mode::DryRun:
		lines << QStringLiteral("Dry run: matching rules that are on are only traced in the Log.");
		break;
	case Mode::Off:
		lines << QStringLiteral("Automation is off: no rule runs.");
		break;
	}
	lines << QStringLiteral("Trace (dry run) shows what each step would do. Nothing happens on stream or on Twitch, "
				"even when armed.");
	m_effects->setText(lines.join(QLatin1Char('\n')));

	if (!editable)
		m_note = QStringLiteral("Rules can't be changed: %1").arg(m_engine->loadProblem());
	m_noteLabel->setText(m_note);
	m_noteLabel->setVisible(!m_note.isEmpty());

	m_triggerSummary->setText(describeTrigger(m_draft) + QLatin1Char('.'));
	m_conditionsSummary->setText(conditionsText(m_draft));
	static_cast<Connector *>(m_actionsTitle)
		->setText(QStringLiteral("Then, in order · %1 of %2").arg(m_draft.actions.size()).arg(kMaxActions));
	m_addAction->setEnabled(editable && m_draft.actions.size() < kMaxActions);
	m_addAction->setToolTip(m_draft.actions.size() < kMaxActions
					? QStringLiteral("Add a step. It runs after the ones above.")
					: QStringLiteral("A rule has at most %1 actions.").arg(kMaxActions));
	for (int i = 0; i < m_cardPreview.size() && i < m_draft.actions.size(); ++i)
		if (QLabel *p = m_cardPreview.at(i))
			p->setText(ruleedit::templatePreview(m_draft.actions.at(i).text, m_draft));

	refreshTrace();
	if (dirty != m_wasDirty) {
		m_wasDirty = dirty;
		refreshRail();
		emit dirtyChanged(dirty);
	}
}

// --- trace -----------------------------------------------------------------------------------------

bool RuleFlow::trace(QString *why)
{
	if (m_stack->currentIndex() != 1 || m_draft.id.isEmpty()) {
		if (why)
			*why = QStringLiteral("No rule is open.");
		return false;
	}
	const QVector<AuditEntry> log = m_engine->audit(); // newest first
	m_traceAfter = log.isEmpty() ? 0 : log.first().id;
	m_traceStarted = QDateTime::currentDateTimeUtc();
	m_tracedDraft = shapeJson(m_draft);
	m_traceEntry.reset();
	m_traceRefused.clear();
	m_traceWaiting = true;
	QString w;
	const bool ok = m_engine->traceRule(m_draft, &w);
	pickTrace(); // a refused run is logged at once
	if (!ok && m_traceWaiting) {
		m_traceWaiting = false;
		m_traceRefused = w;
	}
	if (!ok && why)
		*why = w;
	refreshDerived();
	return ok;
}

void RuleFlow::pickTrace()
{
	if (!m_traceWaiting)
		return;
	for (const AuditEntry &e : m_engine->audit()) {
		if (e.ruleId != m_draft.id || !e.test || !e.note.startsWith(QLatin1String("Trace")))
			continue;
		// A new entry, or a repeated "not run" counted on the newest one.
		if (e.id > m_traceAfter || (e.at.isValid() && e.at >= m_traceStarted)) {
			m_traceEntry = e;
			m_traceWaiting = false;
		}
		break;
	}
}

void RuleFlow::refreshTrace()
{
	if (!m_traceLabel)
		return;
	const bool stale = m_traceEntry && shapeJson(m_draft) != m_tracedDraft;
	QString text;
	QString tone;
	if (m_traceWaiting) {
		text = QStringLiteral("Tracing…");
	} else if (!m_traceRefused.isEmpty()) {
		text = QStringLiteral("Trace not run: %1").arg(m_traceRefused);
		tone = QStringLiteral("warn");
	} else if (m_traceEntry) {
		const AuditEntry &e = *m_traceEntry;
		int would = 0;
		for (const AuditStep &s : e.steps)
			if (s.result == QLatin1String("would"))
				++would;
		QString head;
		if (e.outcome == QLatin1String("dry run")) {
			head = QStringLiteral("Traced: %1 of %2 steps would run").arg(would).arg(e.steps.size());
			tone = QStringLiteral("ok");
		} else if (e.outcome == QLatin1String("not run")) {
			head = QStringLiteral("Traced: the rule would not run");
			tone = QStringLiteral("warn");
		} else {
			head = QStringLiteral("Traced: %1").arg(e.outcome);
			tone = QStringLiteral("warn");
		}
		// The note starts "Trace." or "Trace of unsaved changes."; the rest says why a step was skipped.
		const bool unsaved = e.note.startsWith(QLatin1String("Trace of unsaved changes."));
		const QString rest =
			e.note.mid(unsaved ? int(qstrlen("Trace of unsaved changes.")) : int(qstrlen("Trace."))).trimmed();
		text = QStringLiteral("%1 (%2%3).").arg(head, e.at.toLocalTime().toString(QStringLiteral("HH:mm:ss")),
							  unsaved ? QStringLiteral(", unsaved changes") : QString());
		if (!rest.isEmpty())
			text += QLatin1Char(' ') + rest;
		if (stale) {
			text += QStringLiteral(" Out of date: the rule changed since; trace again.");
			tone.clear();
		}
	}
	m_traceLabel->setText(text);
	setTone(m_traceLabel, tone);
	m_traceLabel->setVisible(!text.isEmpty());

	const bool show = m_traceEntry && !stale && !m_traceWaiting;
	for (int i = 0; i < m_cardTrace.size(); ++i) {
		QLabel *b = m_cardTrace.at(i);
		if (!show || i >= m_traceEntry->steps.size()) {
			b->hide();
			b->clear();
			continue;
		}
		const AuditStep &s = m_traceEntry->steps.at(i);
		QString chipToneKey;
		const QString t = traceLabel(s.result, &chipToneKey);
		b->setText(t);
		b->setProperty("tone", chipToneKey);
		repolish(b);
		const QString detail = s.detail.isEmpty() ? s.action : s.detail;
		b->setToolTip(detail);
		b->setAccessibleName(QStringLiteral("Trace: %1. %2").arg(t, detail));
		b->show();
	}
}

QString RuleFlow::traceSummary() const
{
	return m_traceLabel ? m_traceLabel->text() : QString();
}

QString RuleFlow::actionTrace(int index) const
{
	if (index < 0 || index >= m_cardTrace.size() || m_cardTrace.at(index)->isHidden())
		return QString();
	return m_cardTrace.at(index)->text();
}

QString RuleFlow::problemsText() const
{
	return m_problems ? m_problems->text() : QString();
}

QString RuleFlow::effectsText() const
{
	return m_effects ? m_effects->text() : QString();
}

QFrame *RuleFlow::actionCard(int index) const
{
	return index >= 0 && index < m_cards.size() ? m_cards.at(index) : nullptr;
}

// --- drag and drop ---------------------------------------------------------------------------------

int RuleFlow::dropIndexAt(int y) const
{
	for (int i = 0; i < m_cards.size(); ++i)
		if (y < m_cards.at(i)->geometry().center().y())
			return i;
	return int(m_cards.size());
}

void RuleFlow::showDropLine(int index)
{
	if (index < 0 || m_cards.isEmpty()) {
		m_dropLine->hide();
		return;
	}
	int y = 0;
	if (index == 0)
		y = m_cards.first()->geometry().top() - 2;
	else if (index >= m_cards.size())
		y = m_cards.last()->geometry().bottom() + 3;
	else
		y = (m_cards.at(index - 1)->geometry().bottom() + m_cards.at(index)->geometry().top()) / 2;
	m_dropLine->setGeometry(kSpineX - 24, std::max(0, y - 2), m_actionsBox->width() - (kSpineX - 24), 4);
	m_dropLine->show();
	m_dropLine->raise();
}

void RuleFlow::startDrag(int index)
{
	if (index < 0 || index >= m_cards.size() || m_cards.size() < 2 || m_engine->readOnly())
		return;
	QPointer<QFrame> card = m_cards.at(index);
	auto *drag = new QDrag(this);
	auto *mime = new QMimeData;
	mime->setData(QString::fromLatin1(kMime), QByteArray::number(index));
	drag->setMimeData(mime);
	const QPixmap shot = card->grab();
	QPixmap faded(shot.size());
	faded.setDevicePixelRatio(shot.devicePixelRatio());
	faded.fill(Qt::transparent);
	{
		QPainter p(&faded);
		p.setOpacity(0.85);
		p.drawPixmap(0, 0, shot);
	}
	drag->setPixmap(faded);
	drag->setHotSpot(QPoint(kCardMargin + kLeadWidth / 2, 40));
	card->setProperty("dragging", true);
	repolish(card);
	m_dragActive = true;
	m_pendingDrop = -1;
	drag->exec(Qt::MoveAction);
	m_dragActive = false;
	showDropLine(-1);
	if (card) {
		card->setProperty("dragging", false);
		repolish(card);
	}
	// Moved only now, after the drag: the cards are rebuilt.
	if (m_pendingDrop >= 0) {
		const int to = m_pendingDrop;
		m_pendingDrop = -1;
		moveAction(index, to);
		focusCard(to, nullptr);
	}
}

bool RuleFlow::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == m_actionsBox) {
		switch (event->type()) {
		case QEvent::DragEnter: {
			auto *e = static_cast<QDragEnterEvent *>(event);
			if (e->mimeData()->hasFormat(QString::fromLatin1(kMime))) {
				e->acceptProposedAction();
				return true;
			}
			break;
		}
		case QEvent::DragMove: {
			auto *e = static_cast<QDragMoveEvent *>(event);
			if (!e->mimeData()->hasFormat(QString::fromLatin1(kMime)))
				break;
			const QPoint pos = e->position().toPoint();
			showDropLine(dropIndexAt(pos.y()));
			// Scroll near the board's edges while dragging.
			const QPoint inView = m_actionsBox->mapTo(m_scroll->viewport(), pos);
			QScrollBar *bar = m_scroll->verticalScrollBar();
			if (inView.y() < 48)
				bar->setValue(bar->value() - 14);
			else if (inView.y() > m_scroll->viewport()->height() - 48)
				bar->setValue(bar->value() + 14);
			e->acceptProposedAction();
			return true;
		}
		case QEvent::DragLeave:
			showDropLine(-1);
			return true;
		case QEvent::Drop: {
			auto *e = static_cast<QDropEvent *>(event);
			if (!e->mimeData()->hasFormat(QString::fromLatin1(kMime)))
				break;
			const int from = e->mimeData()->data(QString::fromLatin1(kMime)).toInt();
			const int at = dropIndexAt(e->position().toPoint().y());
			const int to = std::clamp(at > from ? at - 1 : at, 0, std::max(0, int(m_cards.size()) - 1));
			showDropLine(-1);
			e->acceptProposedAction();
			if (to != from) {
				if (m_dragActive)
					m_pendingDrop = to;
				else
					moveAction(from, to);
			}
			return true;
		}
		default:
			break;
		}
		return QFrame::eventFilter(watched, event);
	}
	const QVariant grip = watched->property("flowGrip");
	if (grip.isValid()) {
		switch (event->type()) {
		case QEvent::MouseButtonPress: {
			auto *e = static_cast<QMouseEvent *>(event);
			if (e->button() == Qt::LeftButton) {
				m_dragFrom = grip.toInt();
				m_pressPos = e->globalPosition().toPoint();
				return true;
			}
			break;
		}
		case QEvent::MouseMove: {
			auto *e = static_cast<QMouseEvent *>(event);
			if (m_dragFrom >= 0 && (e->buttons() & Qt::LeftButton) &&
			    (e->globalPosition().toPoint() - m_pressPos).manhattanLength() >= QApplication::startDragDistance()) {
				const int from = m_dragFrom;
				m_dragFrom = -1;
				startDrag(from);
				return true;
			}
			break;
		}
		case QEvent::MouseButtonRelease:
			m_dragFrom = -1;
			break;
		default:
			break;
		}
	}
	return QFrame::eventFilter(watched, event);
}

// --- events ----------------------------------------------------------------------------------------

void RuleFlow::resizeEvent(QResizeEvent *event)
{
	QFrame::resizeEvent(event);
	const int rail = width() < 1000 ? 212 : 256;
	if (m_railBox->width() != rail)
		m_railBox->setFixedWidth(rail);
	placeCommandBar();
}

void RuleFlow::showEvent(QShowEvent *event)
{
	QFrame::showEvent(event);
	if (m_stack->currentIndex() == 1) {
		// Scene and source names may have changed while away; the draft does not.
		rebuild();
		return;
	}
	refreshRail();
	// Nothing open yet: the first rule.
	for (int i = 0; i < m_rail->count(); ++i)
		if (!m_rail->item(i)->data(kNewRole).toBool()) {
			openRule(m_rail->item(i)->data(kIdRole).toString());
			break;
		}
}

} // namespace spindle::ui
