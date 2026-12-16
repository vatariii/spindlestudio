// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/alerts/AlertsPage.hpp"

#include "alerts/AlertEngine.hpp"
#include "app/Studio.hpp"
#include "engine/BroadcastEngine.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QButtonGroup>
#include <QCheckBox>
#include <QColorDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QProgressBar>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QTabWidget>
#include <QSlider>
#include <QSpinBox>
#include <QStandardPaths>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace spindle::ui {

using alerts::AlertEngine;
using alerts::AlertItem;
using alerts::AlertStatus;
using alerts::KindRule;

namespace {

QElapsedTimer g_auditionClock;
bool g_auditionSawPlaying = false;
// How often the stage is asked whether both files are open, and for how long.
constexpr int kAuditionReadyPollMs = 15;
constexpr qint64 kAuditionReadyTimeoutMs = 4000;

QFrame *card(QWidget *parent)
{
	auto *f = new QFrame(parent);
	f->setObjectName(QStringLiteral("Card"));
	return f;
}

QVBoxLayout *cardLayout(QFrame *f)
{
	auto *v = new QVBoxLayout(f);
	v->setContentsMargins(18, 16, 18, 16);
	v->setSpacing(10);
	return v;
}

QLabel *rowLabel(const QString &text, QWidget *parent, int width = 104)
{
	auto *l = label(text, "Muted", parent);
	l->setFixedWidth(width);
	return l;
}

// Settings column labels are narrower so the column fits without clipping.
constexpr int kSideLabel = 78;
constexpr int kMinStageHeight = 150;
const QString kStageHint = QStringLiteral("Choose an event and press Play to see its alert here.");

// A value readout wide enough for its widest text in its own (monospace) font.
void fitReadout(QLabel *l, const QString &widest)
{
	l->ensurePolished();
	l->setFixedWidth(l->fontMetrics().horizontalAdvance(widest) + 4);
	l->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
}

// A number field that keeps its own width instead of stretching across the column.
void compactField(QWidget *w)
{
	w->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
	w->setMinimumWidth(104);
}

QString shortName(const QString &path)
{
	return path.isEmpty() ? QString() : QFileInfo(path).fileName();
}

QString seconds(double s)
{
	if (s <= 0)
		return QString();
	return QStringLiteral("%1 s").arg(QLocale().toString(s, 'f', s < 10 ? 1 : 0));
}

QString itemTitle(const AlertItem &item)
{
	QString who = item.name;
	if (item.others > 0)
		who += item.others == 1 ? QStringLiteral(" and 1 other") : QStringLiteral(" and %1 others").arg(item.others);
	QString t = alerts::alertKindLabel(item.kind);
	if (item.kind == QLatin1String("bits") || item.kind == QLatin1String("gift") || item.kind == QLatin1String("raid") ||
	    item.kind == QLatin1String("resub"))
		t += QStringLiteral(" %1").arg(QLocale().toString(item.amount));
	return QStringLiteral("%1%2 · %3").arg(item.test ? QStringLiteral("TEST  ") : QString(), t, who);
}

bool running(engine::MediaState s)
{
	return s == engine::MediaState::Playing || s == engine::MediaState::Opening || s == engine::MediaState::Buffering;
}

void setColorButton(QPushButton *b, const QColor &c)
{
	b->setProperty("color", c);
	b->setText(c.name().toUpper());
	b->setStyleSheet(QStringLiteral("QPushButton { border-left: 14px solid %1; }").arg(c.name()));
}

// The settings column: 412 px where there is room, whatever its pages would like,
// and down to 352 px (never below what its pages need) on a narrow page.
class InspectorTabs final : public QTabWidget {
public:
	using QTabWidget::QTabWidget;
	QSize sizeHint() const override { return {412, QTabWidget::sizeHint().height()}; }
	QSize minimumSizeHint() const override
	{
		const QSize m = QTabWidget::minimumSizeHint();
		return {std::max(352, m.width()), m.height()};
	}
};

} // namespace

// =============================================================================================
// AlertsPage
// =============================================================================================

AlertsPage::AlertsPage(AlertEngine *engine, QWidget *parent) : QFrame(parent), m_engine(engine)
{
	setObjectName(QStringLiteral("AlertsPage"));
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(28, 24, 28, 20);
	lay->setSpacing(14);

	// --- header --------------------------------------------------------------------------
	auto *titleRow = new QHBoxLayout;
	titleRow->setSpacing(10);
	titleRow->addWidget(label(QStringLiteral("Alerts"), "PageTitle", this));
	m_chip = chip(QString(), QString(), this);
	titleRow->addWidget(m_chip);
	titleRow->addStretch(1);
	m_onStream = button(QString(), QStringLiteral("primary"), this);
	connect(m_onStream, &QPushButton::clicked, this, &AlertsPage::toggleOnStream);
	titleRow->addWidget(m_onStream);
	lay->addLayout(titleRow);

	// --- body ----------------------------------------------------------------------------
	auto *body = new QHBoxLayout;
	body->setSpacing(18);
	// The audition and the queue scroll together only when even the smallest
	// stage does not fit above a usable queue (a short or scaled window).
	// Otherwise fitStage sizes the stage so that the column fits exactly.
	m_leftScroll = new ColumnScrollArea(10, this);
	m_leftScroll->setObjectName(QStringLiteral("AlertsStageScroll"));
	m_leftScroll->setStyleSheet(QStringLiteral("QScrollArea#AlertsStageScroll, QScrollArea#AlertsStageScroll > "
						   "QWidget > QWidget { background: transparent; }"));
	auto *leftHost = new QWidget(m_leftScroll);
	auto *left = new QVBoxLayout(leftHost);
	left->setContentsMargins(0, 0, 0, 0);
	left->setSpacing(14);
	m_stageCard = buildStageCard();
	m_queueCard = buildQueueCard();
	left->addWidget(m_stageCard);
	left->addWidget(m_queueCard, 1);
	m_leftScroll->setWidget(leftHost);
	body->addWidget(m_leftScroll, 1);

	// Settings: three short tabs instead of one long column, so each part is
	// reachable without a long scroll on a small or scaled screen. A tab
	// scrolls only when even it does not fit (one level of scrolling).
	m_inspector = new InspectorTabs(this);
	m_inspector->setObjectName(QStringLiteral("AlertsInspector"));
	m_inspector->setDocumentMode(true);
	// 412 px where there is room; on a narrow page it gives up to 60 px before
	// the stage column would have to cut its cards (InspectorTabs).
	m_inspector->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
	m_inspector->setAccessibleName(QStringLiteral("Alert settings"));
	auto addTab = [this](const QString &title, const QString &key, std::initializer_list<QWidget *> cards) {
		auto *scroll = new ColumnScrollArea(12, m_inspector);
		scroll->setObjectName(QStringLiteral("AlertsSettingsScroll"));
		scroll->setProperty("tabKey", key);
		scroll->setStyleSheet(QStringLiteral("QScrollArea#AlertsSettingsScroll, QScrollArea#AlertsSettingsScroll > "
						     "QWidget > QWidget { background: transparent; }"));
		auto *host = new QWidget(scroll);
		auto *v = new QVBoxLayout(host);
		v->setContentsMargins(0, 4, 0, 0);
		v->setSpacing(14);
		for (QWidget *c : cards) {
			c->setParent(host);
			v->addWidget(c);
		}
		v->addStretch(1);
		scroll->setWidget(host);
		m_inspector->addTab(scroll, title);
	};
	addTab(QStringLiteral("Setup"), QStringLiteral("setup"), {buildStreamCard(), buildPackCard()});
	addTab(QStringLiteral("Events"), QStringLiteral("events"), {buildKindsCard()});
	addTab(QStringLiteral("Look"), QStringLiteral("look"), {buildPlacementCard()});
	body->addWidget(m_inspector);
	lay->addLayout(body, 1);

	m_auditionTimer.setInterval(100);
	connect(&m_auditionTimer, &QTimer::timeout, this, &AlertsPage::pollAudition);
	m_progressTimer.setInterval(200);
	connect(&m_progressTimer, &QTimer::timeout, this, &AlertsPage::refreshQueue);

	connect(m_engine, &AlertEngine::changed, this, &AlertsPage::refresh);
	connect(m_engine, &AlertEngine::queueChanged, this, &AlertsPage::refreshQueue);
	if (engine::BroadcastEngine *e = m_engine->studio() ? m_engine->studio()->engine() : nullptr) {
		connect(e, &engine::BroadcastEngine::currentSceneChanged, this, &AlertsPage::refresh);
		connect(e, &engine::BroadcastEngine::streamingStatusChanged, this, &AlertsPage::updateAudible);
		connect(e, &engine::BroadcastEngine::recordingStatusChanged, this, &AlertsPage::updateAudible);
	}
	refresh();
}

AlertsPage::~AlertsPage()
{
	stopAudition();
	m_stage.reset();
}

// --- cards -----------------------------------------------------------------------------------

