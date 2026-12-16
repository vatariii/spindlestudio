// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/Icons.hpp"

#include "ui/Theme.hpp"

#include <QHash>
#include <QIconEngine>
#include <QPainter>
#include <QPixmap>
#include <QSvgRenderer>
#include <QWindow>

namespace spindle::ui {

namespace {

const QHash<QString, QString> &paths()
{
	static const QHash<QString, QString> map = {
		{"broadcast", R"(<circle cx="12" cy="12" r="2"/><path d="M8.5 15.5a5 5 0 0 1 0-7M15.5 8.5a5 5 0 0 1 0 7M5.6 18.4a9 9 0 0 1 0-12.8M18.4 5.6a9 9 0 0 1 0 12.8"/>)"},
		{"scenes", R"(<rect x="3" y="8" width="14" height="11" rx="2"/><path d="M7 5h12a2 2 0 0 1 2 2v9"/>)"},
		{"audio", R"(<path d="M4 10v4M8 7v10M12 4v16M16 8v8M20 11v2"/>)"},
		{"music", R"(<path d="M9 18V6l10-2v12"/><circle cx="7" cy="18" r="2"/><circle cx="17" cy="16" r="2"/>)"},
		{"chat", R"(<path d="M4 6a2 2 0 0 1 2-2h12a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2h-8l-4 4v-4a2 2 0 0 1-2-2z"/>)"},
		{"alerts", R"(<path d="M6 16v-5a6 6 0 0 1 12 0v5l1.5 2h-15z"/><path d="M10 20.5a2 2 0 0 0 4 0"/>)"},
		{"automation", R"(<circle cx="6" cy="6" r="2"/><circle cx="6" cy="18" r="2"/><circle cx="18" cy="12" r="2"/><path d="M8 6h2a4 4 0 0 1 4 4v0a2 2 0 0 0 2 2M8 18h2a4 4 0 0 0 4-4"/>)"},
		{"assets", R"(<rect x="3" y="5" width="18" height="14" rx="2"/><circle cx="9" cy="10" r="1.5"/><path d="M21 16l-5-5-8 8"/>)"},
		{"insights", R"(<path d="M3 20h18M6 17v-5M11 17V7M16 17v-8M20.5 17v-3"/>)"},
		{"settings", R"(<path d="M4 7h9M18 7h2M4 17h3M12 17h8"/><circle cx="15.5" cy="7" r="2.2"/><circle cx="9.5" cy="17" r="2.2"/>)"},
		{"plus", R"(<path d="M12 5v14M5 12h14"/>)"},
		{"trash", R"(<path d="M5 7h14M10 7V5h4v2M7 7l1 12h8l1-12"/>)"},
		{"duplicate", R"(<rect x="8" y="8" width="12" height="12" rx="2"/><path d="M16 8V6a2 2 0 0 0-2-2H6a2 2 0 0 0-2 2v8a2 2 0 0 0 2 2h2"/>)"},
		{"rename", R"(<path d="M4 20h4L19 9l-4-4L4 16z"/><path d="M13 7l4 4"/>)"},
		{"eye", R"(<path d="M2 12s4-6.5 10-6.5S22 12 22 12s-4 6.5-10 6.5S2 12 2 12z"/><circle cx="12" cy="12" r="3"/>)"},
		{"eye-off", R"(<path d="M3 3l18 18M10.6 6.1A9.8 9.8 0 0 1 12 6c6 0 10 6 10 6a17 17 0 0 1-3 3.6M6.6 7.6C3.9 9.4 2 12 2 12s4 6 10 6c1.4 0 2.7-.3 3.9-.8"/>)"},
		{"lock", R"(<rect x="5" y="11" width="14" height="9" rx="2"/><path d="M8 11V8a4 4 0 0 1 8 0v3"/>)"},
		{"unlock", R"(<rect x="5" y="11" width="14" height="9" rx="2"/><path d="M8 11V8a4 4 0 0 1 7.6-1.8"/>)"},
		{"up", R"(<path d="M12 19V5M6 11l6-6 6 6"/>)"},
		{"undo", R"(<path d="M9 14 4 9l5-5"/><path d="M4 9h10.5a5.5 5.5 0 0 1 0 11H11"/>)"},
		{"redo", R"(<path d="m15 14 5-5-5-5"/><path d="M20 9H9.5a5.5 5.5 0 0 0 0 11H13"/>)"},
		{"down", R"(<path d="M12 5v14M6 13l6 6 6-6"/>)"},
		{"record", R"(<circle cx="12" cy="12" r="6" fill="@C" stroke="none"/>)"},
		{"stop", R"(<rect x="7" y="7" width="10" height="10" rx="1.5" fill="@C" stroke="none"/>)"},
		{"live", R"(<circle cx="12" cy="12" r="2.5" fill="@C" stroke="none"/><path d="M7.8 16.2a6 6 0 0 1 0-8.4M16.2 7.8a6 6 0 0 1 0 8.4"/>)"},
		{"fit", R"(<path d="M4 9V4h5M15 4h5v5M20 15v5h-5M9 20H4v-5"/>)"},
		{"safe", R"(<rect x="3" y="5" width="18" height="14" rx="1.5"/><rect x="6.5" y="8.2" width="11" height="7.6" rx="0.5" stroke-dasharray="2 1.6"/>)"},
		{"preview-off", R"(<rect x="3" y="5" width="18" height="14" rx="2"/><path d="M3 3l18 18"/>)"},
		{"properties", R"(<path d="M4 7h9M18 7h2M4 17h3M12 17h8"/><circle cx="15.5" cy="7" r="2.2"/><circle cx="9.5" cy="17" r="2.2"/>)"},
		{"speaker", R"(<path d="M4 9h4l5-4v14l-5-4H4z"/><path d="M16.5 8.5a5 5 0 0 1 0 7M19 6a8.5 8.5 0 0 1 0 12"/>)"},
		{"muted", R"(<path d="M4 9h4l5-4v14l-5-4H4z"/><path d="M17 9.5l4 5M21 9.5l-4 5"/>)"},
		{"headphones", R"(<path d="M4 15v-3a8 8 0 0 1 16 0v3"/><rect x="3" y="14" width="4" height="6" rx="1.5"/><rect x="17" y="14" width="4" height="6" rx="1.5"/>)"},
		{"chevron-left", R"(<path d="M15 6l-6 6 6 6"/>)"},
		{"chevron-right", R"(<path d="M9 6l6 6-6 6"/>)"},
		{"warning", R"(<path d="M12 4l9 16H3z"/><path d="M12 10v4M12 17v.5"/>)"},
		{"info", R"(<circle cx="12" cy="12" r="9"/><path d="M12 11v5M12 8v.5"/>)"},
		{"folder", R"(<path d="M3 7a2 2 0 0 1 2-2h4l2 2h8a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z"/>)"},
		{"import", R"(<path d="M12 4v11M7 10l5 5 5-5M5 20h14"/>)"},
		{"reset", R"(<path d="M4 12a8 8 0 1 0 2.3-5.6M4 4v4h4"/>)"},
		{"check", R"(<path d="M5 12.5l4.5 4.5L19 7.5"/>)"},
		{"filter", R"(<path d="M4 5h16l-6 7.5V19l-4-2v-4.5z"/>)"},
		{"close", R"(<path d="M18 6 6 18"/><path d="m6 6 12 12"/>)"},
		{"key", R"(<circle cx="8" cy="15" r="4"/><path d="M11 12l8-8M16 7l2 2M14 9l2 2"/>)"},
		{"link", R"(<path d="M10 14a4 4 0 0 0 5.7 0l3-3a4 4 0 0 0-5.7-5.7l-1 1M14 10a4 4 0 0 0-5.7 0l-3 3a4 4 0 0 0 5.7 5.7l1-1"/>)"},
		{"activity", R"(<path d="M3 12h4l3-7 4 14 3-7h4"/>)"},
		{"globe", R"(<circle cx="12" cy="12" r="9"/><path d="M3 12h18M12 3a14 14 0 0 1 0 18M12 3a14 14 0 0 0 0 18"/>)"},
		{"film", R"(<rect x="4" y="4" width="16" height="16" rx="2"/><path d="M8 4v16M16 4v16M4 9h4M4 15h4M16 9h4M16 15h4"/>)"},
		{"pattern", R"(<rect x="3" y="5" width="18" height="14" rx="2"/><path d="M9 5v14M15 5v14"/><rect x="5" y="15" width="3" height="2" fill="@C" stroke="none"/>)"},
		{"transition", R"(<rect x="3" y="6" width="9" height="12" rx="1.5"/><rect x="12" y="6" width="9" height="12" rx="1.5" stroke-dasharray="2 1.6"/>)"},
		{"search", R"(<circle cx="11" cy="11" r="6"/><path d="M15.5 15.5L20 20"/>)"},
		{"star", R"(<path d="M12 4l2.4 5 5.4.6-4 3.7 1.1 5.4L12 16l-4.9 2.7 1.1-5.4-4-3.7 5.4-.6z"/>)"},
		{"grid", R"(<rect x="4" y="4" width="7" height="7" rx="1"/><rect x="13" y="4" width="7" height="7" rx="1"/><rect x="4" y="13" width="7" height="7" rx="1"/><rect x="13" y="13" width="7" height="7" rx="1"/>)"},
		{"list", R"(<path d="M9 6h11M9 12h11M9 18h11M4.5 6h.5M4.5 12h.5M4.5 18h.5"/>)"},
		{"play", R"(<path d="M8 5v14l11-7z" fill="@C" stroke="none"/>)"},
		{"pause", R"(<rect x="7" y="5" width="3.5" height="14" rx="1" fill="@C" stroke="none"/><rect x="13.5" y="5" width="3.5" height="14" rx="1" fill="@C" stroke="none"/>)"},
		{"next", R"(<path d="M6 5v14l9-7z" fill="@C" stroke="none"/><path d="M18 5v14"/>)"},
		{"previous", R"(<path d="M18 5v14L9 12z" fill="@C" stroke="none"/><path d="M6 5v14"/>)"},
		{"refresh", R"(<path d="M20 12a8 8 0 1 1-2.3-5.6M20 4v4h-4"/>)"},
		{"external", R"(<path d="M14 4h6v6M20 4l-9 9M18 14v4a2 2 0 0 1-2 2H6a2 2 0 0 1-2-2V8a2 2 0 0 1 2-2h4"/>)"},
		{"panel-left", R"(<rect x="3" y="4" width="18" height="16" rx="2"/><path d="M9 4v16"/>)"},
		{"panel-right", R"(<rect x="3" y="4" width="18" height="16" rx="2"/><path d="M15 4v16"/>)"},
		{"panel-bottom", R"(<rect x="3" y="4" width="18" height="16" rx="2"/><path d="M3 15h18"/>)"},
		{"layout", R"(<rect x="3" y="4" width="18" height="16" rx="2"/><path d="M9 4v16M9 13h12"/>)"},
		{"reply", R"(<path d="M10 7L5 12l5 5"/><path d="M5 12h9a5 5 0 0 1 5 5v1"/>)"},
		{"timeout", R"(<circle cx="12" cy="13" r="7"/><path d="M12 9v4l2.5 1.5M10 3h4"/>)"},
		{"more", R"(<circle cx="5" cy="12" r="1.4" fill="@C"/><circle cx="12" cy="12" r="1.4" fill="@C"/><circle cx="19" cy="12" r="1.4" fill="@C"/>)"},
		{"grip", R"(<circle cx="9" cy="6" r="1.3" fill="@C"/><circle cx="15" cy="6" r="1.3" fill="@C"/><circle cx="9" cy="12" r="1.3" fill="@C"/><circle cx="15" cy="12" r="1.3" fill="@C"/><circle cx="9" cy="18" r="1.3" fill="@C"/><circle cx="15" cy="18" r="1.3" fill="@C"/>)"},
		{"route", R"(<circle cx="6" cy="6" r="2"/><circle cx="6" cy="18" r="2"/><path d="M8 6h4a4 4 0 0 1 4 4v8M8 18h4M14 16l2 2 2-2"/>)"},
		{"type-color", R"(<circle cx="12" cy="12" r="8"/><path d="M12 4a8 8 0 0 0 0 16z" fill="@C"/>)"},
		{"type-image", R"(<rect x="3" y="5" width="18" height="14" rx="2"/><circle cx="9" cy="10" r="1.5"/><path d="M21 16l-5-5-8 8"/>)"},
		{"type-slideshow", R"(<rect x="5" y="7" width="16" height="12" rx="2"/><path d="M3 15V7a2 2 0 0 1 2-2h12"/>)"},
		{"type-media", R"(<rect x="3" y="5" width="18" height="14" rx="2"/><path d="M10 9l5 3-5 3z" fill="@C"/>)"},
		{"type-text", R"(<path d="M5 6h14M12 6v13M9 19h6"/>)"},
		{"type-display", R"(<rect x="3" y="4" width="18" height="12" rx="2"/><path d="M9 20h6M12 16v4"/>)"},
		{"type-window", R"(<rect x="3" y="5" width="18" height="14" rx="2"/><path d="M3 9h18M6 7h.5M8.5 7h.5"/>)"},
		{"type-game", R"(<path d="M6 8.5h12a3 3 0 0 1 3 3l-.8 4.2a2 2 0 0 1-3.5.9L15 14.5H9l-1.7 2.1a2 2 0 0 1-3.5-.9L3 11.5a3 3 0 0 1 3-3z"/><path d="M8 10.5v3M6.5 12h3M15.5 12h.5M17.5 12h.5"/>)"},
		{"type-camera", R"(<rect x="3" y="7" width="13" height="10" rx="2"/><path d="M16 11l5-3v8l-5-3z"/>)"},
		{"type-mic", R"(<rect x="9" y="3" width="6" height="11" rx="3"/><path d="M5 11a7 7 0 0 0 14 0M12 18v3"/>)"},
		{"type-speaker", R"(<path d="M4 9h4l5-4v14l-5-4H4z"/><path d="M16.5 8.5a5 5 0 0 1 0 7"/>)"},
		{"type-app-audio", R"(<rect x="3" y="4" width="11" height="11" rx="2"/><path d="M16 12h2l3-2.5v9L18 16h-2z"/>)"},
		{"type-scene", R"(<rect x="3" y="8" width="14" height="11" rx="2"/><path d="M7 5h12a2 2 0 0 1 2 2v9"/>)"},
		{"type-group", R"(<rect x="3" y="3" width="8" height="8" rx="1.5"/><rect x="13" y="3" width="8" height="8" rx="1.5"/><rect x="3" y="13" width="8" height="8" rx="1.5"/><rect x="13" y="13" width="8" height="8" rx="1.5"/>)"},
		{"type-unknown", R"(<rect x="4" y="4" width="16" height="16" rx="3" stroke-dasharray="3 2.2"/><path d="M10 10a2 2 0 1 1 2.8 1.8c-.5.3-.8.7-.8 1.2M12 16v.5"/>)"},
	};
	return map;
}

QByteArray svgFor(const QString &name, const QColor &color)
{
	QString body = paths().value(name, paths().value(QStringLiteral("type-unknown")));
	const QString c = color.name(QColor::HexRgb);
	body.replace(QLatin1String("@C"), c);
	return QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 24 24\" fill=\"none\" "
			      "stroke=\"%1\" stroke-width=\"1.75\" stroke-linecap=\"round\" stroke-linejoin=\"round\">%2</svg>")
		.arg(c, body)
		.toUtf8();
}

class SvgIconEngine final : public QIconEngine {
public:
	SvgIconEngine(QString name, QColor fixed) : m_name(std::move(name)), m_fixed(std::move(fixed)) {}

