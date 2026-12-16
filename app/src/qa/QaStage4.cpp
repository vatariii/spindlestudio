// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 4 QA steps:
//  * s4layout: every workspace (and every tab or section inside the Alerts,
//    Music and Settings pages) at several window sizes. Each visible control
//    is checked for being cut off by a container that does not scroll, for a
//    button narrower than its text, for a control or text squeezed shorter
//    than it needs by a layout with too little room, for a native video
//    surface (a preview or an audition, a system window drawn over whatever it
//    overlaps) covering a control or showing outside its ancestors, and for a
//    scroll area that scrolls inside another one. The scale comes from the runner (QT_SCALE_FACTOR), so one
//    run covers one scale. The chat overlay is set up first (the QA probe, when
//    no overlay is), so the Chat page is measured with its live preview.
//  * s4quit: closing the window while recording. The close is confirmed, the
//    window stays open and disabled while the recording is finished, and the
//    file is complete (the QA hold keeps the app running afterwards).
//  * s4nowplaying: the media-session reader stops without blocking the UI
//    thread, and starts again at once after a stop. Only timings are kept,
//    never what is playing.
//  * s4insights: the Windows GPU counters are not collected while Insights is
//    hidden and no output runs (F-17), and the Insights render tile and the
//    performance strip show the same reading at every moment (F-21).
#include "qa/QaRunner.hpp"

#include "app/HealthMonitor.hpp"
#include "app/Studio.hpp"
#include "core/TestMedia.hpp"
#include "engine/BroadcastEngine.hpp"
#include "music/NowPlayingService.hpp"
#include "overlay/LiquidGlassOverlay.hpp"
#include "ui/AudioPage.hpp"
#include "ui/MainWindow.hpp"
#include "ui/PerformanceStrip.hpp"
#include "ui/SettingsPage.hpp"
#include "ui/Sidebar.hpp"
#include "ui/insights/InsightsPage.hpp"
#include "ui/music/MusicPage.hpp"

#include <QAbstractButton>
#include <QAbstractScrollArea>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QSpinBox>
#include <QCheckBox>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <limits>
#include <functional>
#include <memory>
#include <utility>