QFrame *AlertsPage::buildStageCard()
{
	QFrame *f = card(this);
	f->setAccessibleName(QStringLiteral("Alert audition"));
	QVBoxLayout *v = cardLayout(f);

	auto *titleRow = new QHBoxLayout;
	titleRow->addWidget(label(QStringLiteral("Audition"), "SectionTitle", f));
	titleRow->addWidget(chip(QStringLiteral("Private"), QStringLiteral("accent"), f));
	titleRow->addStretch(1);
	m_sound = new QCheckBox(QStringLiteral("Sound"), f);
	m_sound->setChecked(true);
	m_sound->setAccessibleName(QStringLiteral("Play audition sound"));
	connect(m_sound, &QCheckBox::toggled, this, [this](bool on) {
		engine::BroadcastEngine *e = m_engine->studio() ? m_engine->studio()->engine() : nullptr;
		if (on && e && e->outputsActive() && !m_soundWhileLive) {
			if (!confirm(this, QStringLiteral("Play audition sound while live?"),
				     QStringLiteral("You are streaming or recording. Audition sound plays on your monitoring "
						    "device; if a desktop audio source captures that device, the stream or "
						    "recording hears it too."),
				     QStringLiteral("Play sound"), false)) {
				const QSignalBlocker block(m_sound);
				m_sound->setChecked(false);
				return;
			}
			m_soundWhileLive = true;
		}
		updateAudible();
	});
	titleRow->addWidget(m_sound);
	v->addLayout(titleRow);

	m_stageHost = new QFrame(f);
	m_stageHost->setObjectName(QStringLiteral("PreviewFrame"));
	m_stageHost->setFixedHeight(kMinStageHeight); // fitStage sizes it to the page
	m_stageLayout = new QVBoxLayout(m_stageHost);
	m_stageLayout->setContentsMargins(1, 1, 1, 1);
	v->addWidget(m_stageHost);

	auto *row = new QHBoxLayout;
	row->setSpacing(4);
	m_kindGroup = new QButtonGroup(this);
	m_kindGroup->setExclusive(true);
	for (const QString &key : alerts::alertKindKeys()) {
		auto *b = new QPushButton(alerts::alertKindLabel(key) == QLatin1String("Subscription")     ? QStringLiteral("Sub")
					  : alerts::alertKindLabel(key) == QLatin1String("Resubscription") ? QStringLiteral("Resub")
					  : alerts::alertKindLabel(key) == QLatin1String("Gifted subs")    ? QStringLiteral("Gift")
													   : alerts::alertKindLabel(key),
					  f);
		b->setProperty("toggle", true);
		b->setCheckable(true);
		holdCheckedWidth(b);
		b->setChecked(key == m_kind);
		b->setProperty("kind", key);
		b->setAccessibleName(QStringLiteral("Audition the %1 alert").arg(alerts::alertKindLabel(key).toLower()));
		m_kindGroup->addButton(b);
		row->addWidget(b);
	}
	connect(m_kindGroup, &QButtonGroup::buttonClicked, this, [this](QAbstractButton *b) {
		m_kind = b->property("kind").toString();
		QString why;
		if (!audition(m_kind, &why))
			setStageText(m_stageCaption, why);
	});
	row->addStretch(1);
	m_auditionActions = new QWidget(f);
	auto *actions = new QHBoxLayout(m_auditionActions);
	actions->setContentsMargins(0, 0, 0, 0);
	actions->setSpacing(4);
	m_play = button(QStringLiteral("Play"), QStringLiteral("primary"), f);
	m_play->setAccessibleName(QStringLiteral("Play the audition"));
	connect(m_play, &QPushButton::clicked, this, [this]() {
		QString why;
		if (!audition(m_kind, &why))
			setStageText(m_stageCaption, why);
	});
	actions->addWidget(m_play);
	m_stop = button(QStringLiteral("Stop"), QString(), f);
	connect(m_stop, &QPushButton::clicked, this, &AlertsPage::stopAudition);
	actions->addWidget(m_stop);
	m_test = button(QStringLiteral("Test on stream…"), QStringLiteral("ghost"), f);
	m_test->setToolTip(QStringLiteral("Plays this alert as a TEST on your program output, after you confirm."));
	connect(m_test, &QPushButton::clicked, this, &AlertsPage::testOnStream);
	actions->addWidget(m_test);
	row->addWidget(m_auditionActions);
	v->addLayout(row);
	m_auditionRow = row;
	// A narrow card puts the actions on their own row (fitStage).
	m_auditionRow2 = new QHBoxLayout;
	m_auditionRow2->setContentsMargins(0, 0, 0, 0);
	m_auditionRow2->addStretch(1);
	v->addLayout(m_auditionRow2);

	m_stageCaption = label(QString(), "Muted", f);
	m_stageCaption->setTextFormat(Qt::PlainText);
	m_stageCaption->setWordWrap(true);
	// Always one line, so the stage does not jump when an audition starts.
	m_stageCaption->setText(kStageHint);
	v->addWidget(m_stageCaption);
	m_stageNote = label(QString(), "Hint", f);
	m_stageNote->setTextFormat(Qt::PlainText);
	m_stageNote->setWordWrap(true);
	m_stageNote->hide();
	v->addWidget(m_stageNote);
	return f;
}

QFrame *AlertsPage::buildQueueCard()
{
	QFrame *f = card(this);
	f->setAccessibleName(QStringLiteral("Alert queue"));
	QVBoxLayout *v = cardLayout(f);

	auto *titleRow = new QHBoxLayout;
	titleRow->addWidget(label(QStringLiteral("Queue"), "SectionTitle", f));
	m_queueCounts = label(QString(), "Hint", f);
	titleRow->addWidget(m_queueCounts);
	titleRow->addStretch(1);
	m_pause = button(QStringLiteral("Pause"), QStringLiteral("ghost"), f);
	m_pause->setToolTip(QStringLiteral("While paused, the alert that is playing finishes and new ones wait."));
	connect(m_pause, &QPushButton::clicked, this, [this]() { m_engine->setPaused(!m_engine->paused()); });
	titleRow->addWidget(m_pause);
	m_clear = button(QStringLiteral("Clear waiting"), QStringLiteral("ghost"), f);
	connect(m_clear, &QPushButton::clicked, this, [this]() { m_engine->clearPending(); });
	titleRow->addWidget(m_clear);
	v->addLayout(titleRow);

	auto *now = new QFrame(f);
	now->setObjectName(QStringLiteral("Elevated"));
	auto *nowLay = new QHBoxLayout(now);
	nowLay->setContentsMargins(12, 10, 12, 10);
	nowLay->setSpacing(12);
	auto *nowText = new QVBoxLayout;
	nowText->setSpacing(4);
	m_nowTitle = label(QString(), "Value", now);
	m_nowTitle->setTextFormat(Qt::PlainText);
	m_nowDetail = label(QString(), "Hint", now);
	m_nowDetail->setTextFormat(Qt::PlainText);
	m_progress = new QProgressBar(now);
	m_progress->setObjectName(QStringLiteral("AlertProgress"));
	m_progress->setRange(0, 1000);
	m_progress->setTextVisible(false);
	m_progress->setFixedHeight(6);
	m_progress->setAccessibleName(QStringLiteral("Alert progress"));
	nowText->addWidget(m_nowTitle);
	nowText->addWidget(m_nowDetail);
	nowText->addWidget(m_progress);
	nowLay->addLayout(nowText, 1);
	m_skip = button(QStringLiteral("Skip"), QString(), now);
	m_skip->setAccessibleName(QStringLiteral("Skip the alert that is playing"));
	connect(m_skip, &QPushButton::clicked, this, [this]() { m_engine->skip(); });
	nowLay->addWidget(m_skip, 0, Qt::AlignVCenter);
	v->addWidget(now);

	auto *lists = new QHBoxLayout;
	lists->setSpacing(14);
	auto *pendingCol = new QVBoxLayout;
	pendingCol->setSpacing(6);
	auto *pendingHead = new QWidget(f);
	auto *pendingHeadLay = new QHBoxLayout(pendingHead);
	pendingHeadLay->setContentsMargins(0, 0, 0, 0);
	pendingHeadLay->addWidget(label(QStringLiteral("Waiting"), "PanelTitle", pendingHead));
	pendingHeadLay->addStretch(1);
	pendingCol->addWidget(pendingHead);
	m_pendingList = new QListWidget(f);
	m_pendingList->setAccessibleName(QStringLiteral("Alerts waiting to play"));
	m_pendingList->setSelectionMode(QAbstractItemView::NoSelection);
	m_pendingList->setFocusPolicy(Qt::NoFocus);
	pendingCol->addWidget(m_pendingList, 1);
	lists->addLayout(pendingCol, 1);

	auto *historyCol = new QVBoxLayout;
	historyCol->setSpacing(6);
	auto *historyHeadHost = new QWidget(f);
	auto *historyHead = new QHBoxLayout(historyHeadHost);
	historyHead->setContentsMargins(0, 0, 0, 0);
	historyHead->addWidget(label(QStringLiteral("Recent"), "PanelTitle", historyHeadHost));
	historyHead->addStretch(1);
	m_replay = button(QStringLiteral("Replay"), QStringLiteral("ghost"), historyHeadHost);
	m_replay->setToolTip(QStringLiteral("Plays the selected alert again on the program."));
	m_replay->setEnabled(false);
	connect(m_replay, &QPushButton::clicked, this, [this]() {
		QListWidgetItem *it = m_historyList->currentItem();
		if (!it)
			return;
		QString why;
		if (!m_engine->replay(it->data(Qt::UserRole).toULongLong(), &why))
			showError(this, QStringLiteral("Alert not replayed"), why);
	});
	historyHead->addWidget(m_replay);
	historyCol->addWidget(historyHeadHost);
	// Both headings sit on one line whatever the Replay button's height.
	pendingHead->setFixedHeight(m_replay->sizeHint().height());
	historyHeadHost->setFixedHeight(m_replay->sizeHint().height());
	m_historyList = new QListWidget(f);
	m_historyList->setAccessibleName(QStringLiteral("Recent alerts"));
	connect(m_historyList, &QListWidget::currentItemChanged, this,
		[this](QListWidgetItem *cur) { m_replay->setEnabled(cur && cur->data(Qt::UserRole).toULongLong() != 0); });
	historyCol->addWidget(m_historyList, 1);
	lists->addLayout(historyCol, 1);
	v->addLayout(lists, 1);
	return f;
}

