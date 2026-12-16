// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/Widgets.hpp"

#include <QHash>

#include <algorithm>

#include "ui/Icons.hpp"
#include "ui/Theme.hpp"

#include <QDialog>
#include <QEvent>
#include <QFontMetrics>
#include <QHelpEvent>
#include <QToolTip>
#include <QAbstractItemView>
#include <QCoreApplication>
#include <QTabBar>
#include <QTextDocument>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>

#include <Windows.h>
#include <dwmapi.h>

namespace spindle::ui {

ColumnScrollArea::ColumnScrollArea(int gap, QWidget *parent) : QScrollArea(parent), m_gap(gap)
{
	setWidgetResizable(true);
	setFrameShape(QFrame::NoFrame);
	setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	connect(verticalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int max) { applyGap(max > 0); });
}

QSize ColumnScrollArea::minimumSizeHint() const
{
	QSize s = QScrollArea::minimumSizeHint();
	if (const QWidget *w = widget()) {
		const int content = std::max(w->minimumSizeHint().width(), w->minimumWidth()) - m_applied;
		const int bar = verticalScrollBarPolicy() == Qt::ScrollBarAlwaysOff
					? 0
					: m_gap + verticalScrollBar()->sizeHint().width();
		s.setWidth(std::max(s.width(), content + bar + 2 * frameWidth()));
	}
	return s;
}

QSize ColumnScrollArea::sizeHint() const
{
	return {minimumSizeHint().width(), QScrollArea::sizeHint().height()};
}

bool ColumnScrollArea::eventFilter(QObject *watched, QEvent *event)
{
	// The content's minimum may change (a longer text, a row that wraps).
	if (watched == widget() && event->type() == QEvent::LayoutRequest)
		updateGeometry();
	return QScrollArea::eventFilter(watched, event);
}

void ColumnScrollArea::applyGap(bool barShown)
{
	QLayout *l = widget() ? widget()->layout() : nullptr;
	const int want = barShown ? m_gap : 0;
	if (!l || want == m_applied)
		return;
	QMargins m = l->contentsMargins();
	m.setRight(m.right() - m_applied + want);
	m_applied = want;
	l->setContentsMargins(m);
}

QString plainToolTip(const QString &text)
{
	if (!Qt::mightBeRichText(text))
		return text;
	// Escaped, so the markup is shown as text and never parsed (no images,
	// no links, no file:// or UNC loads).
	QString escaped = text.toHtmlEscaped();
	escaped.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
	return QStringLiteral("<qt>") + escaped + QStringLiteral("</qt>");
}

namespace {

// Spindle Studio never shows rich text: labels and tooltips carry text from
// outside (media sessions, chat, redemptions, Spindle, imported collections),
// and Qt would otherwise parse anything that looks like HTML, including
// <img src="file://host/..."> (UIA-1, UIA-3, UIB-1).
class PlainTextGuard final : public QObject {
public:
	using QObject::QObject;

protected:
	bool eventFilter(QObject *watched, QEvent *event) override
	{
		const QEvent::Type t = event->type();
		if (t == QEvent::Polish) {
			// Qt's own tooltip label is left alone: every tooltip that could
			// hold outside text reaches it already escaped by plainToolTip()
			// (below), and as plain text it would show that escaping.
			if (auto *l = qobject_cast<QLabel *>(watched);
			    l && l->textFormat() == Qt::AutoText && !l->inherits("QTipLabel"))
				l->setTextFormat(Qt::PlainText);
			return false;
		}
		if (t != QEvent::ToolTip || !watched->isWidgetType())
			return false;
		auto *w = static_cast<QWidget *>(watched);
		auto *help = static_cast<QHelpEvent *>(event);
		QString tip;
		if (auto *view = qobject_cast<QAbstractItemView *>(w->parentWidget()); view && view->viewport() == w)
			tip = view->indexAt(help->pos()).data(Qt::ToolTipRole).toString();
		else if (auto *tabs = qobject_cast<QTabBar *>(w))
			tip = tabs->tabToolTip(tabs->tabAt(help->pos()));
		else
			tip = w->toolTip();
		if (!Qt::mightBeRichText(tip))
			return false; // Qt shows it as plain text
		QToolTip::showText(help->globalPos(), plainToolTip(tip), w);
		return true;
	}
};

} // namespace

void installPlainTextGuard(QCoreApplication *app)
{
	app->installEventFilter(new PlainTextGuard(app));
}

QLabel *label(const QString &text, const char *objectName, QWidget *parent)
{
	auto *l = new QLabel(parent);
	l->setTextFormat(Qt::PlainText);
	l->setText(text);
	if (objectName)
		l->setObjectName(QLatin1String(objectName));
	return l;
}

QLabel *chip(const QString &text, const QString &tone, QWidget *parent)
{
	auto *l = new QLabel(parent);
	l->setTextFormat(Qt::PlainText);
	l->setText(text);
	l->setProperty("chip", true);
	l->setProperty("tone", tone);
	l->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
	return l;
}

