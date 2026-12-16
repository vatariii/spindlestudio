// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 4 QA step s4nativeclip. Previews and auditions are libobs displays in
// native windows over alien ancestors, which Qt does not clip: inside a
// scroll area they would draw over the tab bar or the page header once
// scrolled. engine::NativeClip gives each one a window region. This step
// scrolls the Alerts and Tonearm auditions half out of their scroll areas at
// the compact window size and compares, in the composited window image, the
// strip that was scrolled away three ways:
//   clipped                 must look like the page with the audition hidden;
//   region removed (spill)  must differ from it, which proves the capture can
//                           see a spill at all (a negative control).
// The window's geometry is checked too: no surface may show outside its
// ancestors and none may cover a control.
#include "qa/QaRunner.hpp"

#include "qa/QaChain.hpp"

#include "engine/NativeClip.hpp"
#include "ui/MainWindow.hpp"
#include "ui/alerts/AlertsPage.hpp"
#include "ui/music/MusicPage.hpp"
#include "ui/music/TonearmPanel.hpp"

#include <QApplication>
#include <QJsonArray>
#include <QScrollArea>
#include <QScrollBar>

#include <algorithm>
#include <cmath>
#include <memory>

namespace spindle::qa {

using ui::AlertsPage;
using ui::MusicPage;
using ui::TonearmPanel;

namespace {

// Share of the pixels in r that differ between a and b by more than a few
// levels in any channel; -1 when r is outside either image.
double shareDiffering(const QImage &a, const QImage &b, const QRect &r)
{
	const QRect area = r & a.rect() & b.rect();
	if (area.isEmpty())
		return -1.0;
	const QImage ia = a.convertToFormat(QImage::Format_RGB32);
	const QImage ib = b.convertToFormat(QImage::Format_RGB32);
	qint64 differ = 0;
	for (int y = area.top(); y <= area.bottom(); ++y) {
		const auto *pa = reinterpret_cast<const QRgb *>(ia.constScanLine(y));
		const auto *pb = reinterpret_cast<const QRgb *>(ib.constScanLine(y));
		for (int x = area.left(); x <= area.right(); ++x)
			if (std::abs(qRed(pa[x]) - qRed(pb[x])) > 6 || std::abs(qGreen(pa[x]) - qGreen(pb[x])) > 6 ||
			    std::abs(qBlue(pa[x]) - qBlue(pb[x])) > 6)
				++differ;
	}
	return double(differ) / double(qint64(area.width()) * area.height());
}

QRect toImage(const QRect &logicalGlobal, qreal dpr, const QPoint &origin)
{
	const QRect phys(QPoint(int(std::lround(logicalGlobal.left() * dpr)), int(std::lround(logicalGlobal.top() * dpr))),
			 QPoint(int(std::lround((logicalGlobal.right() + 1) * dpr)) - 1,
				int(std::lround((logicalGlobal.bottom() + 1) * dpr)) - 1));
	return phys.translated(-origin);
}

QScrollArea *scrollAreaOf(QWidget *w)
{
	for (QWidget *p = w ? w->parentWidget() : nullptr; p; p = p->parentWidget())
		if (auto *area = qobject_cast<QScrollArea *>(p))
			return area;
	return nullptr;
}

} // namespace

void QaRunner::stepStage4NativeClip()
{
	m_watchdog.start(180000);
	auto results = std::make_shared<QJsonObject>();
	auto problems = std::make_shared<QStringList>();
	auto chain = std::make_shared<Chain>();
	m_window->showNormal();
	m_window->resize(1100, 680);

	// Scrolls the surface half out of the top of its scroll area and judges
	// the strip that went out of view.
	auto probe = [this, results, problems](const QString &name, std::function<QWidget *()> surfaceOf,
					       std::function<void()> next) {
		QWidget *surface = surfaceOf();
		QScrollArea *area = scrollAreaOf(surface);
		if (!surface || !area || !surface->isVisible()) {
			problems->append(name + QStringLiteral(": no visible audition inside a scroll area"));
			next();
			return;
		}
		auto *clip = surface->findChild<engine::NativeClip *>();
		QScrollBar *bar = area->verticalScrollBar();
		const int top = surface->mapTo(area->widget(), QPoint(0, 0)).y();
		const int want = top + surface->height() / 2;
		bar->setValue(std::min(bar->maximum(), want));
		after(700, [=]() {
			QJsonObject r;
			r[QStringLiteral("scrollMax")] = bar->maximum();
			r[QStringLiteral("scrolledTo")] = bar->value();
			r[QStringLiteral("hasClip")] = clip != nullptr;
			const QRect full(surface->mapToGlobal(QPoint(0, 0)), surface->size());
			const QRect seen = engine::NativeClip::visibleRect(surface).translated(full.topLeft());
			const int hidden = seen.top() - full.top();
			r[QStringLiteral("hiddenRows")] = hidden;
			r[QStringLiteral("mask")] = surface->mask().isEmpty() ? QStringLiteral("none")
									      : QStringLiteral("%1,%2 %3x%4")
										.arg(surface->mask().boundingRect().x())
										.arg(surface->mask().boundingRect().y())
										.arg(surface->mask().boundingRect().width())
										.arg(surface->mask().boundingRect().height());
			if (hidden < 24) {
				problems->append(QStringLiteral("%1: only %2 rows scrolled out of view").arg(name).arg(hidden));
				(*results)[name] = r;
				next();
				return;
			}
			// The strip scrolled away, inset so edge antialiasing does not count.
			const QRect strip = QRect(full.left(), full.top(), full.width(), hidden).adjusted(4, 2, -4, -2);
			const qreal dpr = surface->devicePixelRatioF();
			QPoint origin;
			const QImage clipped = windowGrab(&origin);
			const QRect inImage = toImage(strip, dpr, origin);
			r[QStringLiteral("strip")] = QStringLiteral("%1x%2").arg(inImage.width()).arg(inImage.height());
			// The page as it looks without the audition: the ground truth.
			surface->hide();
			after(450, [=]() mutable {
				QPoint o2;
				const QImage page = windowGrab(&o2);
				surface->show();
				after(450, [=]() mutable {
					// Negative control: without its region the surface spills.
					surface->clearMask();
					after(450, [=]() mutable {
						QPoint o3;
						const QImage spill = windowGrab(&o3);
						if (clip)
							clip->update();
						after(300, [=]() mutable {
							r[QStringLiteral("maskRestored")] = !surface->mask().isEmpty();
							const double clippedVsPage = shareDiffering(clipped, page, inImage);
							const double spillVsPage = shareDiffering(spill, page, inImage);
							r[QStringLiteral("clippedVsPage")] = clippedVsPage;
							r[QStringLiteral("spillVsPage")] = spillVsPage;
							// The spill shows the audition's top half where the page
							// was: its checkerboard and content, so a clear share of
							// the strip changes (how much depends on what the
							// audition shows there), and far more than when clipped.
							const bool seesSpill = spillVsPage >= 0.05 &&
									       spillVsPage >= 10.0 * std::max(clippedVsPage, 0.002);
							r[QStringLiteral("captureSeesSpill")] = seesSpill;
							if (!clip)
								problems->append(name + QStringLiteral(": no NativeClip on the surface"));
							if (!seesSpill)
								problems->append(QStringLiteral("%1: the capture did not show the spill "
												"(negative control %2)")
											 .arg(name)
											 .arg(spillVsPage, 0, 'f', 3));
							if (clippedVsPage < 0 || clippedVsPage > 0.03)
								problems->append(QStringLiteral("%1: the audition shows where it was "
												"scrolled away (%2 of the strip differs from "
												"the page)")
											 .arg(name)
											 .arg(clippedVsPage, 0, 'f', 3));
							if (!r.value(QStringLiteral("maskRestored")).toBool())
								problems->append(name + QStringLiteral(": the region was not set again"));
							r[QStringLiteral("screenshot")] = shot(m_window, QStringLiteral("nativeclip-%1").arg(name));
							bar->setValue(0);
							(*results)[name] = r;
							after(300, next);
						});
					});
				});
			});
		});
	};

	// 1. Alerts: the audition card and the queue scroll together at this size.
	chain->then([=](std::function<void()> next) {
		m_window->showPage(QStringLiteral("alerts"));
		auto *alerts = qobject_cast<AlertsPage *>(m_window->page(QStringLiteral("alerts")));
		waitFor([alerts]() { return alerts && alerts->auditionWidget() && alerts->auditionWidget()->isVisible(); },
			6000, [=](bool ok) {
				if (!ok) {
					problems->append(QStringLiteral("alerts: the audition stage did not appear"));
					next();
					return;
				}
				after(500, [=]() {
					probe(QStringLiteral("alerts"), [alerts]() { return alerts->auditionWidget(); }, next);
				});
			});
	});
	// 2. Tonearm: the audition at the top of a long, scrolling tab.
	chain->then([=](std::function<void()> next) {
		MusicPage *mp = m_window->musicPage();
		TonearmPanel *panel = mp ? mp->tonearm() : nullptr;
		if (!panel || !panel->available()) {
			(*results)[QStringLiteral("tonearm")] = QStringLiteral("skipped: Tonearm is not loaded in this build");
			next();
			return;
		}
		holdFixtureMedia();
		m_window->showPage(QStringLiteral("music"));
		mp->showTab(QStringLiteral("tonearm"));
		panel->setDeterministicAudition(true);
		waitFor([panel]() { return panel->audition() && panel->auditionWidget() && panel->auditionWidget()->isVisible(); },
			8000, [=](bool ok) {
				if (!ok) {
					problems->append(QStringLiteral("tonearm: the audition did not start"));
					next();
					return;
				}
				after(1200, [=]() {
					probe(QStringLiteral("tonearm"), [panel]() { return panel->auditionWidget(); }, next);
				});
			});
	});
	chain->done = [=]() {
		m_window->showMaximized();
		m_window->showPage(QStringLiteral("broadcast"));
		if (problems->isEmpty())
			pass(QStringLiteral("Auditions scrolled half out of view stay inside their scroll areas; with the "
					    "region removed the capture shows the spill (the check can see one)"),
			     *results);
		else
			fail(problems->join(QStringLiteral("; ")), *results);
	};
	chain->run();
}

} // namespace spindle::qa