QFrame *AlertsPage::buildStreamCard()
{
	QFrame *f = card(this);
	f->setAccessibleName(QStringLiteral("Alerts on stream"));
	QVBoxLayout *v = cardLayout(f);
	v->addWidget(label(QStringLiteral("On stream"), "SectionTitle", f));
	m_streamText = label(QString(), "Muted", f);
	m_streamText->setTextFormat(Qt::PlainText);
	m_streamText->setWordWrap(true);
	v->addWidget(m_streamText);

	auto *row = new QHBoxLayout;
	row->setSpacing(6);
	m_sceneAction = button(QString(), QString(), f);
	connect(m_sceneAction, &QPushButton::clicked, this, [this]() {
		QString why;
		if (!m_engine->createAlertScene(&why))
			showError(this, QStringLiteral("Alerts scene not ready"), why);
	});
	row->addWidget(m_sceneAction);
	m_addToScene = new QToolButton(f);
	m_addToScene->setText(QStringLiteral("Add to scene"));
	m_addToScene->setPopupMode(QToolButton::InstantPopup);
	m_addToScene->setProperty("menuButton", true);
	m_addToScene->setAccessibleName(QStringLiteral("Add Studio alerts to a scene"));
	auto *menu = new QMenu(m_addToScene);
	connect(menu, &QMenu::aboutToShow, this, [this, menu]() {
		menu->clear();
		engine::BroadcastEngine *e = m_engine->studio() ? m_engine->studio()->engine() : nullptr;
		if (!e)
			return;
		const QString alertsScene = m_engine->alertSceneUuid();
		const QStringList with = m_engine->scenesWithAlerts();
		for (const engine::SceneInfo &s : e->scenes()) {
			if (s.uuid == alertsScene)
				continue;
			QString text = s.name;
			if (s.uuid == e->currentSceneUuid())
				text += QStringLiteral("  (on program)");
			QAction *a = menu->addAction(text);
			a->setCheckable(true);
			a->setChecked(with.contains(s.name));
			a->setEnabled(!with.contains(s.name));
			const QString uuid = s.uuid;
			connect(a, &QAction::triggered, this, [this, uuid]() {
				QString why;
				if (!m_engine->addAlertsToScene(uuid, &why))
					showError(this, QStringLiteral("Alerts not added"), why);
			});
		}
	});
	m_addToScene->setMenu(menu);
	row->addWidget(m_addToScene);
	row->addStretch(1);
	v->addLayout(row);

	m_twitchBanner = new QFrame(f);
	m_twitchBanner->setObjectName(QStringLiteral("Panel"));
	{
		auto *b = new QVBoxLayout(m_twitchBanner);
		b->setContentsMargins(12, 10, 12, 10);
		b->setSpacing(8);
		m_twitchText = label(QString(), "Muted", m_twitchBanner);
		m_twitchText->setTextFormat(Qt::PlainText);
		m_twitchText->setWordWrap(true);
		b->addWidget(m_twitchText);
		m_twitchAction = button(QString(), QString(), m_twitchBanner);
		connect(m_twitchAction, &QPushButton::clicked, this, [this]() {
			if (m_engine->twitchAlertsHiddenByStudio() && !m_engine->twitchAlertsVisible()) {
				if (!confirm(this, QStringLiteral("Restore Twitch Alerts?"),
					     QStringLiteral("Studio shows the Twitch Alerts source again where it hid it, and "
							    "turns Studio alerts off so alerts do not play twice."),
					     QStringLiteral("Restore Twitch Alerts"), false))
					return;
				QString why;
				if (!m_engine->restoreTwitchAlerts(&why))
					showError(this, QStringLiteral("Twitch Alerts not restored"), why);
			} else {
				switchToStudio();
			}
		});
		b->addWidget(m_twitchAction, 0, Qt::AlignLeft);
	}
	v->addWidget(m_twitchBanner);

	auto *form = new QFormLayout;
	form->setHorizontalSpacing(10);
	form->setVerticalSpacing(8);
	form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	auto *volRow = new QHBoxLayout;
	m_volume = new QSlider(Qt::Horizontal, f);
	m_volume->setRange(0, 100);
	m_volume->setAccessibleName(QStringLiteral("Alert volume"));
	m_volumeValue = label(QString(), "Readout", f);
	fitReadout(m_volumeValue, QStringLiteral("100 %"));
	volRow->addWidget(m_volume, 1);
	volRow->addWidget(m_volumeValue);
	connect(m_volume, &QSlider::valueChanged, this, [this](int v) { m_volumeValue->setText(QStringLiteral("%1 %").arg(v)); });
	connect(m_volume, &QSlider::sliderReleased, this, [this]() { m_engine->setMasterVolume(m_volume->value()); });
	connect(m_volume, &QSlider::actionTriggered, this, [this](int action) {
		if (action != QAbstractSlider::SliderMove)
			QTimer::singleShot(0, this, [this]() { m_engine->setMasterVolume(m_volume->value()); });
	});
	form->addRow(rowLabel(QStringLiteral("Volume"), f, kSideLabel), volRow);
	m_hold = new QSpinBox(f);
	m_hold->setRange(0, 900);
	m_hold->setSuffix(QStringLiteral(" s"));
	m_hold->setAccessibleName(QStringLiteral("How long alerts wait for the alerts scene"));
	m_hold->setToolTip(QStringLiteral("When the scene on program does not include Studio alerts, new alerts wait "
					  "this long for it to return, then count as missed."));
	connect(m_hold, &QSpinBox::editingFinished, this, [this]() { m_engine->setHoldSeconds(m_hold->value()); });
	compactField(m_hold);
	form->addRow(rowLabel(QStringLiteral("Wait up to"), f, kSideLabel), m_hold);
	v->addLayout(form);
	m_monitor = new QCheckBox(QStringLiteral("Hear alerts on my monitoring device"), f);
	m_monitor->setToolTip(QStringLiteral("Plays alert sound on your monitoring device as well as on the stream."));
	connect(m_monitor, &QCheckBox::toggled, this, [this](bool on) { m_engine->setMonitorProgramSound(on); });
	v->addWidget(m_monitor);
	return f;
}

QFrame *AlertsPage::buildPackCard()
{
	QFrame *f = card(this);
	f->setAccessibleName(QStringLiteral("Alert pack"));
	QVBoxLayout *v = cardLayout(f);
	v->addWidget(label(QStringLiteral("Alert pack"), "SectionTitle", f));
	m_packName = label(QString(), "Value", f);
	m_packName->setTextFormat(Qt::PlainText);
	m_packName->setWordWrap(true);
	v->addWidget(m_packName);
	m_packSummary = label(QString(), "Hint", f);
	m_packSummary->setTextFormat(Qt::PlainText);
	m_packSummary->setWordWrap(true);
	v->addWidget(m_packSummary);
	m_packProblems = label(QString(), "Muted", f);
	m_packProblems->setTextFormat(Qt::PlainText);
	m_packProblems->setWordWrap(true);
	setTone(m_packProblems, QStringLiteral("warn"));
	v->addWidget(m_packProblems);
	m_choosePack = button(QStringLiteral("Choose pack folder…"), QString(), f);
	m_choosePack->setToolTip(QStringLiteral("Studio plays the files where they are. Nothing is copied or uploaded."));
	connect(m_choosePack, &QPushButton::clicked, this, &AlertsPage::choosePack);
	v->addWidget(m_choosePack, 0, Qt::AlignLeft);
	return f;
}

QFrame *AlertsPage::buildKindsCard()
{
	QFrame *f = card(this);
	f->setAccessibleName(QStringLiteral("Alert events"));
	QVBoxLayout *v = cardLayout(f);
	v->addWidget(label(QStringLiteral("Events"), "SectionTitle", f));
	m_kindRows = new QVBoxLayout;
	m_kindRows->setSpacing(4);
	v->addLayout(m_kindRows);
	return f;
}