namespace spindle::qa {

using namespace engine;

namespace {

// Short, private-safe description of a widget: object names of up to three
// named ancestors, the class, and its name or (shortened) text. Anything that
// looks like an address is masked.
QString describe(const QWidget *w)
{
	QString name = w->objectName();
	if (name.isEmpty())
		name = w->accessibleName();
	if (name.isEmpty()) {
		if (auto *b = qobject_cast<const QAbstractButton *>(w))
			name = b->text();
		else if (auto *l = qobject_cast<const QLabel *>(w))
			name = l->text();
	}
	name = name.simplified();
	if (name.contains(QLatin1String("://")) || name.contains(QLatin1Char('\\')) || name.contains(QLatin1Char('@')))
		name = QStringLiteral("<masked>");
	if (name.size() > 48)
		name = name.left(47) + QChar(0x2026);
	QString path;
	int depth = 0;
	for (const QWidget *p = w->parentWidget(); p && depth < 3; p = p->parentWidget()) {
		const QString n = p->objectName();
		if (!n.isEmpty() && !n.startsWith(QLatin1String("qt_"))) {
			path.prepend(n + QLatin1Char('/'));
			++depth;
		}
	}
	return QStringLiteral("%1%2 \"%3\"").arg(path, QString::fromLatin1(w->metaObject()->className()), name);
}

bool essential(const QWidget *w)
{
	return qobject_cast<const QAbstractButton *>(w) || qobject_cast<const QComboBox *>(w) ||
	       qobject_cast<const QLineEdit *>(w) || qobject_cast<const QAbstractSpinBox *>(w) ||
	       qobject_cast<const QSlider *>(w);
}

// Parts of composite controls (tab bar scrollers, a combo box's line edit,
// item view internals) are judged with their owner, not on their own.
bool internalPart(const QWidget *w, const QWidget *root)
{
	for (const QWidget *p = w->parentWidget(); p && p != root; p = p->parentWidget())
		if (qobject_cast<const QTabBar *>(p) || qobject_cast<const QScrollBar *>(p) ||
		    qobject_cast<const QComboBox *>(p) || qobject_cast<const QAbstractSpinBox *>(p) ||
		    qobject_cast<const QLineEdit *>(p) ||
		    p->inherits("QAbstractItemView"))
			return true;
	return false;
}

const QAbstractScrollArea *areaOfViewport(const QWidget *p)
{
	auto *area = p->parentWidget() ? qobject_cast<const QAbstractScrollArea *>(p->parentWidget()) : nullptr;
	return area && area->viewport() == p ? area : nullptr;
}

// Walks from w to the window. A container that does not scroll and hides part
// of w clips it (a defect). A scroll area's viewport hides content that is
// reachable by scrolling, vertically always, horizontally only when it can
// scroll that way; the walk then continues with the scroll area itself.
bool clippedBy(const QWidget *w, QString *by, bool *needsScroll)
{
	const QWidget *subject = w;
	QRect r = w->rect();
	for (const QWidget *p = w->parentWidget(); p; p = p->parentWidget()) {
		r.translate(subject->pos());
		subject = p;
		if (const QAbstractScrollArea *area = areaOfViewport(p)) {
			const QRect vp = p->rect();
			const bool hScroll = area->horizontalScrollBarPolicy() != Qt::ScrollBarAlwaysOff &&
					     area->horizontalScrollBar()->maximum() > 0;
			if (!hScroll && (r.left() < vp.left() - 1 || r.right() > vp.right() + 1)) {
				*by = describe(area) + QStringLiteral(" (cannot scroll sideways)");
				return true;
			}
			if (r.top() < vp.top() - 1 || r.bottom() > vp.bottom() + 1)
				*needsScroll = true;
			// Continue with the scroll area as the thing that has to fit.
			subject = area;
			r = area->rect();
			p = area;
			continue;
		}
		if (!p->rect().adjusted(-1, -1, 1, 1).contains(r)) {
			*by = describe(p);
			return true;
		}
	}
	return false;
}

// The part of w that its ancestors show, in root's coordinates.
QRect visibleIn(const QWidget *root, const QWidget *w)
{
	QRect r(w->mapTo(root, QPoint(0, 0)), w->size());
	for (const QWidget *p = w->parentWidget(); p && p != root; p = p->parentWidget())
		r &= QRect(p->mapTo(root, QPoint(0, 0)), p->size());
	return r & root->rect();
}

QJsonObject rectJson(const QRect &r)
{
	return QJsonObject{{QStringLiteral("x"), r.x()},
			   {QStringLiteral("y"), r.y()},
			   {QStringLiteral("w"), r.width()},
			   {QStringLiteral("h"), r.height()}};
}

// The height a layout owes w: its explicit minimum, else its minimum size
// hint, never more than its maximum. 0 when it may be squeezed by design.
int owedHeight(const QWidget *w)
{
	if (w->sizePolicy().verticalPolicy() == QSizePolicy::Ignored)
		return 0;
	int need = w->minimumHeight() > 0 ? w->minimumHeight() : w->minimumSizeHint().height();
	if (auto *label = qobject_cast<const QLabel *>(w)) {
		if (label->text().isEmpty() || !label->pixmap().isNull())
			return 0;
		need = label->wordWrap() ? label->heightForWidth(label->width()) : label->sizeHint().height();
	}
	return std::min(need, w->maximumHeight());
}

struct LayoutReport {
	QJsonArray clipped;     // essential controls cut off by a container that does not scroll
	QJsonArray squeezed;    // controls and text shorter than they need (a layout with too little room)
	QJsonArray covered;     // controls and text a native video surface draws over
	QJsonArray spills;      // native video surfaces showing outside what their ancestors show
	QJsonArray truncated;   // buttons narrower than their text
	QJsonArray labels;      // single-line labels narrower than their text (judged from the screenshots)
	QJsonArray elided;      // labels made to elide (whole text in their tooltip), shortened at this size
	QJsonArray strip;       // status strip readouts narrower than their text: never allowed
	QJsonArray nested;      // a scrolling area inside another scrolling area
	QJsonArray cutOff;      // a scroll area with its bar off and content past its edge: unreachable
	QJsonArray belowFold;   // buttons that need a scroll to be reached
	int controls = 0;
};

LayoutReport analyse(QWidget *root)
{
	LayoutReport rep;
	const QList<QWidget *> all = root->findChildren<QWidget *>();
	// Native video surfaces: system windows, drawn over whatever they overlap
	// whatever Qt's own clipping and stacking say.
	QList<QPair<const QWidget *, QRect>> natives;
	for (QWidget *w : all) {
		if (!w->isVisibleTo(root) || w->window() != root || w->isWindow() ||
		    !w->testAttribute(Qt::WA_NativeWindow))
			continue;
		const QPoint at = w->mapTo(root, QPoint(0, 0));
		const QRect shows = w->mask().isEmpty() ? QRect(at, w->size()) & root->rect()
							: w->mask().boundingRect().translated(at) & root->rect();
		const QRect room = visibleIn(root, w);
		if (shows.width() > 1 && shows.height() > 1 && !room.adjusted(-1, -1, 1, 1).contains(shows))
			rep.spills.append(QJsonObject{{QStringLiteral("surface"), describe(w)},
						      {QStringLiteral("shows"), rectJson(shows)},
						      {QStringLiteral("room"), rectJson(room)}});
		natives.append({w, shows});
	}
	for (QWidget *w : all) {
		if (!w->isVisibleTo(root) || w->window() != root || internalPart(w, root))
			continue;
		const bool isEssential = essential(w);
		auto *label = qobject_cast<QLabel *>(w);
		if (!isEssential && !label)
			continue;
		if (isEssential)
			++rep.controls;
		const QRect seen = visibleIn(root, w);
		if (!seen.isEmpty()) {
			const int owed = owedHeight(w);
			if (owed > 0 && w->height() + 1 < owed)
				rep.squeezed.append(QJsonObject{{QStringLiteral("control"), describe(w)},
								{QStringLiteral("height"), w->height()},
								{QStringLiteral("needs"), owed}});
			for (const auto &[surface, shows] : std::as_const(natives)) {
				if (surface == w || surface->isAncestorOf(w))
					continue;
				const QRect over = seen & shows;
				if (over.width() > 2 && over.height() > 2) {
					rep.covered.append(QJsonObject{{QStringLiteral("control"), describe(w)},
								       {QStringLiteral("by"), describe(surface)},
								       {QStringLiteral("overlap"), rectJson(over)}});
					break;
				}
			}
		}
		QString by;
		bool needsScroll = false;
		const bool clip = clippedBy(w, &by, &needsScroll);
		if (clip && isEssential)
			rep.clipped.append(QJsonObject{{QStringLiteral("control"), describe(w)}, {QStringLiteral("by"), by}});
		if (auto *b = qobject_cast<QAbstractButton *>(w)) {
			if (!b->text().isEmpty() && b->width() + 1 < b->sizeHint().width())
				rep.truncated.append(QJsonObject{{QStringLiteral("control"), describe(w)},
								 {QStringLiteral("width"), b->width()},
								 {QStringLiteral("needs"), b->sizeHint().width()}});
			if (needsScroll && !clip)
				rep.belowFold.append(describe(w));
		}
		if (label && !label->wordWrap() && !label->text().isEmpty() && label->pixmap().isNull() &&
		    label->width() + 1 < label->sizeHint().width()) {
			const QJsonObject o{{QStringLiteral("label"), describe(w)},
					    {QStringLiteral("width"), label->width()},
					    {QStringLiteral("needs"), label->sizeHint().width()}};
			// An elided label (ui::elidedLabel) ignores its size hint and shows "…" by design.
			bool inStrip = false;
			for (const QWidget *p = w->parentWidget(); p; p = p->parentWidget())
				inStrip = inStrip || p->objectName() == QLatin1String("StatusStrip");
			if (inStrip)
				rep.strip.append(o);
			else if (label->sizePolicy().horizontalPolicy() == QSizePolicy::Ignored)
				rep.elided.append(o);
			else
				rep.labels.append(o);
		}
	}
	for (QAbstractScrollArea *a : root->findChildren<QAbstractScrollArea *>()) {
		if (!a->isVisibleTo(root) || a->window() != root)
			continue;
		// With the bar switched off nothing can bring the rest into view.
		const bool vOff = a->verticalScrollBarPolicy() == Qt::ScrollBarAlwaysOff && a->verticalScrollBar()->maximum() > 0;
		const bool hOff = a->horizontalScrollBarPolicy() == Qt::ScrollBarAlwaysOff && a->horizontalScrollBar()->maximum() > 0;
		if (vOff || hOff) {
			// Sizes to tell an over-constrained page (the area got less than it
			// asked for) from an area that asks for too little.
			QJsonObject o{{QStringLiteral("area"), describe(a)},
				      {QStringLiteral("hiddenDown"), vOff ? a->verticalScrollBar()->maximum() : 0},
				      {QStringLiteral("hiddenRight"), hOff ? a->horizontalScrollBar()->maximum() : 0},
				      {QStringLiteral("size"), QStringLiteral("%1x%2").arg(a->width()).arg(a->height())},
				      {QStringLiteral("minimumSizeHint"), QStringLiteral("%1x%2")
										  .arg(a->minimumSizeHint().width())
										  .arg(a->minimumSizeHint().height())}};
			if (auto *sa = qobject_cast<QScrollArea *>(a); sa && sa->widget())
				o[QStringLiteral("contentMinimum")] = QStringLiteral("%1x%2")
									      .arg(sa->widget()->minimumSizeHint().width())
									      .arg(sa->widget()->minimumSizeHint().height());
			if (QWidget *p = a->parentWidget())
				o[QStringLiteral("parent")] = QStringLiteral("%1 %2x%3 min %4x%5")
								      .arg(describe(p))
								      .arg(p->width())
								      .arg(p->height())
								      .arg(p->minimumSizeHint().width())
								      .arg(p->minimumSizeHint().height());
			rep.cutOff.append(o);
		}
		if (a->verticalScrollBar()->maximum() <= 0)
			continue;
		for (QWidget *p = a->parentWidget(); p; p = p->parentWidget())
			if (auto *outer = qobject_cast<QAbstractScrollArea *>(p)) {
				if (outer->verticalScrollBar()->maximum() > 0)
					rep.nested.append(QJsonObject{
						{QStringLiteral("inner"), describe(a)},
						{QStringLiteral("outer"), describe(outer)},
						// A list or text view inside a scrolling page is common and
						// usable; a page inside a page is the trap.
						{QStringLiteral("kind"), qobject_cast<QScrollArea *>(a) ? QStringLiteral("page")
												       : QStringLiteral("list")}});
				break;
			}
	}
	return rep;
}

struct View {
	QString page;
	QString sub; // a tab or section key, or empty
};

// Accepts (or, with accept false, declines) the modal confirmation that is
// open now, if any. Returns its title, or an empty string.
QString answerModal(bool accept, QString *acceptLabel = nullptr)
{
	auto *dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
	if (!dlg)
		return QString();
	const QString title = dlg->windowTitle();
	if (accept)
		if (auto *box = dlg->findChild<QDialogButtonBox *>())
			for (QAbstractButton *b : box->buttons())
				if (box->buttonRole(b) == QDialogButtonBox::AcceptRole) {
					if (acceptLabel)
						*acceptLabel = b->text();
					b->click();
					return title;
				}
	dlg->reject();
	return title;
}

double percentile(QVector<double> v, double p)
{
	if (v.isEmpty())
		return -1.0;
	std::sort(v.begin(), v.end());
	const int i = std::clamp(int(std::ceil(p * v.size())) - 1, 0, int(v.size()) - 1);
	return v.at(i);
}

QJsonArray toArray(const QVector<double> &v)
{
	QJsonArray a;
	for (double x : v)
		a.append(std::round(x * 100.0) / 100.0);
	return a;
}

} // namespace

void QaRunner::stepStage4Layout()
{
	m_watchdog.start(600000);
	QVector<QSize> sizes;
	for (const QJsonValue &v : m_script.value(QStringLiteral("layoutSizes")).toArray()) {
		const QJsonArray pair = v.toArray();
		if (pair.size() == 2)
			sizes << QSize(pair.at(0).toInt(), pair.at(1).toInt());
	}
	if (sizes.isEmpty())
		sizes = {QSize(1100, 680), QSize(1280, 760), QSize(1600, 940), QSize(1920, 1080)};
	// The smallest size once more with a notice banner up, as after a recording or
	// any warning: the banner takes about 50 px from every page. The other passes
	// run with no banner, whatever an earlier step left.
	const int noticePass = int(sizes.size());
	sizes << *std::min_element(sizes.begin(), sizes.end(),
				   [](QSize a, QSize b) { return a.width() * a.height() < b.width() * b.height(); });
	m_window->qaNotice(QString());
	// Screenshots for the compact sizes unless the script asks for all.
	const bool allShots = m_script.value(QStringLiteral("layoutShots")).toString() == QLatin1String("all");

	QVector<View> views;
	for (const ui::NavEntry &e : ui::Sidebar::entries()) {
		if (e.planned || !m_window->page(e.key))
			continue;
		if (e.key == QLatin1String("alerts")) {
			for (const QString &tab : {QStringLiteral("setup"), QStringLiteral("events"), QStringLiteral("look")})
				views.append({e.key, tab});
		} else if (e.key == QLatin1String("music")) {
			views.append({e.key, QStringLiteral("playing")});
			views.append({e.key, QStringLiteral("tonearm")});
		} else if (e.key == QLatin1String("settings")) {
			for (const QString &id : m_window->settingsPage()->sectionIds())
				views.append({e.key, id});
		} else {
			views.append({e.key, QString()});
		}
	}

	const qreal dpr = m_window->devicePixelRatioF();
	auto results = std::make_shared<QJsonArray>();
	auto totals = std::make_shared<QJsonObject>();
	auto failures = std::make_shared<QStringList>();
	auto index = std::make_shared<int>(0);
	const int total = int(sizes.size() * views.size());

	auto showView = [this](const View &v) {
		m_window->showPage(v.page);
		if (v.sub.isEmpty())
			return;
		if (v.page == QLatin1String("music")) {
			m_window->musicPage()->showTab(v.sub);
		} else if (v.page == QLatin1String("settings")) {
			m_window->settingsPage()->showSection(v.sub);
		} else if (v.page == QLatin1String("alerts")) {
			if (auto *tabs = m_window->page(v.page)->findChild<QTabWidget *>(QStringLiteral("AlertsInspector")))
				for (int i = 0; i < tabs->count(); ++i)
					if (tabs->widget(i)->property("tabKey").toString() == v.sub)
						tabs->setCurrentIndex(i);
		}
	};

	auto step = std::make_shared<std::function<void()>>();
	*step = [=]() {
		if (*index >= total) {
			m_window->qaNotice(QString());
			m_window->showMaximized();
			m_window->showPage(QStringLiteral("broadcast"));
			QJsonObject d;
			d[QStringLiteral("devicePixelRatio")] = dpr;
			d[QStringLiteral("views")] = *results;
			d[QStringLiteral("totals")] = *totals;
			QFile f(QDir(m_out).filePath(QStringLiteral("%1-layout-matrix.json").arg(m_tag)));
			if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
				f.write(QJsonDocument(d).toJson(QJsonDocument::Indented));
			const auto total = [&](const char *k) { return QString::number(totals->value(QLatin1String(k)).toInt()); };
			const QString summary =
				QStringLiteral("%1 views at %2 sizes (the smallest also with a notice up), scale %3: ")
					.arg(views.size())
					.arg(sizes.size() - 1)
					.arg(dpr, 0, 'f', 2) +
				QStringLiteral("%1 clipped control(s), %2 truncated button(s), %3 squeezed, %4 covered by a "
					       "video surface, %5 surface(s) spilling, %6 page-in-page scroll(s), %7 area(s) "
					       "cutting off content they cannot scroll to, %8 clipped strip readout(s); ")
					.arg(total("clipped"), total("truncated"), total("squeezed"), total("covered"),
					     total("spills"), total("nestedPages"), total("cutOff"), total("strip")) +
				QStringLiteral("%1 label(s) narrower than their text, %2 elided by design")
					.arg(total("labels"), total("elided"));
			if (failures->isEmpty())
				pass(summary, d);
			else
				fail(summary + QStringLiteral(". First: ") + failures->first(), d);
			return;
		}
		const int sizePass = int(*index / views.size());
		const QSize size = sizes.at(sizePass);
		const bool notice = sizePass == noticePass;
		const View view = views.at(*index % views.size());
		if (*index % views.size() == 0) {
			m_window->showNormal();
			m_window->resize(size);
			m_window->qaNotice(notice ? QStringLiteral("Recording saved: a notice as wide as the page, the kind that "
								   "names a folder with a long path and wraps where it has to.")
						  : QString());
		}
		showView(view);
		after(450, [=]() {
			QApplication::processEvents();
			const LayoutReport rep = analyse(m_window);
			const QString key = view.sub.isEmpty() ? view.page : view.page + QLatin1Char('-') + view.sub;
			QJsonObject o;
			o[QStringLiteral("view")] = key;
			o[QStringLiteral("requested")] = QStringLiteral("%1x%2%3")
								.arg(size.width())
								.arg(size.height())
								.arg(notice ? QStringLiteral("+notice") : QString());
			o[QStringLiteral("actual")] =
				QStringLiteral("%1x%2").arg(m_window->width()).arg(m_window->height());
			o[QStringLiteral("controls")] = rep.controls;
			o[QStringLiteral("clipped")] = rep.clipped;
			o[QStringLiteral("squeezed")] = rep.squeezed;
			o[QStringLiteral("covered")] = rep.covered;
			o[QStringLiteral("spills")] = rep.spills;
			o[QStringLiteral("truncated")] = rep.truncated;
			o[QStringLiteral("labels")] = rep.labels;
			o[QStringLiteral("elided")] = rep.elided;
			o[QStringLiteral("strip")] = rep.strip;
			o[QStringLiteral("nested")] = rep.nested;
			o[QStringLiteral("cutOff")] = rep.cutOff;
			o[QStringLiteral("belowFold")] = rep.belowFold.size();
			if (!rep.belowFold.isEmpty()) {
				QJsonArray first;
				for (int i = 0; i < std::min<qsizetype>(8, rep.belowFold.size()); ++i)
					first.append(rep.belowFold.at(i));
				o[QStringLiteral("belowFoldFirst")] = first;
			}
			int nestedPages = 0;
			for (const QJsonValue &n : rep.nested)
				if (n.toObject().value(QStringLiteral("kind")).toString() == QLatin1String("page"))
					++nestedPages;
			auto bump = [&](const char *k, int by) {
				(*totals)[QLatin1String(k)] = totals->value(QLatin1String(k)).toInt() + by;
			};
			bump("clipped", int(rep.clipped.size()));
			bump("squeezed", int(rep.squeezed.size()));
			bump("covered", int(rep.covered.size()));
			bump("spills", int(rep.spills.size()));
			bump("truncated", int(rep.truncated.size()));
			bump("labels", int(rep.labels.size()));
			bump("elided", int(rep.elided.size()));
			bump("strip", int(rep.strip.size()));
			if (!rep.strip.isEmpty())
				failures->append(QStringLiteral("%1 at %2: status strip readout %3 clipped").arg(key, o.value(QStringLiteral("requested")).toString(),
											rep.strip.first().toObject().value(QStringLiteral("label")).toString()));
			bump("nestedPages", nestedPages);
			bump("cutOff", int(rep.cutOff.size()));
			if (!rep.cutOff.isEmpty())
				failures->append(QStringLiteral("%1 at %2: %3 cuts off content it cannot scroll to")
							 .arg(key, o.value(QStringLiteral("requested")).toString(),
							      rep.cutOff.first().toObject().value(QStringLiteral("area")).toString()));
			bump("nestedLists", int(rep.nested.size()) - nestedPages);
			if (!rep.clipped.isEmpty())
				failures->append(QStringLiteral("%1 at %2: %3").arg(key, o.value(QStringLiteral("requested")).toString(),
										rep.clipped.first().toObject().value(QStringLiteral("control")).toString()));
			if (!rep.truncated.isEmpty())
				failures->append(QStringLiteral("%1 at %2: %3 truncated").arg(key, o.value(QStringLiteral("requested")).toString(),
											rep.truncated.first().toObject().value(QStringLiteral("control")).toString()));
			const QString at = o.value(QStringLiteral("requested")).toString();
			if (!rep.squeezed.isEmpty())
				failures->append(QStringLiteral("%1 at %2: %3 squeezed").arg(key, at,
									rep.squeezed.first().toObject().value(QStringLiteral("control")).toString()));
			if (!rep.covered.isEmpty())
				failures->append(QStringLiteral("%1 at %2: %3 covered by a video surface").arg(key, at,
									rep.covered.first().toObject().value(QStringLiteral("control")).toString()));
			if (!rep.spills.isEmpty())
				failures->append(QStringLiteral("%1 at %2: %3 shows outside its area").arg(key, at,
									rep.spills.first().toObject().value(QStringLiteral("surface")).toString()));
			if (nestedPages)
				failures->append(QStringLiteral("%1 at %2: a page scrolls inside a page").arg(key, o.value(QStringLiteral("requested")).toString()));
			const bool compact = size.width() <= 1280 && size.height() <= 760;
			if (allShots || compact)
				o[QStringLiteral("screenshot")] =
					shot(m_window, QStringLiteral("layout-%1x%2%3-%4")
							       .arg(size.width())
							       .arg(size.height())
							       .arg(notice ? QStringLiteral("-notice") : QString(), key));
			results->append(o);
			++*index;
			(*step)();
		});
	};
	// The Chat page's overlay column is tallest with the overlay set up (live
	// preview, menus, scene line), so the matrix always measures that state.
	auto start = [this, step]() {
		m_window->showNormal();
		after(300, *step);
	};
	overlay::LiquidGlassOverlay *ov = overlay::LiquidGlassOverlay::instance();
	if (!ov || ov->state() != overlay::LiquidGlassOverlay::State::NotSetUp)
		return start();
	const QString probe = QDir(m_out).filePath(QStringLiteral("overlay-layout"));
	if (!writeOverlayProbe(probe))
		return fail(QStringLiteral("could not write the probe overlay"));
	ov->setUp(probe, this, [this, start](bool ok, const QString &error) {
		if (!ok)
			return fail(QStringLiteral("probe overlay not set up: %1").arg(error));
		start();
	});
}

void QaRunner::stepStage4Quit()
{
	m_watchdog.start(120000);
	BroadcastEngine *eng = m_studio->engine();
	{
		ProfileConfig p = m_studio->settings().profile();
		p.recording.directory = QDir(m_out).filePath(QStringLiteral("recordings-quit"));
		p.recording.format = QStringLiteral("mkv");
		QDir().mkpath(p.recording.directory);
		m_studio->updateProfile(p);
	}
	m_window->showMaximized();
	m_window->showPage(QStringLiteral("broadcast"));
	QString why;
	if (!m_studio->startRecording(&why)) {
		fail(QStringLiteral("The recording did not start: %1").arg(why));
		return;
	}
	waitFor([eng]() { return eng->recordingStatus().phase == OutputPhase::Active; }, 15000, [=](bool ok) {
		if (!ok) {
			fail(QStringLiteral("The recording did not become active."));
			return;
		}
		after(3000, [=]() {
			auto result = std::make_shared<QJsonObject>();
			auto clock = std::make_shared<QElapsedTimer>();
			const QString path = eng->recordingStatus().path;
			m_window->qaHoldQuit(true);
			// The close asks first; accept it once it is up.
			QTimer::singleShot(400, this, [=]() {
				QString acceptLabel;
				const QString title = answerModal(true, &acceptLabel);
				(*result)[QStringLiteral("confirmTitle")] = title;
				(*result)[QStringLiteral("confirmAccept")] = acceptLabel;
			});
			auto conn = std::make_shared<QMetaObject::Connection>();
			*conn = connect(m_window, &ui::MainWindow::quitFinished, this, [=](bool clean) {
				QObject::disconnect(*conn);
				const qint64 ms = clock->elapsed();
				m_window->qaHoldQuit(false);
				after(700, [=]() {
					const OutputStatus st = eng->recordingStatus();
					const QFileInfo file(path);
					(*result)[QStringLiteral("finishedMs")] = ms;
					(*result)[QStringLiteral("clean")] = clean;
					(*result)[QStringLiteral("recordingPhase")] = int(st.phase);
					(*result)[QStringLiteral("fileBytes")] = file.exists() ? double(file.size()) : -1.0;
					(*result)[QStringLiteral("file")] = file.fileName();
					(*result)[QStringLiteral("uiEnabledAfter")] =
						m_window->page(QStringLiteral("broadcast"))->isEnabled();
					(*result)[QStringLiteral("quittingAfter")] = m_window->quitting();
					QStringList problems;
					if (result->value(QStringLiteral("confirmTitle")).toString().isEmpty())
						problems << QStringLiteral("no confirmation was asked");
					if (result->value(QStringLiteral("closeAccepted")).toBool())
						problems << QStringLiteral("the window closed before the recording was finished");
					if (!result->value(QStringLiteral("quittingDuring")).toBool())
						problems << QStringLiteral("the window did not enter its quitting state");
					if (result->value(QStringLiteral("uiEnabledDuring")).toBool())
						problems << QStringLiteral("the workspace stayed enabled while quitting");
					if (result->value(QStringLiteral("secondCloseAsked")).toBool())
						problems << QStringLiteral("a second close asked again");
					if (!clean || st.phase != OutputPhase::Inactive)
						problems << QStringLiteral("the recording did not finish");
					if (!file.exists() || file.size() < 100000)
						problems << QStringLiteral("the recording file is missing or too small");
					if (!result->value(QStringLiteral("uiEnabledAfter")).toBool())
						problems << QStringLiteral("the workspace stayed disabled afterwards");
					if (problems.isEmpty())
						pass(QStringLiteral("Quit while recording: confirmed, window held and disabled, recording "
								    "finished %1 ms after the confirmation; file complete")
							     .arg(ms),
						     *result);
					else
						fail(problems.join(QStringLiteral("; ")), *result);
				});
			});
			clock->start();
			const bool closed = m_window->close();
			(*result)[QStringLiteral("closeAccepted")] = closed;
			(*result)[QStringLiteral("quittingDuring")] = m_window->quitting();
			(*result)[QStringLiteral("uiEnabledDuring")] = m_window->page(QStringLiteral("broadcast"))->isEnabled();
			// A second close while the recording is being finished is ignored
			// without another question.
			if (m_window->quitting()) {
				auto asked = std::make_shared<bool>(false);
				QTimer::singleShot(400, this, [asked]() {
					if (!answerModal(false).isEmpty())
						*asked = true;
				});
				m_window->close();
				QTimer::singleShot(450, this, [=]() { (*result)[QStringLiteral("secondCloseAsked")] = *asked; });
			}
		});
	});
}

void QaRunner::stepStage4NowPlaying()
{
	m_watchdog.start(60000);
	music::NowPlayingService *np = m_window->nowPlaying();
	if (!np) {
		skip(QStringLiteral("No now-playing service in this build."));
		return;
	}
	m_window->showPage(QStringLiteral("broadcast")); // no other viewer holds the reader
	static const char token = 0;
	auto offMs = std::make_shared<QVector<double>>();
	auto onMs = std::make_shared<QVector<double>>();
	auto restartMs = std::make_shared<QVector<double>>();
	auto runningAfterRestart = std::make_shared<int>(0);
	const int rounds = 12;
	auto round = std::make_shared<std::function<void(int)>>();
	auto timed = [](const std::function<void()> &fn) {
		QElapsedTimer t;
		t.start();
		fn();
		return double(t.nsecsElapsed()) / 1.0e6;
	};
	*round = [=](int i) {
		if (i >= rounds) {
			QJsonObject d;
			d[QStringLiteral("rounds")] = rounds;
			d[QStringLiteral("startMs")] = toArray(*onMs);
			d[QStringLiteral("stopMs")] = toArray(*offMs);
			d[QStringLiteral("restartAfterStopMs")] = toArray(*restartMs);
			d[QStringLiteral("stopMaxMs")] = percentile(*offMs, 1.0);
			d[QStringLiteral("restartMaxMs")] = percentile(*restartMs, 1.0);
			d[QStringLiteral("runningAfterRestart")] = *runningAfterRestart;
			d[QStringLiteral("runningAtEnd")] = np->isRunning();
			const double stopMax = percentile(*offMs, 1.0);
			QStringList problems;
			if (stopMax > 25.0)
				problems << QStringLiteral("a stop blocked the UI thread for %1 ms").arg(stopMax, 0, 'f', 1);
			if (*runningAfterRestart != rounds)
				problems << QStringLiteral("the reader ran after %1 of %2 immediate restarts")
						    .arg(*runningAfterRestart)
						    .arg(rounds);
			if (np->isRunning())
				problems << QStringLiteral("the reader still ran with no viewer");
			if (problems.isEmpty())
				pass(QStringLiteral("Media-session reader: stop at most %1 ms on the UI thread, immediate restart "
						    "at most %2 ms, %3/%3 restarts running")
					     .arg(stopMax, 0, 'f', 2)
					     .arg(percentile(*restartMs, 1.0), 0, 'f', 2)
					     .arg(rounds),
				     d);
			else
				fail(problems.join(QStringLiteral("; ")), d);
			return;
		}
		onMs->append(timed([np]() { np->setWanted(&token, true); }));
		after(350 + 37 * i, [=]() {
			offMs->append(timed([np]() { np->setWanted(&token, false); }));
			// Asked for again while the reader may still be winding down.
			restartMs->append(timed([np]() { np->setWanted(&token, true); }));
			after(250, [=]() {
				if (np->isRunning())
					++*runningAfterRestart;
				offMs->append(timed([np]() { np->setWanted(&token, false); }));
				after(150, [=]() { (*round)(i + 1); });
			});
		});
	};
	(*round)(0);
}

void QaRunner::stepStage4Insights()
{
	m_watchdog.start(90000);
	auto *insights = qobject_cast<ui::InsightsPage *>(m_window->page(QStringLiteral("insights")));
	ui::PerformanceStrip *strip = m_window->performanceStrip();
	ui::TrendTile *tile = insights ? insights->tile(QStringLiteral("render")) : nullptr;
	HealthMonitor *mon = m_window->healthMonitor();
	if (!tile || !strip || !mon) {
		fail(QStringLiteral("The Insights render tile, the performance strip or the health monitor is missing."));
		return;
	}
	if (m_studio->engine()->outputsActive()) {
		fail(QStringLiteral("An output is running, so the GPU counters are wanted anyway."));
		return;
	}
	m_window->showMaximized();

	// F-17: the GPU Engine counters (a wildcard query over every engine of every
	// process) are collected only while Insights is on screen or an output runs.
	// Phases: Insights hidden, shown, hidden again; each host sample (every 2 s)
	// is kept with the phase it was taken in. The first 4.5 s of a phase are left
	// out: a sample already under way when the page changed still belongs to
	// the phase before. Cost is the sampler's wall time per sample: its thread
	// CPU time comes in 15.6 ms ticks, too coarse for five samples.
	struct HostRow {
		int phase;
		qint64 atMs;
		quint64 queries;
		double wallMs;
		double gpuWallMs;
	};
	struct Pdh {
		QElapsedTimer clock;
		int phase = 0;
		qint64 phaseStart = 0;
		QVector<HostRow> rows;
	};
	auto pdh = std::make_shared<Pdh>();
	auto *listener = new QObject(this);
	connect(mon, &HealthMonitor::hostSampled, listener, [=]() {
		const hoststats::HostSample &h = mon->latestHost();
		if (pdh->clock.isValid() && pdh->clock.elapsed() - pdh->phaseStart >= 4500)
			pdh->rows.append({pdh->phase, pdh->clock.elapsed(), h.gpuQueries, h.sampleWallMs, h.gpuWallMs});
	});
	auto setPhase = [=](int phase, const QString &page) {
		pdh->phase = phase;
		pdh->phaseStart = pdh->clock.elapsed();
		m_window->showPage(page);
	};
	auto summarize = [=]() {
		QJsonObject out;
		QStringList problems;
		const char *names[] = {"hidden", "shown", "hiddenAgain"};
		for (int ph = 0; ph < 3; ++ph) {
			QVector<HostRow> r;
			for (const HostRow &row : pdh->rows)
				if (row.phase == ph)
					r.append(row);
			QJsonObject o;
			o[QStringLiteral("samples")] = int(r.size());
			if (r.size() >= 2) {
				const quint64 dq = r.last().queries - r.first().queries;
				const double minutes = double(r.last().atMs - r.first().atMs) / 60000.0;
				o[QStringLiteral("gpuQueries")] = double(dq);
				o[QStringLiteral("gpuQueriesPerMinute")] = minutes > 0 ? std::round(dq / minutes * 10) / 10 : 0.0;
				double wall = 0, gpuWall = 0;
				int gpuRows = 0;
				for (const HostRow &row : r) {
					wall += row.wallMs;
					if (row.gpuWallMs >= 0) {
						gpuWall += row.gpuWallMs;
						++gpuRows;
					}
				}
				o[QStringLiteral("sampleWallMsMean")] = std::round(wall / r.size() * 1000) / 1000;
				o[QStringLiteral("gpuReadMsMean")] = gpuRows ? std::round(gpuWall / gpuRows * 1000) / 1000 : -1.0;
				const bool hidden = ph != 1;
				if (hidden && dq != 0)
					problems << QStringLiteral("%1 GPU counter collection(s) while Insights was hidden").arg(dq);
				if (!hidden && dq == 0)
					problems << QStringLiteral("no GPU counter collection while Insights was shown");
			} else {
				problems << QStringLiteral("too few host samples while %1").arg(QLatin1String(names[ph]));
			}
			out[QLatin1String(names[ph])] = o;
		}
		return std::make_pair(out, problems);
	};

	pdh->clock.start();
	setPhase(0, QStringLiteral("broadcast"));
	after(14500, [=]() {
		setPhase(1, QStringLiteral("insights"));
		after(14500, [=]() {
			setPhase(2, QStringLiteral("broadcast"));
			after(14500, [=]() {
				delete listener;
				const auto pdhSummary = summarize();
				const QJsonObject pdhResult = pdhSummary.first;
				const QStringList pdhProblems = pdhSummary.second;

				// F-21: the Insights render tile and the strip show the same reading.
				m_window->showPage(QStringLiteral("insights"));
				struct Tally {
					int samples = 0;
					int unreadable = 0; // a side showed no number: not compared
					int mismatches = 0;
					qint64 longestMs = 0;
					qint64 runStart = -1;
					QElapsedTimer clock;
					QJsonArray examples;
				};
				auto t = std::make_shared<Tally>();
				auto timer = new QTimer(this);
				timer->setInterval(50);
				static const QRegularExpression number(QStringLiteral("([0-9]+\\.[0-9]+)"));
				after(1500, [=]() {
					t->clock.start();
					connect(timer, &QTimer::timeout, this, [=]() {
						const QString a = number.match(strip->renderText()).captured(1);
						const QString b = number.match(tile->valueText()).captured(1);
						++t->samples;
						const qint64 now = t->clock.elapsed();
						if (a.isEmpty() || b.isEmpty()) {
							// Two empty readings are not two equal ones.
							++t->unreadable;
							if (t->examples.size() < 5)
								t->examples.append(QStringLiteral("unreadable: strip '%1' / tile '%2'")
											   .arg(strip->renderText(), tile->valueText()));
						} else if (a != b) {
							++t->mismatches;
							if (t->runStart < 0)
								t->runStart = now;
							t->longestMs = std::max(t->longestMs, now - t->runStart);
							if (t->examples.size() < 5)
								t->examples.append(QStringLiteral("strip %1 / tile %2").arg(a, b));
						} else {
							t->runStart = -1;
						}
						if (now < 10000)
							return;
						timer->stop();
						timer->deleteLater();
						QJsonObject d{{QStringLiteral("samples"), t->samples},
							      {QStringLiteral("unreadable"), t->unreadable},
							      {QStringLiteral("mismatches"), t->mismatches},
							      {QStringLiteral("longestMismatchMs"), double(t->longestMs)},
							      {QStringLiteral("examples"), t->examples},
							      {QStringLiteral("gpuCounters"), pdhResult}};
						QStringList problems = pdhProblems;
						if (t->mismatches)
							problems << QStringLiteral("Insights and the strip disagreed in %1 of %2 samples "
										   "(longest %3 ms)")
									    .arg(t->mismatches)
									    .arg(t->samples)
									    .arg(t->longestMs);
						// At least nine samples in ten must show a number on both sides.
						if (t->samples == 0 || t->unreadable * 10 > t->samples)
							problems << QStringLiteral("no number to compare in %1 of %2 samples")
									    .arg(t->unreadable)
									    .arg(t->samples);
						const QJsonObject shown = pdhResult.value(QStringLiteral("shown")).toObject();
						if (problems.isEmpty())
							pass(QStringLiteral("GPU counters: 0 collections while Insights was hidden "
									    "(twice), %1 a minute while shown; the render tile "
									    "matched the performance strip in all %2 compared samples over 10 s")
								     .arg(shown.value(QStringLiteral("gpuQueriesPerMinute")).toDouble())
								     .arg(t->samples - t->unreadable),
							     d);
						else
							fail(problems.join(QStringLiteral("; ")), d);
					});
					timer->start();
				});
			});
		});
	});
}

// Sync offset, mono and balance set from the Audio page's inspector reach
// the source, are clamped to their ranges and survive saving and reopening
// the collection (libobs saves them with the source).
void QaRunner::stepStage4AudioProps()
{
	m_watchdog.start(60000);
	BroadcastEngine *e = m_studio->engine();
	QString err;
	const QString collection = QStringLiteral("QA Audio Properties");
	const QString previousCollection = m_studio->activeCollection();
	if (!m_studio->createCollection(collection, false, &err) || !m_studio->openCollection(collection, &err)) {
		fail(QStringLiteral("Could not open a QA collection: %1").arg(err));
		return;
	}
	const QString scene = e->createScene(QStringLiteral("Audio properties (fixture)"), &err);
	const QString tonePath = testmedia::ensureSteadyTone(QDir(m_out).filePath(QStringLiteral("media")), 330, &err);
	const QJsonObject toneSettings{{QStringLiteral("local_file"), QDir::toNativeSeparators(tonePath)},
				       {QStringLiteral("is_local_file"), true},
				       {QStringLiteral("looping"), true}};
	e->addSource(scene, QStringLiteral("ffmpeg_source"), QStringLiteral("Tone (fixture)"),
		     QString::fromUtf8(QJsonDocument(toneSettings).toJson(QJsonDocument::Compact)), &err);
	QString uuid;
	for (const SceneItemInfo &it : e->sceneItems(scene))
		if (it.name == QLatin1String("Tone (fixture)"))
			uuid = it.sourceUuid;
	if (uuid.isEmpty()) {
		fail(QStringLiteral("The fixture tone was not added: %1").arg(err));
		return;
	}
	e->setMonitoring(uuid, false, nullptr);
	e->setCurrentScene(scene);
	auto channel = [e](const QString &id) {
		for (const AudioChannelInfo &c : e->audioChannels())
			if (c.sourceUuid == id)
				return c;
		return AudioChannelInfo();
	};
	m_window->showMaximized();
	m_window->showPage(QStringLiteral("audio"));
	auto *page = qobject_cast<ui::AudioPage *>(m_window->page(QStringLiteral("audio")));
	if (!page) {
		fail(QStringLiteral("No Audio page."));
		return;
	}
	// Selected as soon as its strip exists, before the file has decoded any audio: the
	// layout is unknown then, and the inspector has to follow once it is known (libobs
	// sends no signal for that).
	auto layoutKnownAtSelection = std::make_shared<bool>(false);
	waitFor(
		[=]() {
			page->selectSource(uuid);
			if (page->selectedSource() != uuid)
				return false;
			*layoutKnownAtSelection = channel(uuid).stereoInput;
			return true;
		},
		5000, [=](bool selected) {
			if (!selected) {
				fail(QStringLiteral("The fixture tone never appeared on the Audio page."));
				return;
			}
			auto decodeClock = std::make_shared<QElapsedTimer>();
			decodeClock->start();
			waitFor([=]() { return channel(uuid).stereoInput; }, 8000, [=](bool decoded) {
				const qint64 decodedMs = decodeClock->elapsed();
				auto followClock = std::make_shared<QElapsedTimer>();
				followClock->start();
				auto *balanceFollow = page->findChild<QSlider *>(QStringLiteral("AudioBalance"));
				waitFor([=]() { return !balanceFollow || balanceFollow->isEnabled() == channel(uuid).stereoInput; },
					2000, [=](bool followed) {
					auto *sync = page->findChild<QSpinBox *>(QStringLiteral("AudioSyncOffset"));
					auto *mono = page->findChild<QCheckBox *>(QStringLiteral("AudioMono"));
					auto *balance = page->findChild<QSlider *>(QStringLiteral("AudioBalance"));
					if (!sync || !mono || !balance) {
						fail(QStringLiteral("The inspector's timing and channel controls are missing."));
						return;
					}
					QJsonObject d;
					QStringList problems;
					const AudioChannelInfo before = channel(uuid);
					d[QStringLiteral("stereoInput")] = before.stereoInput;
					d[QStringLiteral("balanceEnabled")] = balance->isEnabled();
					d[QStringLiteral("layoutKnownAtSelection")] = *layoutKnownAtSelection;
					d[QStringLiteral("decodedMs")] = decoded ? decodedMs : -1;
					d[QStringLiteral("inspectorFollowedMs")] = followed ? followClock->elapsed() : -1;
					if (!decoded)
						problems << QStringLiteral("the fixture tone never reported a stereo layout");
					if (before.syncOffsetMs != 0 || before.forceMono || std::abs(before.balance - 0.5f) > 0.001f)
						problems << QStringLiteral("a new source did not start at 0 ms, stereo, centred");
					if (!followed || balance->isEnabled() != before.stereoInput)
						problems << QStringLiteral("balance enabled state does not follow the input layout");
					// Through the controls, as a user would.
					sync->setValue(120);
					if (before.stereoInput)
						balance->setValue(30);
					mono->setChecked(true);
					const AudioChannelInfo set = channel(uuid);
					d[QStringLiteral("afterUi")] = QJsonObject{{QStringLiteral("syncOffsetMs"), set.syncOffsetMs},
										  {QStringLiteral("forceMono"), set.forceMono},
										  {QStringLiteral("balance"), double(set.balance)}};
					if (set.syncOffsetMs != 120 || !set.forceMono)
						problems << QStringLiteral("the inspector did not set the sync offset or mono");
					if (before.stereoInput && std::abs(set.balance - 0.30f) > 0.001f)
						problems << QStringLiteral("the inspector did not set the balance");
					if (balance->isEnabled())
						problems << QStringLiteral("balance stayed enabled while the source is mono");
					if (!mono->isChecked())
						problems << QStringLiteral("the Mono box did not stay ticked after it was set");
					// Ranges.
					e->setSyncOffsetMs(uuid, -5000);
					const int low = channel(uuid).syncOffsetMs;
					e->setSyncOffsetMs(uuid, 30000);
					const int high = channel(uuid).syncOffsetMs;
					e->setBalance(uuid, 1.7f);
					const float over = channel(uuid).balance;
					const bool nanRefused = !e->setBalance(uuid, std::numeric_limits<float>::quiet_NaN());
					d[QStringLiteral("clamped")] = QJsonObject{{QStringLiteral("syncLow"), low},
										  {QStringLiteral("syncHigh"), high},
										  {QStringLiteral("balanceOver"), double(over)},
										  {QStringLiteral("nanRefused"), nanRefused}};
					if (low != kSyncOffsetMinMs || high != kSyncOffsetMaxMs || std::abs(over - 1.0f) > 0.001f || !nanRefused)
						problems << QStringLiteral("values outside the ranges were not clamped or refused");
					// Saved and reopened.
					e->setSyncOffsetMs(uuid, 240);
					e->setBalance(uuid, 0.25f);
					QString saveErr;
					const bool saved = m_studio->saveCollectionNow(&saveErr);
					QString openErr;
					const bool away = m_studio->openCollection(previousCollection, &openErr);
					const bool back = m_studio->openCollection(collection, &openErr);
					const AudioChannelInfo reopened = channel(uuid);
					d[QStringLiteral("reopened")] = QJsonObject{{QStringLiteral("saved"), saved},
										   {QStringLiteral("switched"), away && back},
										   {QStringLiteral("found"), !reopened.sourceUuid.isEmpty()},
										   {QStringLiteral("syncOffsetMs"), reopened.syncOffsetMs},
										   {QStringLiteral("forceMono"), reopened.forceMono},
										   {QStringLiteral("balance"), double(reopened.balance)}};
					if (!saved || !away || !back || reopened.sourceUuid.isEmpty())
						problems << QStringLiteral("the collection could not be saved and reopened (%1%2)").arg(saveErr, openErr);
					else if (reopened.syncOffsetMs != 240 || !reopened.forceMono || std::abs(reopened.balance - 0.25f) > 0.001f)
						problems << QStringLiteral("the values did not survive saving and reopening");
					m_studio->openCollection(previousCollection, &openErr);
					if (problems.isEmpty())
						pass(QStringLiteral("Sync offset, mono and balance: Balance follows the file's layout once it has "
								    "decoded audio; set from the inspector, clamped to −950…20000 ms "
								    "and 0…1, kept after saving and reopening the collection"),
						     d);
					else
						fail(problems.join(QStringLiteral("; ")), d);
					});
				});
		});
}

} // namespace spindle::qa