	void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State state) override
	{
		QSvgRenderer renderer(svgFor(m_name, colorFor(mode, state)));
		renderer.render(painter, rect);
	}

	QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
	{
		return scaledPixmap(size, mode, state, 1.0);
	}

	QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state, qreal scale) override
	{
		const QSize device = size * scale;
		QPixmap pm(device);
		pm.fill(Qt::transparent);
		{
			QPainter p(&pm);
			p.setRenderHint(QPainter::Antialiasing);
			paint(&p, QRect(QPoint(0, 0), device), mode, state);
		}
		pm.setDevicePixelRatio(scale);
		return pm;
	}

	QIconEngine *clone() const override { return new SvgIconEngine(m_name, m_fixed); }

private:
	QColor colorFor(QIcon::Mode mode, QIcon::State state) const
	{
		if (mode == QIcon::Disabled)
			return QColor(0x4a, 0x48, 0x58);
		if (m_fixed.isValid())
			return m_fixed;
		if (state == QIcon::On)
			return theme::lilac;
		if (mode == QIcon::Active || mode == QIcon::Selected)
			return theme::text0;
		return theme::text1;
	}

	QString m_name;
	QColor m_fixed;
};

} // namespace

QIcon icon(const QString &name)
{
	return QIcon(new SvgIconEngine(name, QColor()));
}

QIcon icon(const QString &name, const QColor &color)
{
	return QIcon(new SvgIconEngine(name, color));
}

QString iconForSourceType(const QString &typeId)
{
	static const QHash<QString, QString> map = {
		{"color_source", "type-color"},
		{"image_source", "type-image"},
		{"slideshow", "type-slideshow"},
		{"ffmpeg_source", "type-media"},
		{"vlc_source", "type-media"},
		{"text_gdiplus", "type-text"},
		{"text_ft2_source", "type-text"},
		{"monitor_capture", "type-display"},
		{"window_capture", "type-window"},
		{"game_capture", "type-game"},
		{"dshow_input", "type-camera"},
		{"wasapi_input_capture", "type-mic"},
		{"wasapi_output_capture", "type-speaker"},
		{"wasapi_process_output_capture", "type-app-audio"},
		{"scene", "type-scene"},
		{"group", "type-group"},
		{"browser_source", "globe"},
		{"spindle_test_pattern", "pattern"},
		{"tonearm_now_playing", "music"},
	};
	return map.value(typeId, QStringLiteral("type-unknown"));
}

} // namespace spindle::ui