QFrame *AlertsPage::buildPlacementCard()
{
	QFrame *f = card(this);
	f->setAccessibleName(QStringLiteral("Alert placement"));
	QVBoxLayout *v = cardLayout(f);
	v->addWidget(label(QStringLiteral("Placement"), "SectionTitle", f));

	auto *top = new QHBoxLayout;
	top->setSpacing(14);
	auto *gridHost = new QFrame(f);
	gridHost->setObjectName(QStringLiteral("Elevated"));
	auto *grid = new QGridLayout(gridHost);
	grid->setContentsMargins(6, 6, 6, 6);
	grid->setSpacing(4);
	m_anchorGroup = new QButtonGroup(this);
	m_anchorGroup->setExclusive(true);
	static const char *names[9] = {"top left",    "top centre",    "top right",    "middle left", "centre",
				       "middle right", "bottom left", "bottom centre", "bottom right"};
	for (int i = 0; i < 9; ++i) {
		auto *b = new QPushButton(gridHost);
		b->setProperty("toggle", true);
		b->setCheckable(true);
		b->setFixedSize(30, 22);
		b->setAccessibleName(QStringLiteral("Place alerts %1").arg(QString::fromLatin1(names[i])));
		b->setToolTip(QString::fromLatin1(names[i]).replace(0, 1, QString::fromLatin1(names[i]).left(1).toUpper()));
		m_anchorGroup->addButton(b, i);
		grid->addWidget(b, i / 3, i % 3);
	}
	connect(m_anchorGroup, &QButtonGroup::idClicked, this, [this](int) { applyPlacement(); });
	top->addWidget(gridHost, 0, Qt::AlignTop);

	auto *sliders = new QFormLayout;
	sliders->setHorizontalSpacing(8);
	sliders->setVerticalSpacing(8);
	auto slider = [&](QSlider **s, QLabel **value, int min, int max, const QString &name) {
		auto *row = new QHBoxLayout;
		*s = new QSlider(Qt::Horizontal, f);
		(*s)->setRange(min, max);
		(*s)->setAccessibleName(name);
		*value = label(QString(), "Readout", f);
		fitReadout(*value, QStringLiteral("200 %"));
		row->addWidget(*s, 1);
		row->addWidget(*value);
		connect(*s, &QSlider::valueChanged, this, [this]() {
			m_scaleValue->setText(QStringLiteral("%1 %").arg(m_scale->value()));
			m_marginValue->setText(QStringLiteral("%1 %").arg(m_margin->value()));
		});
		connect(*s, &QSlider::sliderReleased, this, &AlertsPage::applyPlacement);
		connect(*s, &QSlider::actionTriggered, this, [this](int action) {
			if (action != QAbstractSlider::SliderMove)
				QTimer::singleShot(0, this, &AlertsPage::applyPlacement);
		});
		return row;
	};
	sliders->addRow(label(QStringLiteral("Size"), "Muted", f),
			slider(&m_scale, &m_scaleValue, 25, 200, QStringLiteral("Alert size")));
	sliders->addRow(label(QStringLiteral("Margin"), "Muted", f),
			slider(&m_margin, &m_marginValue, 0, 15, QStringLiteral("Distance from the edge")));
	top->addLayout(sliders, 1);
	v->addLayout(top);

	v->addWidget(divider(f));
	m_captionOn = new QCheckBox(QStringLiteral("Show a caption with the viewer's name"), f);
	connect(m_captionOn, &QCheckBox::toggled, this, [this]() { applyPlacement(); });
	v->addWidget(m_captionOn);
	auto *form = new QFormLayout;
	form->setHorizontalSpacing(10);
	form->setVerticalSpacing(8);
	form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	m_font = new QFontComboBox(f);
	m_font->setWritingSystem(QFontDatabase::Latin);
	m_font->setAccessibleName(QStringLiteral("Caption font"));
	m_font->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	m_font->setMinimumContentsLength(10);
	connect(m_font, &QFontComboBox::currentFontChanged, this, [this]() { applyPlacement(); });
	form->addRow(rowLabel(QStringLiteral("Font"), f, kSideLabel), m_font);
	m_fontSize = new QSpinBox(f);
	m_fontSize->setRange(12, 120);
	m_fontSize->setSuffix(QStringLiteral(" px"));
	m_fontSize->setAccessibleName(QStringLiteral("Caption size"));
	connect(m_fontSize, &QSpinBox::editingFinished, this, &AlertsPage::applyPlacement);
	compactField(m_fontSize);
	form->addRow(rowLabel(QStringLiteral("Size"), f, kSideLabel), m_fontSize);
	m_color = button(QString(), QString(), f);
	m_color->setAccessibleName(QStringLiteral("Caption colour"));
	m_outline = button(QString(), QString(), f);
	m_outline->setAccessibleName(QStringLiteral("Caption outline colour"));
	for (QPushButton *b : {m_color, m_outline})
		connect(b, &QPushButton::clicked, this, [this, b]() {
			const QColor c = QColorDialog::getColor(b->property("color").value<QColor>(), this,
								 b->accessibleName());
			if (!c.isValid())
				return;
			setColorButton(b, c);
			applyPlacement();
		});
	// One swatch per row: side by side they set the narrowest the settings
	// column can be, and at 1100 px it was wider than the page left for it.
	for (QPushButton *b : {m_color, m_outline}) {
		auto *row = new QHBoxLayout;
		row->addWidget(b);
		row->addStretch(1);
		form->addRow(rowLabel(b == m_color ? QStringLiteral("Colour") : QStringLiteral("Outline"), f, kSideLabel), row);
	}
	auto *offRow = new QHBoxLayout;
	m_captionOffset = new QSlider(Qt::Horizontal, f);
	m_captionOffset->setRange(-40, 20);
	m_captionOffset->setAccessibleName(QStringLiteral("Caption position"));
	m_captionOffset->setToolTip(QStringLiteral("Moves the caption up into the clip or down below it."));
	connect(m_captionOffset, &QSlider::sliderReleased, this, &AlertsPage::applyPlacement);
	connect(m_captionOffset, &QSlider::actionTriggered, this, [this](int action) {
		if (action != QAbstractSlider::SliderMove)
			QTimer::singleShot(0, this, &AlertsPage::applyPlacement);
	});
	offRow->addWidget(m_captionOffset, 1);
	form->addRow(rowLabel(QStringLiteral("Position"), f, kSideLabel), offRow);
	v->addLayout(form);
	return f;
}

// --- stage -------------------------------------------------------------------------------------

void AlertsPage::ensureStage()
{
	if (m_stage || !m_stageError.isEmpty())
		return;
	engine::BroadcastEngine *e = m_engine->studio() ? m_engine->studio()->engine() : nullptr;
	if (!e)
		return;
	QString why;
	engine::AlertStage *stage = e->createPrivateAlertStage(m_stageHost, &why);
	if (!stage) {
		m_stageError = why;
		auto *msg = label(QStringLiteral("The audition stage is not available: %1").arg(why), "Muted", m_stageHost);
		msg->setAlignment(Qt::AlignCenter);
		msg->setWordWrap(true);
		m_stageLayout->addWidget(msg);
		return;
	}
	m_stage.reset(stage);
	m_stageLayout->addWidget(stage->widget());
	updateAudible();
	fitStage();
}

void AlertsPage::fitStage()
{
	m_fitPending = false;
	if (!m_stageHost || !m_stageCard || !m_queueCard)
		return;
	// The kinds and the actions share a row only where every button fits whole.
	if (m_auditionActions && m_stageCard->layout()) {
		int kinds = 0;
		for (QAbstractButton *b : m_kindGroup->buttons())
			kinds += std::max(b->minimumWidth(), b->sizeHint().width()) + m_auditionRow->spacing();
		const int need = kinds + 12 + m_auditionActions->sizeHint().width();
		const bool oneRow = need <= m_stageCard->layout()->contentsRect().width();
		if (oneRow != m_auditionOneRow) {
			m_auditionOneRow = oneRow;
			if (oneRow) {
				m_auditionRow2->removeWidget(m_auditionActions);
				m_auditionRow->addWidget(m_auditionActions);
			} else {
				m_auditionRow->removeWidget(m_auditionActions);
				m_auditionRow2->insertWidget(0, m_auditionActions);
			}
		}
	}
	const QSize canvas = m_engine->canvasSize();
	const int w = m_stageHost->width();
	if (w <= 0 || canvas.width() <= 0)
		return;
	// The stage takes what is left once the card's other rows and the queue's
	// smallest useful size fit, so nothing overlaps on short or scaled windows
	// (the stage is a native surface and would paint over its neighbours).
	QLayout *cardLayout = m_stageCard->layout();
	const int cardW = m_stageCard->width();
	const int cardH = cardLayout->hasHeightForWidth() ? cardLayout->totalHeightForWidth(cardW)
							  : cardLayout->totalSizeHint().height();
	const int chrome = std::max(0, cardH - m_stageHost->minimumHeight());
	const int column = m_leftScroll ? m_leftScroll->viewport()->height() : height();
	const int room = column - chrome - 14 - m_queueCard->minimumSizeHint().height();
	const int maxH = std::clamp(std::min(room, int(height() * 0.5)), kMinStageHeight, 560);
	const int h = std::clamp(int(double(w - 2) * canvas.height() / canvas.width()) + 2, kMinStageHeight, maxH);
	if (m_stageHost->minimumHeight() != h)
		m_stageHost->setFixedHeight(h);
}

void AlertsPage::setStageText(QLabel *label, const QString &text)
{
	if (label == m_stageCaption) {
		label->setText(text.isEmpty() ? kStageHint : text);
	} else {
		label->setText(text);
		label->setVisible(!text.isEmpty());
	}
	if (!m_fitPending) {
		m_fitPending = true;
		QTimer::singleShot(0, this, &AlertsPage::fitStage);
	}
}

bool AlertsPage::audition(const QString &kindKey, QString *error)
{
	ensureStage();
	if (!m_stage) {
		if (error)
			*error = m_stageError.isEmpty() ? QStringLiteral("The audition stage is not available.") : m_stageError;
		return false;
	}
	m_kind = kindKey;
	for (QAbstractButton *b : m_kindGroup->buttons())
		if (b->property("kind").toString() == kindKey)
			b->setChecked(true);
	stopAudition();
	// Problems already known (no clip chosen, a file found missing) are
	// reported now; the files themselves are checked off the UI thread first.
	const AlertItem item = m_engine->testItem(kindKey);
	QString why;
	m_engine->cueFor(item, &why);
	if (!why.isEmpty()) {
		if (error)
			*error = why;
		return false;
	}
	const quint64 token = m_auditionToken;
	m_auditionPending = true;
	setStageText(m_stageCaption, QStringLiteral("Getting the clip ready…"));
	refreshQueue();
	m_engine->prepareMedia(item, this, [this, token, kindKey]() { loadAudition(token, kindKey); });
	return true;
}

void AlertsPage::loadAudition(quint64 token, const QString &kindKey)
{
	if (token != m_auditionToken || !m_auditionPending || !m_stage)
		return;
	QString why;
	const engine::AlertCue cue = m_engine->cueFor(m_engine->testItem(kindKey), &why);
	if (why.isEmpty())
		m_stage->load(cue, &why);
	if (!why.isEmpty()) {
		m_auditionPending = false;
		setStageText(m_stageCaption, why);
		refreshQueue();
		return;
	}
	setStageText(m_stageCaption, cue.caption.isEmpty() ? QStringLiteral("No caption for this alert.")
						     : QStringLiteral("Caption: %1").arg(cue.caption));
	updateAudible();
	m_auditionLoadedAt.start();
	playAuditionWhenReady(token);
}

