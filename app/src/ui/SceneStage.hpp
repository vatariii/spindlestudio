// SPDX-License-Identifier: GPL-2.0-or-later
//
// The Scenes page stage manager: the open collection's scenes as cards, or as
// a plain one-line list for keyboard and screen-reader use. Each scene shows
// its source count, the Program / Preview tally, the transition a switch to it
// uses and badges for what needs attention: missing media, machine-bound
// devices and captures, plugins this build does not load and web pages held
// for review.
#pragma once

#include <QListWidget>
#include <QStringList>
#include <QVector>

namespace spindle {
class Studio;
}

namespace spindle::ui {

struct SceneCard {
	QString uuid;
	QString name;
	int sources = 0; // items in the scene (sources, nested scenes, groups)
	int hidden = 0;
	int nested = 0;
	int missingFiles = 0; // the scene's own and its sources' (filters included)
	int devices = 0;      // cameras, capture cards, audio devices
	int captures = 0;     // display, window and game capture
	int notLoaded = 0;    // items whose plugin this build does not load (kept unchanged)
	int heldPages = 0;    // web pages held for review after an import
	bool program = false;
	bool preview = false; // Studio Mode only
	QString transition;   // e.g. "Fade · 300 ms"
	bool ownTransition = false;

	QString summary() const;
	struct Badge {
		QString text;
		bool warn = false;
	};
	QVector<Badge> badges() const;
	QString tally() const; // "Program", "Preview" or empty
	QString transitionText() const;
	QString accessibleDescription() const;
};

// Reads the open collection. Cheap enough to run on every change: one
// sceneItems() call per scene and a settings read per web page source.
QVector<SceneCard> buildSceneCards(Studio *studio);

class SceneStageList final : public QListWidget {
	Q_OBJECT

public:
	explicit SceneStageList(QWidget *parent = nullptr);

	void setCards(const QVector<SceneCard> &cards);
	const QVector<SceneCard> &cards() const { return m_cards; }
	const SceneCard *cardAt(const QModelIndex &index) const;
	QString uuidAt(int row) const;
	int rowOf(const QString &uuid) const;

	void setCardView(bool cards);
	bool cardView() const { return m_cardView; }
	// Hides the scenes whose name does not contain the text (case-insensitive).
	void setFilter(const QString &text);
	int visibleCount() const;

	int cardWidth() const { return m_cardWidth; }
	int nameColumnWidth() const { return m_nameColumn; }
	int cardHeight() const;
	int rowHeight() const;

protected:
	void resizeEvent(QResizeEvent *event) override;
	void changeEvent(QEvent *event) override;

private:
	void relayout();

	QVector<SceneCard> m_cards;
	QString m_filter;
	bool m_cardView = true;
	int m_cardWidth = 240;
	int m_nameColumn = 120;
};

} // namespace spindle::ui
