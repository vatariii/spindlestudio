// SPDX-License-Identifier: GPL-2.0-or-later
//
// Insights: system and broadcast health from the shared HealthMonitor, in
// three scopes kept apart on purpose (the broadcast, Spindle Studio's own
// processes, and the whole PC), plus the stream/recording session history.
// Every figure is measured; an absent reading says "Unavailable" and why,
// never zero. Graphs redraw only while the page is on screen.
#pragma once

#include <QFrame>
#include <QPointF>
#include <QScrollArea>
#include <QVector>

class QCheckBox;
class QGridLayout;
class QLabel;
class QPushButton;
class QToolButton;
class QTreeWidget;
class QVBoxLayout;

namespace spindle {
class HealthMonitor;
class Studio;
} // namespace spindle

namespace spindle::ui {

// Line graph of up to two series over the monitor's history window.
class Sparkline final : public QWidget {
	Q_OBJECT
public:
	explicit Sparkline(QWidget *parent = nullptr);
	struct Series {
		QVector<QPointF> points; // x = wall ms, y = value; y < 0 breaks the line
		QColor color;
		bool fill = false;
	};
	void setData(const QVector<Series> &series, qint64 windowStartMs, qint64 windowEndMs, double yMax,
		     const QString &yMaxLabel, const QString &spanLabel, double reference = -1.0);
	QSize sizeHint() const override { return {240, 72}; }

protected:
	void paintEvent(QPaintEvent *event) override;

private:
	QVector<Series> m_series;
	qint64 m_x0 = 0, m_x1 = 1;
	double m_yMax = 1.0;
	QString m_yMaxLabel;
	QString m_spanLabel;
	double m_reference = -1.0;
};

class TrendTile final : public QFrame {
	Q_OBJECT
public:
	TrendTile(const QString &key, const QString &title, const QString &tooltip, QWidget *parent = nullptr);
	void setReading(const QString &value, const QString &detail, const QString &tone = QString());
	void setUnavailable(const QString &value, const QString &why);
	Sparkline *graph() const { return m_graph; }
	QString valueText() const;
	QString detailText() const;
	bool unavailable() const { return m_unavailable; }

private:
	QLabel *m_value;
	QLabel *m_detail;
	Sparkline *m_graph;
	bool m_unavailable = false;
};

class InsightsPage final : public QScrollArea {
	Q_OBJECT

public:
	InsightsPage(Studio *studio, HealthMonitor *monitor, QWidget *parent = nullptr);

	// QA access.
	TrendTile *tile(const QString &key) const;
	QTreeWidget *processTree() const { return m_processes; }
	QTreeWidget *sessionTree() const { return m_sessions; }
	QString healthText() const;
	void refreshNow();

protected:
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;

private:
	void refreshEngine();
	void refreshEngineReadings();
	void refreshHost();
	void refreshSessions();
	void reflow();
	void exportReadings();
	void exportSessions();
	void setNote(const QString &text, const QString &tone = QString());
	QWidget *section(const QString &title, const QString &subtitle, QGridLayout **grid, QVBoxLayout *into);

	Studio *m_studio;
	HealthMonitor *m_monitor;
	QWidget *m_content;
	QLabel *m_cadence;
	QLabel *m_note;
	QLabel *m_healthChip;
	QVBoxLayout *m_issues;
	QWidget *m_issuesBox;
	QLabel *m_noIssues;
	QLabel *m_factStream;
	QLabel *m_factRecord;
	QLabel *m_factRender;
	QLabel *m_factEncode;
	QVector<QPair<QGridLayout *, QVector<QWidget *>>> m_grids;
	QVector<TrendTile *> m_tiles;
	QTreeWidget *m_processes;
	QTreeWidget *m_sessions;
	QCheckBox *m_keep;
	QPushButton *m_clear;
	QLabel *m_sessionsHint;
	QLabel *m_sampler;
	int m_columns = 0;
	bool m_dirty = true;
};

} // namespace spindle::ui