void AlertsPage::playAuditionWhenReady(quint64 token)
{
	if (token != m_auditionToken || !m_auditionPending || !m_stage)
		return;
	// Both files must be open, with their first frames decoded, so the picture
	// and the sound start together; the stage says when that is so.
	if (!m_stage->ready()) {
		if (m_auditionLoadedAt.elapsed() < kAuditionReadyTimeoutMs) {
			QTimer::singleShot(kAuditionReadyPollMs, this, [this, token]() { playAuditionWhenReady(token); });
			return;
		}
		stopAudition();
		setStageText(m_stageCaption, QStringLiteral("The clip was not ready to play within 4 seconds. Check that it "
							    "opens in a media player."));
		refreshQueue();
		return;
	}
	m_auditionPending = false;
	QString why;
	if (!m_stage->play(&why)) {
		setStageText(m_stageCaption, why);
		refreshQueue();
		return;
	}
	m_auditionPlaying = true;
	g_auditionClock.start();
	g_auditionSawPlaying = false;
	m_auditionTimer.start();
	refreshQueue();
}

void AlertsPage::stopAudition()
{
	++m_auditionToken;
	m_auditionPending = false;
	m_auditionTimer.stop();
	if (m_stage)
		m_stage->stop();
	m_auditionPlaying = false;
}

bool AlertsPage::auditionPlaying() const
{
	return m_auditionPlaying;
}

QWidget *AlertsPage::auditionWidget() const
{
	return m_stage ? m_stage->widget() : nullptr;
}

void AlertsPage::pollAudition()
{
	if (!m_stage || !m_auditionPlaying) {
		m_auditionTimer.stop();
		return;
	}
	const engine::AlertPlayback pb = m_stage->playback();
	if (pb.video == engine::MediaState::Playing || pb.audio == engine::MediaState::Playing)
		g_auditionSawPlaying = true;
	const qint64 el = g_auditionClock.elapsed();
	const bool done = g_auditionSawPlaying && el > 400 && !running(pb.video) &&
			  (pb.audio == engine::MediaState::None || !running(pb.audio));
	if (done || el > 30000 || (!g_auditionSawPlaying && el > 3000) || pb.video == engine::MediaState::Error)
		stopAudition();
}

void AlertsPage::updateAudible()
{
	if (!m_stage)
		return;
	engine::BroadcastEngine *e = m_engine->studio() ? m_engine->studio()->engine() : nullptr;
	const bool live = e && e->outputsActive();
	const bool audible = m_sound->isChecked() && (!live || m_soundWhileLive);
	m_stage->setAudible(audible);
	if (live && !m_soundWhileLive)
		setStageText(m_stageNote, QStringLiteral("Only you see this; it is not part of your stream or recording. Sound is "
						    "off while you are live or recording, because desktop audio could pick "
						    "it up."));
	else
		setStageText(m_stageNote, QStringLiteral("Only you see and hear this; it is not part of your stream or "
						    "recording. Sound plays on your monitoring device."));
}

// --- actions -------------------------------------------------------------------------------

void AlertsPage::choosePack()
{
	QString start = m_engine->packFolder();
	if (start.isEmpty())
		start = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
	const QString folder = QFileDialog::getExistingDirectory(this, QStringLiteral("Choose an alert pack folder"), start);
	if (folder.isEmpty())
		return;
	// The folder is read and every clip probed off the UI thread; the card
	// says so meanwhile, and the result arrives here.
	m_engine->usePack(folder, this, [this](bool ok, const QString &why) {
		if (!ok)
			showError(this, QStringLiteral("Alert pack not used"), why);
	});
}

void AlertsPage::switchToStudio()
{
	const QVector<alerts::TwitchAlertsSource> twitch = m_engine->twitchAlerts();
	QStringList names, scenes;
	for (const alerts::TwitchAlertsSource &t : twitch) {
		names << QStringLiteral("“%1”").arg(t.name);
		for (const QString &s : t.visibleScenes)
			if (!scenes.contains(s))
				scenes << s;
	}
	QString text = QStringLiteral("Studio hides the Twitch Alerts source %1 so alerts do not play twice. It unloads "
				      "while hidden, and you can restore it here at any time.")
			       .arg(names.join(QStringLiteral(", ")));
	if (!scenes.isEmpty())
		text += QStringLiteral("\n\nStudio alerts will be added to %1, where Twitch Alerts was.")
				.arg(scenes.join(QStringLiteral(", ")));
	if (!confirm(this, QStringLiteral("Switch to Studio alerts?"), text, QStringLiteral("Switch to Studio alerts"),
		     false))
		return;
	QString why;
	if (!m_engine->alertSceneReady() && !m_engine->createAlertScene(&why)) {
		showError(this, QStringLiteral("Alerts scene not ready"), why);
		return;
	}
	if (!m_engine->useStudioAlerts(&why)) {
		showError(this, QStringLiteral("Twitch Alerts not hidden"), why);
		return;
	}
	if (engine::BroadcastEngine *e = m_engine->studio() ? m_engine->studio()->engine() : nullptr)
		for (const engine::SceneInfo &s : e->scenes())
			if (scenes.contains(s.name) && !m_engine->addAlertsToScene(s.uuid, &why))
				showError(this, QStringLiteral("Alerts not added"), why);
}

void AlertsPage::toggleOnStream()
{
	QString why;
	if (m_engine->enabled()) {
		m_engine->setEnabled(false, &why);
		return;
	}
	if (m_engine->twitchAlertsVisible()) {
		switchToStudio();
		return;
	}
	engine::BroadcastEngine *e = m_engine->studio() ? m_engine->studio()->engine() : nullptr;
	if (!e)
		return;
	if (m_engine->scenesWithAlerts().isEmpty()) {
		QString program;
		for (const engine::SceneInfo &s : e->scenes())
			if (s.uuid == e->currentSceneUuid())
				program = s.name;
		if (!confirm(this, QStringLiteral("Turn on Studio alerts?"),
			     QStringLiteral("Studio adds its alerts scene to “%1”, the scene on program. Alerts then play "
					    "for new channel events whenever a scene that includes them is on program.")
				     .arg(program),
			     QStringLiteral("Turn on alerts"), false))
			return;
		if (!m_engine->alertSceneReady() && !m_engine->createAlertScene(&why)) {
			showError(this, QStringLiteral("Alerts scene not ready"), why);
			return;
		}
		if (!m_engine->addAlertsToScene(e->currentSceneUuid(), &why)) {
			showError(this, QStringLiteral("Alerts not added"), why);
			return;
		}
	}
	if (!m_engine->setEnabled(true, &why))
		showError(this, QStringLiteral("Alerts not turned on"), why);
}

void AlertsPage::testOnStream()
{
	engine::BroadcastEngine *e = m_engine->studio() ? m_engine->studio()->engine() : nullptr;
	const engine::StreamPhase phase = e ? e->streamingStatus().phase : engine::StreamPhase::Idle;
	const bool streaming = phase == engine::StreamPhase::Live || phase == engine::StreamPhase::Reconnecting ||
			       phase == engine::StreamPhase::Connecting;
	const AlertItem item = m_engine->testItem(m_kind);
	QString text = QStringLiteral("Plays a TEST %1 alert on your program output, with the caption “%2”.")
			       .arg(alerts::alertKindLabel(m_kind).toLower(),
				    alerts::renderCaption(m_engine->rule(m_kind).caption, item));
	text += streaming ? QStringLiteral("\n\nYou are live: viewers will see and hear it.")
			  : QStringLiteral("\n\nA recording that is running includes it.");
	if (!confirm(this, QStringLiteral("Play a test alert on stream?"), text, QStringLiteral("Play on stream"),
		     streaming))
		return;
	QString why;
	if (!m_engine->playTestOnProgram(m_kind, &why))
		showError(this, QStringLiteral("Test alert not played"), why);
}

void AlertsPage::applyPlacement()
{
	if (m_updatingPlacement)
		return;
	alerts::AlertLayout l = m_engine->layout();
	l.anchor = std::max(0, m_anchorGroup->checkedId());
	l.scalePct = m_scale->value();
	l.marginPct = m_margin->value();
	l.caption = m_captionOn->isChecked();
	l.font = m_font->currentFont().family();
	l.fontSize = m_fontSize->value();
	l.color = m_color->property("color").value<QColor>();
	l.outline = m_outline->property("color").value<QColor>();
	l.captionOffsetPct = m_captionOffset->value();
	m_engine->setLayout(l);
	if (m_auditionPlaying || m_auditionPending) {
		QString why;
		audition(m_kind, &why);
	}
}

void AlertsPage::openKindEditor(const QString &kindKey)
{
	AlertKindDialog dlg(m_engine, kindKey, this);
	connect(&dlg, &AlertKindDialog::auditionRequested, this, [this](const QString &key) {
		QString why;
		if (!audition(key, &why))
			setStageText(m_stageCaption, why);
	});
	dlg.exec();
}

// --- refresh -----------------------------------------------------------------------------------