QFrame *divider(QWidget *parent)
{
	auto *f = new QFrame(parent);
	f->setObjectName(QStringLiteral("Divider"));
	f->setFrameShape(QFrame::NoFrame);
	return f;
}

QFrame *panel(QWidget *parent, const char *objectName)
{
	auto *f = new QFrame(parent);
	f->setObjectName(QLatin1String(objectName));
	return f;
}

QToolButton *toolButton(const QString &iconName, const QString &tooltip, QWidget *parent)
{
	auto *b = new QToolButton(parent);
	b->setIcon(icon(iconName));
	b->setIconSize(QSize(18, 18));
	b->setToolTip(tooltip);
	b->setAccessibleName(tooltip);
	b->setAutoRaise(true);
	b->setFocusPolicy(Qt::StrongFocus);
	return b;
}

namespace {

class ElidedLabel final : public QLabel {
public:
	ElidedLabel(const QString &text, QWidget *parent) : QLabel(parent), m_full(text)
	{
		setTextFormat(Qt::PlainText);
		setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
		setMinimumWidth(24);
		refresh();
	}
	QSize sizeHint() const override
	{
		QSize s = QLabel::sizeHint();
		s.setWidth(fontMetrics().horizontalAdvance(m_full) + 4);
		return s;
	}
	void setFullText(const QString &text)
	{
		if (text == m_full)
			return;
		m_full = text;
		updateGeometry();
		refresh();
	}

protected:
	void resizeEvent(QResizeEvent *event) override
	{
		QLabel::resizeEvent(event);
		refresh();
	}
	// The tooltip is worked out when it is asked for: the owner's own tooltip
	// (setToolTip) is kept, and the whole text comes first when it does not fit.
	bool event(QEvent *e) override
	{
		if (e->type() != QEvent::ToolTip)
			return QLabel::event(e);
		QString tip = toolTip();
		if (text() != m_full && !tip.startsWith(m_full))
			tip = tip.isEmpty() ? m_full : m_full + QLatin1Char('\n') + tip;
		if (tip.isEmpty()) {
			QToolTip::hideText();
			e->ignore();
			return true;
		}
		QToolTip::showText(static_cast<QHelpEvent *>(e)->globalPos(), plainToolTip(tip), this);
		return true;
	}

private:
	void refresh()
	{
		const QString shown = fontMetrics().elidedText(m_full, Qt::ElideRight, std::max(0, width()));
		if (shown != text())
			setText(shown);
		// Assistive technology reads the whole text, unless the owner named the label itself.
		if (accessibleName().isEmpty() || accessibleName() == m_autoName) {
			m_autoName = m_full;
			setAccessibleName(m_full);
		}
	}
	QString m_full;
	QString m_autoName;
};

} // namespace

QLabel *elidedLabel(const QString &text, QWidget *parent)
{
	return new ElidedLabel(text, parent);
}

void setElidedText(QLabel *label, const QString &text)
{
	if (auto *e = dynamic_cast<ElidedLabel *>(label))
		e->setFullText(text);
	else if (label)
		label->setText(text);
}

QPushButton *button(const QString &text, const QString &variant, QWidget *parent)
{
	auto *b = new QPushButton(text, parent);
	if (!variant.isEmpty())
		b->setProperty("variant", variant);
	b->setFocusPolicy(Qt::StrongFocus);
	return b;
}

namespace {

class CheckedWidth final : public QObject {
public:
	explicit CheckedWidth(QPushButton *b) : QObject(b) { b->installEventFilter(this); }
	static void apply(QPushButton *b)
	{
		b->setMinimumWidth(0);
		b->ensurePolished();
		QFont regular = b->font();
		regular.setWeight(QFont::Normal);
		QFont bold = regular;
		bold.setWeight(QFont::DemiBold);
		const int extra = QFontMetrics(bold).horizontalAdvance(b->text()) -
				  QFontMetrics(regular).horizontalAdvance(b->text());
		b->setMinimumWidth(b->sizeHint().width() + std::max(0, extra) + 2);
	}

protected:
	bool eventFilter(QObject *watched, QEvent *event) override
	{
		if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
			if (!m_busy) {
				m_busy = true;
				apply(static_cast<QPushButton *>(watched));
				m_busy = false;
			}
		}
		return QObject::eventFilter(watched, event);
	}

private:
	bool m_busy = false;
};

} // namespace

void holdCheckedWidth(QPushButton *button)
{
	if (!button)
		return;
	if (!button->property("spindleCheckedWidth").toBool()) {
		button->setProperty("spindleCheckedWidth", true);
		new CheckedWidth(button);
	}
	CheckedWidth::apply(button);
}

void repolish(QWidget *w)
{
	w->style()->unpolish(w);
	w->style()->polish(w);
	w->update();
}

void setTone(QLabel *l, const QString &tone)
{
	if (l->property("tone").toString() == tone)
		return;
	l->setProperty("tone", tone);
	repolish(l);
}

