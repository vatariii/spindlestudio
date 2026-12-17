// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 4 QA step s4minimize (S4-30). A minimized window shows nothing, so
// the program preview stops drawing and presenting until the window comes
// back, as OBS Studio's preview does; the preview switch stays as the user
// left it. The window is minimized and restored with ShowWindow flags that
// never activate it, so the step takes no focus from anyone.
#include "qa/QaRunner.hpp"

#include "engine/ObsPreview.hpp"
#include "ui/BroadcastPage.hpp"
#include "ui/MainWindow.hpp"

#include <memory>

#include <windows.h>

namespace spindle::qa {

using engine::ObsPreview;

void QaRunner::stepStage4Minimize()
{
	m_watchdog.start(60000);
	ui::BroadcastPage *page = m_window->broadcastPage();
	m_window->showMaximized();
	m_window->showPage(QStringLiteral("broadcast"));
	page->setPreviewEnabled(true);

	auto d = std::make_shared<QJsonObject>();
	auto problems = std::make_shared<QStringList>();
	auto expect = [problems](bool ok, const QString &what) {
		if (!ok)
			problems->append(what);
		return ok;
	};
	const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());
	auto draws = []() { return ObsPreview::churn().draws; };
	// Draws over the next second, after a short settle for a frame in flight.
	auto countSecond = [this, draws](std::function<void(quint64)> then) {
		after(400, [this, draws, then]() {
			const quint64 start = draws();
			after(1000, [draws, start, then]() { then(draws() - start); });
		});
	};
	auto finish = [=]() {
		if (IsIconic(hwnd))
			ShowWindow(hwnd, SW_SHOWNOACTIVATE);
		m_window->showMaximized();
		if (problems->isEmpty())
			pass(QStringLiteral("The preview stops drawing while the window is minimized and resumes when it "
					    "comes back; the preview switch is unchanged"),
			     *d);
		else
			fail(problems->join(QStringLiteral("; ")), *d);
	};

	after(1500, [=]() {
		countSecond([=](quint64 shown) {
			(*d)[QStringLiteral("drawsPerSecondShown")] = double(shown);
			expect(shown >= 20, QStringLiteral("the preview drew %1 time(s) in a second while shown").arg(shown));
			ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
			waitFor([this]() { return m_window->isMinimized(); }, 5000, [=](bool minimized) {
				(*d)[QStringLiteral("minimized")] = minimized;
				if (!expect(minimized, QStringLiteral("the window did not minimize")))
					return finish();
				countSecond([=](quint64 hidden) {
					(*d)[QStringLiteral("drawsPerSecondMinimized")] = double(hidden);
					expect(hidden == 0,
					       QStringLiteral("the preview drew %1 time(s) in a second while minimized").arg(hidden));
					ShowWindow(hwnd, SW_SHOWNOACTIVATE);
					waitFor([this]() { return !m_window->isMinimized(); }, 5000, [=](bool restored) {
						(*d)[QStringLiteral("restored")] = restored;
						if (!expect(restored, QStringLiteral("the window did not come back")))
							return finish();
						countSecond([=](quint64 back) {
							(*d)[QStringLiteral("drawsPerSecondRestored")] = double(back);
							expect(back >= 20,
							       QStringLiteral("the preview drew %1 time(s) in a second after restoring")
								       .arg(back));
							auto *preview = qobject_cast<ObsPreview *>(page->previewWidget());
							const bool on = preview && preview->renderingEnabled();
							(*d)[QStringLiteral("previewSwitchOn")] = on;
							expect(on, QStringLiteral("the preview switch changed"));
							finish();
						});
					});
				});
			});
		});
	});
}

} // namespace spindle::qa