void AlertsPage::refresh()
{
	const bool enabled = m_engine->enabled();
	const bool twitchVisible = m_engine->twitchAlertsVisible();
	const bool ready = m_engine->alertSceneReady();
	const QStringList with = m_engine->scenesWithAlerts();
	const bool onProgram = m_engine->alertsOnProgram();

	QString chipText, tone;
	if (twitchVisible && !enabled) {
		chipText = QStringLiteral("Twitch Alerts in charge");
		tone = QStringLiteral("planned");
	} else if (!enabled) {
		chipText = QStringLiteral("Off");
	} else if (!ready) {
		chipText = QStringLiteral("Needs setup");
		tone = QStringLiteral("warn");
	} else if (with.isEmpty()) {
		chipText = QStringLiteral("Not in any scene");
		tone = QStringLiteral("warn");
	} else if (m_engine->paused()) {
		chipText = QStringLiteral("Paused");
		tone = QStringLiteral("warn");
	} else if (!onProgram) {
		chipText = QStringLiteral("Not on program");
		tone = QStringLiteral("warn");
	} else {
		chipText = QStringLiteral("On stream");
		tone = QStringLiteral("live");
	}
	m_chip->setText(chipText);
	m_chip->setProperty("tone", tone);
	repolish(m_chip);
	m_onStream->setText(enabled         ? QStringLiteral("Turn off alerts")
			    : twitchVisible ? QStringLiteral("Switch to Studio alerts…")
					    : QStringLiteral("Turn on alerts"));
	m_onStream->setProperty("variant", enabled ? QString() : QStringLiteral("primary"));
	repolish(m_onStream);

	// On stream card
	QString text;
	if (!ready)
		text = m_engine->alertSceneUuid().isEmpty()
			       ? QStringLiteral("Alerts play in a “Studio alerts” scene that you add to the scenes where they "
						"should appear.")
			       : QStringLiteral("The Studio alerts scene is missing a layer. Repair it to play alerts.");
	else if (with.isEmpty())
		text = QStringLiteral("The Studio alerts scene is not in any scene yet. Add it to the scenes where alerts "
				      "should appear.");
	else
		text = QStringLiteral("Shown in %1. %2")
			       .arg(with.join(QStringLiteral(", ")),
				    onProgram ? QStringLiteral("On program now.")
					      : QStringLiteral("The scene on program does not include them, so new alerts "
							       "wait."));
	if (!enabled && !twitchVisible)
		text += QStringLiteral("\nStudio alerts are off: channel events do not play alerts.");
	m_streamText->setText(text);
	m_sceneAction->setText(m_engine->alertSceneUuid().isEmpty() ? QStringLiteral("Create alerts scene")
								    : QStringLiteral("Repair alerts scene"));
	m_sceneAction->setVisible(!ready);
	m_addToScene->setVisible(ready);

	const QVector<alerts::TwitchAlertsSource> twitch = m_engine->twitchAlerts();
	const bool hiddenByStudio = m_engine->twitchAlertsHiddenByStudio();
	m_twitchBanner->setVisible(!twitch.isEmpty());
	if (!twitch.isEmpty()) {
		QStringList names, scenes;
		bool held = false;
		for (const alerts::TwitchAlertsSource &t : twitch) {
			names << QStringLiteral("“%1”").arg(t.name);
			scenes << t.visibleScenes;
			held = held || t.heldForReview;
		}
		scenes.removeDuplicates();
		if (twitchVisible) {
			m_twitchText->setText(
				QStringLiteral("Your scenes use Twitch Alerts (%1 in %2)%3. Only one alert system plays: Twitch "
					       "Alerts stays in charge until you switch.")
					.arg(names.join(QStringLiteral(", ")), scenes.join(QStringLiteral(", ")),
					     held ? QStringLiteral(", waiting for you to allow its imported page") : QString()));
			m_twitchAction->setVisible(false); // the page's main button offers the switch
		} else if (hiddenByStudio) {
			m_twitchText->setText(QStringLiteral("Studio hid Twitch Alerts (%1) so alerts do not play twice. It "
							     "unloads while hidden.")
						      .arg(names.join(QStringLiteral(", "))));
			m_twitchAction->setText(QStringLiteral("Restore Twitch Alerts"));
			m_twitchAction->setVisible(true);
		} else {
			m_twitchText->setText(QStringLiteral("Twitch Alerts (%1) is in this collection but hidden in every scene.")
						      .arg(names.join(QStringLiteral(", "))));
			m_twitchAction->setVisible(false);
		}
	}
	{
		const QSignalBlocker b1(m_volume), b2(m_hold), b3(m_monitor);
		m_volume->setValue(m_engine->masterVolume());
		m_volumeValue->setText(QStringLiteral("%1 %").arg(m_engine->masterVolume()));
		// A field still being edited (it commits on editingFinished) is not
		// overwritten by a background refresh (UIA-6).
		if (!m_hold->hasFocus())
			m_hold->setValue(m_engine->holdSeconds());
		m_monitor->setChecked(m_engine->monitorProgramSound());
	}

	// Pack card
	const alerts::PackSummary pack = m_engine->packSummary();
	const bool packBusy = m_engine->packBusy();
	m_choosePack->setEnabled(!packBusy);
	m_choosePack->setText(packBusy ? QStringLiteral("Reading the folder…") : QStringLiteral("Choose pack folder…"));
	if (m_engine->packFolder().isEmpty()) {
		m_packName->setText(QStringLiteral("No pack chosen"));
		m_packSummary->setText(QStringLiteral("Choose the folder with your alert clips and sounds (for example "
						      "Visuals and Audio). Studio plays them where they are."));
		m_packName->setToolTip(QString());
	} else {
		m_packName->setText(pack.name.isEmpty() ? QFileInfo(pack.folder).fileName() : pack.name);
		m_packName->setToolTip(QDir::toNativeSeparators(pack.folder));
		QString summary = QStringLiteral("%1 of 5 clips ready · %2 transparent")
					  .arg(pack.mapped)
					  .arg(pack.transparent == pack.mapped && pack.mapped > 0
						       ? QStringLiteral("all")
						       : QString::number(pack.transparent));
		if (pack.checking > 0)
			summary += QStringLiteral(" · checking %1 %2…")
					   .arg(pack.checking)
					   .arg(pack.checking == 1 ? QStringLiteral("file") : QStringLiteral("files"));
		m_packSummary->setText(summary);
	}
	m_packProblems->setText(pack.problems.join(QLatin1Char('\n')));
	m_packProblems->setVisible(!pack.problems.isEmpty());

	refreshKinds();
	refreshPlacement();
	refreshQueue();
	m_test->setEnabled(ready && onProgram);
	m_test->setToolTip(ready && onProgram ? QStringLiteral("Plays this alert as a TEST on your program output, after "
							       "you confirm.")
					      : QStringLiteral("Add Studio alerts to the scene on program first."));
}

void AlertsPage::refreshKinds()
{
	const QVector<KindRule> rules = m_engine->rules();
	auto clipText = [this](const KindRule &r) {
		QString clip;
		if (!r.video.isEmpty()) {
			const alerts::MediaInfo info = m_engine->media(r.video);
			clip = info.ok         ? (info.seconds > 0 ? seconds(info.seconds) : QStringLiteral("clip"))
			       : info.checking ? QStringLiteral("checking…")
					       : QStringLiteral("missing");
			if (r.minAmount > 0)
				clip += QStringLiteral(" · from %1").arg(QLocale().toString(r.minAmount));
		} else {
			clip = r.key == QLatin1String("resub") ? QStringLiteral("sub clip") : QStringLiteral("no clip");
		}
		return clip;
	};
	QStringList keys;
	for (const KindRule &r : rules)
		keys.append(r.key);

	// The same kinds: update the rows in place, so focus stays where it is and
	// a checkbox is never deleted while it is still emitting toggled (UIA-2).
	if (keys == m_kindKeys) {
		for (const KindRule &r : rules) {
			const KindRow row = m_kindWidgets.value(r.key);
			if (row.box && row.box->isChecked() != r.enabled) {
				const QSignalBlocker block(row.box);
				row.box->setChecked(r.enabled);
			}
			if (row.info) {
				row.info->setText(clipText(r));
				row.info->setToolTip(r.video.isEmpty() ? QString() : shortName(r.video));
			}
		}
		return;
	}

	while (QLayoutItem *it = m_kindRows->takeAt(0)) {
		if (QWidget *w = it->widget()) {
			w->hide();
			w->deleteLater();
		}
		delete it;
	}
	m_kindKeys = keys;
	m_kindWidgets.clear();
	for (const KindRule &r : rules) {
		auto *row = new QWidget;
		auto *h = new QHBoxLayout(row);
		h->setContentsMargins(0, 2, 0, 2);
		h->setSpacing(8);
		auto *box = new QCheckBox(alerts::alertKindLabel(r.key), row);
		box->setChecked(r.enabled);
		box->setMinimumWidth(130);
		box->setAccessibleName(QStringLiteral("Play %1 alerts").arg(alerts::alertKindLabel(r.key).toLower()));
		const QString key = r.key;
		connect(box, &QCheckBox::toggled, this, [this, key](bool on) {
			KindRule rule = m_engine->rule(key);
			rule.enabled = on;
			m_engine->setRule(rule);
		});
		h->addWidget(box);
		auto *info = label(clipText(r), "Hint", row);
		info->setToolTip(r.video.isEmpty() ? QString() : shortName(r.video));
		h->addWidget(info, 1);
		auto *edit = button(QStringLiteral("Edit…"), QStringLiteral("ghost"), row);
		edit->setAccessibleName(QStringLiteral("Edit the %1 alert").arg(alerts::alertKindLabel(r.key).toLower()));
		connect(edit, &QPushButton::clicked, this, [this, key]() { openKindEditor(key); });
		h->addWidget(edit);
		m_kindRows->addWidget(row);
		m_kindWidgets.insert(key, KindRow{box, info});
	}
}