bool confirm(QWidget *parent, const QString &title, const QString &text, const QString &acceptLabel, bool destructive)
{
	QDialog dlg(parent);
	dlg.setWindowTitle(title);
	dlg.setModal(true);
	auto *lay = new QVBoxLayout(&dlg);
	lay->setContentsMargins(20, 18, 20, 16);
	lay->setSpacing(14);
	auto *heading = label(title, "SectionTitle");
	auto *body = label(text, "Muted");
	body->setWordWrap(true);
	body->setMinimumWidth(360);
	lay->addWidget(heading);
	lay->addWidget(body);
	auto *buttons = new QDialogButtonBox(&dlg);
	auto *cancel = buttons->addButton(QStringLiteral("Cancel"), QDialogButtonBox::RejectRole);
	auto *accept = buttons->addButton(acceptLabel, QDialogButtonBox::AcceptRole);
	accept->setProperty("variant", destructive ? QStringLiteral("danger") : QStringLiteral("primary"));
	// Safe default: Enter cancels destructive actions.
	cancel->setDefault(destructive);
	accept->setDefault(!destructive);
	(destructive ? cancel : accept)->setFocus();
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	lay->addWidget(buttons);
	applyDarkTitleBar(&dlg);
	return dlg.exec() == QDialog::Accepted;
}

QString askText(QWidget *parent, const QString &title, const QString &prompt, const QString &initial)
{
	QDialog dlg(parent);
	dlg.setWindowTitle(title);
	dlg.setModal(true);
	auto *lay = new QVBoxLayout(&dlg);
	lay->setContentsMargins(20, 18, 20, 16);
	lay->setSpacing(10);
	lay->addWidget(label(prompt, "Muted"));
	auto *edit = new QLineEdit(initial, &dlg);
	edit->setMinimumWidth(320);
	edit->selectAll();
	lay->addWidget(edit);
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	buttons->button(QDialogButtonBox::Ok)->setProperty("variant", QStringLiteral("primary"));
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	lay->addWidget(buttons);
	applyDarkTitleBar(&dlg);
	if (dlg.exec() != QDialog::Accepted)
		return QString();
	return edit->text().trimmed();
}

void showError(QWidget *parent, const QString &title, const QString &text)
{
	QDialog dlg(parent);
	dlg.setWindowTitle(title);
	dlg.setModal(true);
	auto *lay = new QVBoxLayout(&dlg);
	lay->setContentsMargins(20, 18, 20, 16);
	lay->setSpacing(12);
	auto *row = new QHBoxLayout;
	auto *ic = new QLabel(&dlg);
	ic->setPixmap(icon(QStringLiteral("warning"), theme::rec).pixmap(QSize(22, 22)));
	row->addWidget(ic, 0, Qt::AlignTop);
	auto *body = label(text);
	body->setWordWrap(true);
	body->setMinimumWidth(360);
	body->setTextInteractionFlags(Qt::TextSelectableByMouse);
	row->addWidget(body, 1);
	lay->addLayout(row);
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	lay->addWidget(buttons);
	applyDarkTitleBar(&dlg);
	dlg.exec();
}

QString formatBytes(quint64 bytes)
{
	const double gb = double(bytes) / (1024.0 * 1024.0 * 1024.0);
	if (gb >= 1.0)
		return QStringLiteral("%1 GB").arg(gb, 0, 'f', gb >= 100 ? 0 : 1);
	return QStringLiteral("%1 MB").arg(double(bytes) / (1024.0 * 1024.0), 0, 'f', 0);
}

QString formatDuration(qint64 ms)
{
	const qint64 s = ms / 1000;
	return QStringLiteral("%1:%2:%3")
		.arg(s / 3600, 2, 10, QLatin1Char('0'))
		.arg((s / 60) % 60, 2, 10, QLatin1Char('0'))
		.arg(s % 60, 2, 10, QLatin1Char('0'));
}

void applyDarkTitleBar(QWidget *window)
{
	if (!window)
		return;
	const HWND hwnd = reinterpret_cast<HWND>(window->winId());
	const BOOL dark = TRUE;
	DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
	const COLORREF caption = RGB(theme::bg1.red(), theme::bg1.green(), theme::bg1.blue());
	DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
	const COLORREF border = RGB(theme::line.red(), theme::line.green(), theme::line.blue());
	DwmSetWindowAttribute(hwnd, 34 /* DWMWA_BORDER_COLOR */, &border, sizeof(border));
}

QString transitionLabel(const QString &id)
{
	static const QHash<QString, QString> names = {
		{"fade_transition", "Fade"},
		{"cut_transition", "Cut"},
		{"swipe_transition", "Swipe"},
		{"slide_transition", "Slide"},
		{"fade_to_color_transition", "Fade to colour"},
		{"wipe_transition", "Luma wipe"},
		{"obs_stinger_transition", "Stinger (video file)"},
	};
	return names.value(id, id);
}

} // namespace spindle::ui