void AlertsPage::refreshPlacement()
{
	m_updatingPlacement = true;
	const alerts::AlertLayout l = m_engine->layout();
	if (QAbstractButton *b = m_anchorGroup->button(l.anchor))
		b->setChecked(true);
	const QSignalBlocker b1(m_scale), b2(m_margin), b3(m_captionOn), b4(m_font), b5(m_fontSize), b6(m_captionOffset);
	m_scale->setValue(l.scalePct);
	m_scaleValue->setText(QStringLiteral("%1 %").arg(l.scalePct));
	m_margin->setValue(l.marginPct);
	m_marginValue->setText(QStringLiteral("%1 %").arg(l.marginPct));
	m_captionOn->setChecked(l.caption);
	m_font->setCurrentFont(QFont(l.font));
	if (!m_fontSize->hasFocus()) // committed on editingFinished (UIA-6)
		m_fontSize->setValue(l.fontSize);
	setColorButton(m_color, l.color);
	setColorButton(m_outline, l.outline);
	m_captionOffset->setValue(l.captionOffsetPct);
	for (QWidget *w : std::initializer_list<QWidget *>{m_font, m_fontSize, m_color, m_outline, m_captionOffset})
		w->setEnabled(l.caption);
	m_updatingPlacement = false;
}

void AlertsPage::refreshQueue()
{
	const bool hasCurrent = m_engine->hasCurrent();
	if (hasCurrent) {
		const AlertItem cur = m_engine->current();
		m_nowTitle->setText(itemTitle(cur));
		const qint64 el = m_engine->currentElapsedMs();
		const qint64 limit = std::max<qint64>(1, m_engine->currentLimitMs());
		m_nowDetail->setText(cur.caption.isEmpty() ? QStringLiteral("Playing on stream")
							   : QStringLiteral("Playing on stream · “%1”").arg(cur.caption));
		m_progress->setValue(int(std::min<qint64>(1000, el * 1000 / limit)));
		if (!m_progressTimer.isActive())
			m_progressTimer.start();
	} else {
		m_nowTitle->setText(m_engine->paused() ? QStringLiteral("Paused") : QStringLiteral("Nothing playing"));
		m_nowDetail->setText(m_engine->paused() ? QStringLiteral("New alerts wait until you resume.")
							: QStringLiteral("Alerts for new channel events play here in order."));
		m_progress->setValue(0);
		m_progressTimer.stop();
	}
	m_skip->setEnabled(hasCurrent);
	m_pause->setText(m_engine->paused() ? QStringLiteral("Resume") : QStringLiteral("Pause"));

	const QVector<AlertItem> pending = m_engine->pending();
	m_clear->setEnabled(!pending.isEmpty());
	QString counts = QStringLiteral("%1 waiting").arg(pending.size());
	if (m_engine->droppedCount())
		counts += QStringLiteral(" · %1 dropped in a burst").arg(m_engine->droppedCount());
	if (m_engine->mergedCount())
		counts += QStringLiteral(" · %1 follows merged").arg(m_engine->mergedCount());
	m_queueCounts->setText(counts);

	// The waiting list keeps its rows (and scroll position) while only the
	// waiting times move; it is rebuilt when the queue itself changes (UIA-7).
	const QDateTime now = QDateTime::currentDateTimeUtc();
	const bool sameRows = !pending.isEmpty() && m_pendingList->count() == pending.size() &&
			      m_pendingList->item(0)->flags() != Qt::NoItemFlags;
	if (!sameRows) {
		const int scroll = m_pendingList->verticalScrollBar()->value();
		m_pendingList->clear();
		for (int i = 0; i < pending.size(); ++i)
			new QListWidgetItem(m_pendingList);
		if (pending.isEmpty()) {
			auto *it = new QListWidgetItem(QStringLiteral("No alerts waiting"), m_pendingList);
			it->setForeground(theme::text2);
			it->setFlags(Qt::NoItemFlags);
		}
		m_pendingList->verticalScrollBar()->setValue(scroll);
	}
	for (int i = 0; i < pending.size(); ++i) {
		const AlertItem &p = pending.at(i);
		QListWidgetItem *it = m_pendingList->item(i);
		it->setText(QStringLiteral("%1   ·  waiting %2 s").arg(itemTitle(p)).arg(p.received.secsTo(now)));
		it->setToolTip(QStringLiteral("Waiting since %1").arg(p.received.toLocalTime().toString(QStringLiteral("HH:mm:ss"))));
	}

	const QVector<AlertItem> history = m_engine->history();
	QString signature;
	for (const AlertItem &h : history)
		signature += QStringLiteral("%1:%2:%3;").arg(h.id).arg(int(h.status)).arg(h.note.size());
	if (signature == m_historySignature && m_historyList->count() > 0) {
		m_replay->setEnabled(m_historyList->currentItem() != nullptr &&
				     m_historyList->currentItem()->data(Qt::UserRole).toULongLong() != 0);
		m_stop->setEnabled(m_auditionPlaying || m_auditionPending);
		return;
	}
	m_historySignature = signature;
	const quint64 selected = m_historyList->currentItem() ? m_historyList->currentItem()->data(Qt::UserRole).toULongLong() : 0;
	const int historyScroll = m_historyList->verticalScrollBar()->value();
	const QSignalBlocker block(m_historyList);
	m_historyList->clear();
	for (const AlertItem &h : history) {
		QString line = QStringLiteral("%1   %2   %3")
				       .arg(h.received.toLocalTime().toString(QStringLiteral("HH:mm")),
					    alerts::statusLabel(h.status), itemTitle(h));
		if (h.replay)
			line += QStringLiteral("  (replay)");
		auto *it = new QListWidgetItem(line, m_historyList);
		it->setData(Qt::UserRole, QVariant::fromValue<qulonglong>(h.id));
		if (!h.note.isEmpty())
			it->setToolTip(h.note);
		if (h.status == AlertStatus::Failed)
			it->setForeground(theme::rec);
		else if (h.status == AlertStatus::Missed || h.status == AlertStatus::Skipped || h.status == AlertStatus::Cleared)
			it->setForeground(theme::text2);
		if (h.id == selected)
			m_historyList->setCurrentItem(it);
	}
	if (m_historyList->count() == 0) {
		auto *it = new QListWidgetItem(QStringLiteral("No alerts played yet"), m_historyList);
		it->setForeground(theme::text2);
		it->setFlags(Qt::NoItemFlags);
	}
	m_historyList->verticalScrollBar()->setValue(historyScroll);
	m_replay->setEnabled(m_historyList->currentItem() != nullptr &&
			     m_historyList->currentItem()->data(Qt::UserRole).toULongLong() != 0);
	m_stop->setEnabled(m_auditionPlaying || m_auditionPending);
}

// --- events ---------------------------------------------------------------------------------

void AlertsPage::showEvent(QShowEvent *event)
{
	QFrame::showEvent(event);
	ensureStage();
	if (m_stage)
		m_stage->setRenderingEnabled(true);
	fitStage();
	refresh();
}

void AlertsPage::hideEvent(QHideEvent *event)
{
	stopAudition();
	if (m_stage)
		m_stage->setRenderingEnabled(false);
	QFrame::hideEvent(event);
}

void AlertsPage::resizeEvent(QResizeEvent *event)
{
	QFrame::resizeEvent(event);
	QTimer::singleShot(0, this, &AlertsPage::fitStage);
}

// =============================================================================================
// AlertKindDialog
// =============================================================================================

AlertKindDialog::AlertKindDialog(AlertEngine *engine, const QString &kindKey, QWidget *parent)
	: QDialog(parent),
	  m_engine(engine),
	  m_key(kindKey)
{
	const KindRule r = engine->rule(kindKey);
	m_video = r.video;
	m_audio = r.audio;
	setWindowTitle(QStringLiteral("%1 alert").arg(alerts::alertKindLabel(kindKey)));
	setModal(true);
	// A newly chosen file is checked off the UI thread: show what it is once known.
	connect(engine, &AlertEngine::changed, this, &AlertKindDialog::updateInfo);
	setMinimumWidth(520);
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(22, 20, 22, 16);
	lay->setSpacing(14);
	lay->addWidget(label(QStringLiteral("%1 alert").arg(alerts::alertKindLabel(kindKey)), "SectionTitle", this));

	auto *form = new QFormLayout;
	form->setHorizontalSpacing(12);
	form->setVerticalSpacing(10);
	form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	form->setLabelAlignment(Qt::AlignLeft | Qt::AlignTop);

	m_enabled = new QCheckBox(QStringLiteral("Play an alert for this event"), this);
	m_enabled->setChecked(r.enabled);
	form->addRow(rowLabel(QStringLiteral("Play"), this), m_enabled);

	auto fileField = [this](QLabel **name, QLabel **info, QHBoxLayout *buttons) {
		auto *w = new QWidget(this);
		auto *v = new QVBoxLayout(w);
		v->setContentsMargins(0, 0, 0, 0);
		v->setSpacing(4);
		*name = elidedLabel(QString(), w);
		(*name)->setObjectName(QStringLiteral("Value"));
		*info = label(QString(), "Hint", w);
		(*info)->setTextFormat(Qt::PlainText);
		(*info)->setWordWrap(true);
		v->addWidget(*name);
		v->addWidget(*info);
		v->addLayout(buttons);
		return w;
	};
	const QString start = engine->packFolder().isEmpty()
				      ? QStandardPaths::writableLocation(QStandardPaths::DownloadLocation)
				      : engine->packFolder();

	auto *videoButtons = new QHBoxLayout;
	videoButtons->setSpacing(6);
	auto *chooseVideo = button(QStringLiteral("Choose clip…"), QString(), this);
	connect(chooseVideo, &QPushButton::clicked, this, [this, start]() {
		QStringList patterns;
		for (const QString &e : alerts::videoExtensions())
			patterns << QStringLiteral("*.") + e;
		const QString file = QFileDialog::getOpenFileName(
			this, QStringLiteral("Choose an alert clip"), m_video.isEmpty() ? start : QFileInfo(m_video).absolutePath(),
			QStringLiteral("Video clips (%1)").arg(patterns.join(QLatin1Char(' '))));
		if (!file.isEmpty()) {
			m_video = file;
			updateInfo();
		}
	});
	videoButtons->addWidget(chooseVideo);
	if (kindKey == QLatin1String("resub")) {
		auto *useSub = button(QStringLiteral("Use the subscription clip"), QStringLiteral("ghost"), this);
		connect(useSub, &QPushButton::clicked, this, [this]() {
			m_video.clear();
			m_audio.clear();
			updateInfo();
		});
		videoButtons->addWidget(useSub);
	}
	videoButtons->addStretch(1);
	form->addRow(rowLabel(QStringLiteral("Clip"), this), fileField(&m_videoName, &m_videoInfo, videoButtons));

	auto *audioButtons = new QHBoxLayout;
	audioButtons->setSpacing(6);
	auto *chooseAudio = button(QStringLiteral("Choose sound…"), QString(), this);
	connect(chooseAudio, &QPushButton::clicked, this, [this, start]() {
		QStringList patterns;
		for (const QString &e : alerts::audioExtensions())
			patterns << QStringLiteral("*.") + e;
		const QString file = QFileDialog::getOpenFileName(
			this, QStringLiteral("Choose an alert sound"), m_audio.isEmpty() ? start : QFileInfo(m_audio).absolutePath(),
			QStringLiteral("Sounds (%1)").arg(patterns.join(QLatin1Char(' '))));
		if (!file.isEmpty()) {
			m_audio = file;
			updateInfo();
		}
	});
	audioButtons->addWidget(chooseAudio);
	m_ownSound = button(QStringLiteral("Use the clip's own sound"), QStringLiteral("ghost"), this);
	connect(m_ownSound, &QPushButton::clicked, this, [this]() {
		m_audio.clear();
		updateInfo();
	});
	audioButtons->addWidget(m_ownSound);
	audioButtons->addStretch(1);
	form->addRow(rowLabel(QStringLiteral("Sound"), this), fileField(&m_audioName, &m_audioInfo, audioButtons));

	auto *volRow = new QHBoxLayout;
	m_volume = new QSlider(Qt::Horizontal, this);
	m_volume->setRange(0, 100);
	m_volume->setValue(r.volume);
	m_volume->setAccessibleName(QStringLiteral("Volume of this alert"));
	m_volumeValue = label(QStringLiteral("%1 %").arg(r.volume), "Readout", this);
	fitReadout(m_volumeValue, QStringLiteral("100 %"));
	connect(m_volume, &QSlider::valueChanged, this, [this](int v) { m_volumeValue->setText(QStringLiteral("%1 %").arg(v)); });
	volRow->addWidget(m_volume, 1);
	volRow->addWidget(m_volumeValue);
	form->addRow(rowLabel(QStringLiteral("Volume"), this), volRow);

	if (kindKey == QLatin1String("bits") || kindKey == QLatin1String("gift") || kindKey == QLatin1String("raid")) {
		m_min = new QSpinBox(this);
		m_min->setRange(0, 1000000);
		m_min->setValue(r.minAmount);
		m_min->setSpecialValueText(QStringLiteral("Any amount"));
		m_min->setSuffix(kindKey == QLatin1String("bits")   ? QStringLiteral(" bits")
				 : kindKey == QLatin1String("gift") ? QStringLiteral(" subs")
								    : QStringLiteral(" viewers"));
		m_min->setAccessibleName(QStringLiteral("Smallest amount that plays an alert"));
		form->addRow(rowLabel(QStringLiteral("At least"), this), m_min);
	}

	auto *capBox = new QWidget(this);
	auto *capLay = new QVBoxLayout(capBox);
	capLay->setContentsMargins(0, 0, 0, 0);
	capLay->setSpacing(4);
	m_caption = new QLineEdit(r.caption, capBox);
	m_caption->setMaxLength(160);
	m_caption->setAccessibleName(QStringLiteral("Caption"));
	m_caption->setPlaceholderText(QStringLiteral("No caption"));
	capLay->addWidget(m_caption);
	m_captionPreview = label(QString(), "Muted", capBox);
	m_captionPreview->setTextFormat(Qt::PlainText);
	m_captionPreview->setWordWrap(true);
	capLay->addWidget(m_captionPreview);
	auto *help = label(QStringLiteral("{name}, {amount}, {bits}, {subs}, {months}, {viewers}, {tier}. Shown as plain "
					  "text; chat messages are never shown."),
			   "Hint", capBox);
	help->setWordWrap(true);
	capLay->addWidget(help);
	connect(m_caption, &QLineEdit::textChanged, this, &AlertKindDialog::updateInfo);
	form->addRow(rowLabel(QStringLiteral("Caption"), this), capBox);

	m_maxSeconds = new QSpinBox(this);
	m_maxSeconds->setRange(0, 120);
	m_maxSeconds->setValue(r.maxSeconds);
	m_maxSeconds->setSpecialValueText(QStringLiteral("Whole clip"));
	m_maxSeconds->setSuffix(QStringLiteral(" s"));
	m_maxSeconds->setAccessibleName(QStringLiteral("Longest time the alert plays"));
	form->addRow(rowLabel(QStringLiteral("Length"), this), m_maxSeconds);
	lay->addLayout(form);

	auto *buttons = new QDialogButtonBox(this);
	auto *auditionBtn = buttons->addButton(QStringLiteral("Save and audition"), QDialogButtonBox::ActionRole);
	auto *cancel = buttons->addButton(QStringLiteral("Cancel"), QDialogButtonBox::RejectRole);
	auto *saveBtn = buttons->addButton(QStringLiteral("Save"), QDialogButtonBox::AcceptRole);
	saveBtn->setProperty("variant", QStringLiteral("primary"));
	saveBtn->setDefault(true);
	repolish(saveBtn);
	Q_UNUSED(cancel)
	connect(auditionBtn, &QPushButton::clicked, this, [this]() {
		save();
		emit auditionRequested(m_key);
	});
	connect(buttons, &QDialogButtonBox::accepted, this, [this]() {
		save();
		accept();
	});
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
	lay->addWidget(buttons);
	applyDarkTitleBar(this);
	updateInfo();
}

void AlertKindDialog::updateInfo()
{
	const bool usesSub = m_key == QLatin1String("resub") && m_video.isEmpty();
	const KindRule sub = m_engine->rule(QStringLiteral("sub"));
	const QString video = usesSub ? sub.video : m_video;
	const QString audio = usesSub ? sub.audio : m_audio;
	alerts::MediaInfo vi;
	if (video.isEmpty()) {
		setElidedText(m_videoName, QStringLiteral("No clip"));
		m_videoInfo->setText(QStringLiteral("Choose a clip; transparent WebM plays over your scene."));
		setTone(m_videoInfo, QString());
	} else {
		vi = m_engine->media(video);
		setElidedText(m_videoName, usesSub ? QStringLiteral("Subscription clip (%1)").arg(shortName(video)) : shortName(video));
		m_videoName->setToolTip(QDir::toNativeSeparators(video));
		if (!vi.ok) {
			m_videoInfo->setText(vi.problem);
			setTone(m_videoInfo, vi.checking ? QString() : QStringLiteral("warn"));
		} else {
			QStringList parts;
			if (vi.width > 0)
				parts << QStringLiteral("%1 × %2").arg(vi.width).arg(vi.height);
			if (vi.seconds > 0)
				parts << seconds(vi.seconds);
			parts << (vi.alpha ? QStringLiteral("transparent") : QStringLiteral("no transparency: covers the scene"));
			m_videoInfo->setText(parts.join(QStringLiteral(" · ")));
			setTone(m_videoInfo, vi.alpha ? QString() : QStringLiteral("warn"));
		}
	}
	if (audio.isEmpty()) {
		setElidedText(m_audioName, QStringLiteral("The clip's own sound"));
		m_audioInfo->setText(QStringLiteral("Plays whatever sound the clip has (none for most transparent clips)."));
		setTone(m_audioInfo, QString());
	} else {
		const alerts::MediaInfo ai = m_engine->media(audio);
		setElidedText(m_audioName, shortName(audio));
		m_audioName->setToolTip(QDir::toNativeSeparators(audio));
		if (!ai.ok) {
			m_audioInfo->setText(ai.problem);
			setTone(m_audioInfo, ai.checking ? QString() : QStringLiteral("warn"));
		} else {
			const QString note = alerts::alignmentNote(vi, ai);
			m_audioInfo->setText(QStringLiteral("%1 · %2").arg(seconds(ai.seconds).isEmpty() ? ai.format : seconds(ai.seconds),
									   note.isEmpty() ? QStringLiteral("starts with the clip")
											  : note));
			setTone(m_audioInfo, note.isEmpty() ? QString() : QStringLiteral("warn"));
		}
	}
	m_ownSound->setEnabled(!m_audio.isEmpty());
	AlertItem sample = m_engine->testItem(m_key);
	const QString preview = alerts::renderCaption(m_caption->text(), sample);
	m_captionPreview->setText(m_caption->text().trimmed().isEmpty() ? QStringLiteral("No caption")
									  : QStringLiteral("Preview: %1").arg(preview));
}

void AlertKindDialog::save()
{
	KindRule r = m_engine->rule(m_key);
	r.enabled = m_enabled->isChecked();
	r.video = m_video;
	r.audio = m_audio;
	r.volume = m_volume->value();
	if (m_min)
		r.minAmount = m_min->value();
	r.caption = m_caption->text().trimmed();
	r.maxSeconds = m_maxSeconds->value();
	m_engine->setRule(r);
}

} // namespace spindle::ui
