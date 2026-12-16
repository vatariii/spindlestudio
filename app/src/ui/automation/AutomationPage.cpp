// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/automation/AutomationPage.hpp"

#include "alerts/AlertEngine.hpp"
#include "app/Studio.hpp"
#include "automation/Rewards.hpp"
#include "engine/BroadcastEngine.hpp"
#include "twitch/TwitchBroker.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"
#include "ui/Icons.hpp"
#include "ui/automation/RuleDialog.hpp"
#include "ui/automation/RuleEditing.hpp"
#include "ui/automation/RuleFlow.hpp"

#include <QButtonGroup>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QPushButton>
#include <QRegularExpression>
#include <QShowEvent>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTabWidget>
#include <QToolButton>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace spindle::ui {

using namespace automation;

namespace {

constexpr int kIdRole = Qt::UserRole + 1;

QString roleLabel(const QString &role)
{
	if (role == QLatin1String("subscriber"))
		return QStringLiteral("Subscribers and up");
	if (role == QLatin1String("vip"))
		return QStringLiteral("VIPs and up");
	if (role == QLatin1String("moderator"))
		return QStringLiteral("Moderators and you");
	if (role == QLatin1String("broadcaster"))
		return QStringLiteral("Only you");
	return QStringLiteral("Everyone");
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

QString cooldownText(const Conditions &c)
{
	QStringList parts;
	if (c.cooldownSec > 0)
		parts << seconds(c.cooldownSec);
	if (c.userCooldownSec > 0)
		parts << QStringLiteral("%1 per viewer").arg(seconds(c.userCooldownSec));
	return parts.isEmpty() ? QStringLiteral("None") : parts.join(QStringLiteral(", "));
}

QTreeWidget *makeTree(const QStringList &headers, const QString &name, QWidget *parent)
{
	auto *t = new QTreeWidget(parent);
	t->setObjectName(name);
	t->setHeaderLabels(headers);
	t->setRootIsDecorated(false);
	t->setUniformRowHeights(true);
	t->setAlternatingRowColors(false);
	t->setSelectionMode(QAbstractItemView::SingleSelection);
	t->setAllColumnsShowFocus(true);
	t->setTextElideMode(Qt::ElideRight);
	t->header()->setStretchLastSection(true);
	t->header()->setSectionsMovable(false);
	t->header()->setHighlightSections(false);
	t->setFocusPolicy(Qt::StrongFocus);
	t->setAccessibleName(name);
	return t;
}

QLabel *emptyState(const QString &text, QWidget *parent)
{
	auto *l = label(text, "Hint", parent);
	l->setAlignment(Qt::AlignCenter);
	l->setWordWrap(true);
	l->setTextFormat(Qt::PlainText);
	l->setContentsMargins(24, 24, 24, 24);
	return l;
}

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

QString outcomeTone(const QString &outcome)
{
	if (outcome == QLatin1String("done"))
		return QStringLiteral("ok");
	if (outcome == QLatin1String("dry run"))
		return QStringLiteral("accent");
	if (outcome == QLatin1String("failed"))
		return QStringLiteral("error");
	if (outcome == QLatin1String("uncertain"))
		return QStringLiteral("warn");
	return QStringLiteral("muted");
}

QString outcomeLabel(const QString &outcome)
{
	if (outcome == QLatin1String("done"))
		return QStringLiteral("Ran");
	if (outcome == QLatin1String("dry run"))
		return QStringLiteral("Dry run");
	if (outcome == QLatin1String("not run"))
		return QStringLiteral("Not run");
	if (outcome == QLatin1String("failed"))
		return QStringLiteral("Failed");
	if (outcome == QLatin1String("uncertain"))
		return QStringLiteral("Uncertain");
	if (outcome == QLatin1String("dropped"))
		return QStringLiteral("Dropped");
	if (outcome == QLatin1String("cancelled"))
		return QStringLiteral("Cancelled");
	return outcome;
}

QString stepLabel(const QString &result)
{
	if (result == QLatin1String("done"))
		return QStringLiteral("Done");
	if (result == QLatin1String("would"))
		return QStringLiteral("Would run");
	if (result == QLatin1String("test"))
		return QStringLiteral("TEST only");
	if (result == QLatin1String("skipped"))
		return QStringLiteral("Skipped");
	if (result == QLatin1String("failed"))
		return QStringLiteral("Failed");
	if (result == QLatin1String("uncertain"))
		return QStringLiteral("Uncertain");
	if (result == QLatin1String("cancelled"))
		return QStringLiteral("Cancelled");
	if (result == QLatin1String("working"))
		return QStringLiteral("Running…");
	return result;
}

QString stepTone(const QString &result)
{
	if (result == QLatin1String("done"))
		return QStringLiteral("ok");
	if (result == QLatin1String("would"))
		return QStringLiteral("accent");
	if (result == QLatin1String("failed"))
		return QStringLiteral("error");
	if (result == QLatin1String("uncertain"))
		return QStringLiteral("warn");
	return QStringLiteral("muted");
}

QString redemptionState(const Redemption &d, QString *tone)
{
	*tone = QStringLiteral("muted");
	if (d.work == QLatin1String("working")) {
		*tone = QStringLiteral("accent");
		return QStringLiteral("Sending…");
	}
	if (d.work == QLatin1String("uncertain")) {
		*tone = QStringLiteral("warn");
		return QStringLiteral("No answer — check Twitch's queue");
	}
	if (d.work == QLatin1String("failed")) {
		*tone = QStringLiteral("error");
		return QStringLiteral("Not changed: %1").arg(d.note);
	}
	if (d.status == QLatin1String("fulfilled")) {
		*tone = QStringLiteral("ok");
		return QStringLiteral("Fulfilled");
	}
	if (d.status == QLatin1String("canceled"))
		return QStringLiteral("Refunded");
	*tone = QStringLiteral("warn");
	return QStringLiteral("Waiting");
}

QWidget *toolbar(QWidget *parent, QHBoxLayout **row)
{
	auto *w = new QWidget(parent);
	auto *h = new QHBoxLayout(w);
	h->setContentsMargins(0, 0, 0, 0);
	h->setSpacing(8);
	*row = h;
	return w;
}

} // namespace

AutomationPage::AutomationPage(AutomationEngine *engine, RewardsService *rewards, twitch::TwitchBroker *broker,
			       QWidget *parent)
	: QFrame(parent),
	  m_engine(engine),
	  m_rewards(rewards),
	  m_broker(broker)
{
	setObjectName(QStringLiteral("AutomationPage"));
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(28, 24, 28, 20);
	lay->setSpacing(12);

	// --- header --------------------------------------------------------------------------
	auto *titleRow = new QHBoxLayout;
	titleRow->setSpacing(10);
	titleRow->addWidget(label(QStringLiteral("Automation"), "PageTitle", this));
	m_modeChip = chip(QString(), QString(), this);
	titleRow->addWidget(m_modeChip);
	m_fixtureChip = chip(QStringLiteral("QA fixture — not your Twitch"), QStringLiteral("warn"), this);
	m_fixtureChip->setToolTip(QStringLiteral("A recorded test stand-in answers instead of Twitch. Nothing reaches your "
						 "channel."));
	titleRow->addWidget(m_fixtureChip);
	titleRow->addStretch(1);
	m_modeGroup = new QButtonGroup(this);
	m_modeGroup->setExclusive(true);
	auto modeButton = [this, titleRow](const QString &text, Mode mode, const QString &tip) {
		auto *b = new QPushButton(text, this);
		b->setObjectName(QStringLiteral("AutomationMode") + modeKey(mode));
		b->setProperty("toggle", true);
		b->setCheckable(true);
		holdCheckedWidth(b);
		b->setFocusPolicy(Qt::StrongFocus);
		b->setToolTip(tip);
		b->setAccessibleName(QStringLiteral("Automation mode: %1").arg(text));
		m_modeGroup->addButton(b, int(mode));
		titleRow->addWidget(b);
		return b;
	};
	m_off = modeButton(QStringLiteral("Off"), Mode::Off, QStringLiteral("Nothing is watched or run."));
	m_dry = modeButton(QStringLiteral("Dry run"), Mode::DryRun,
			   QStringLiteral("Enabled rules are traced in the Log. Nothing happens on stream or on Twitch."));
	m_armed = modeButton(QStringLiteral("Armed…"), Mode::Armed,
			     QStringLiteral("Enabled rules run for real. Asks first; never on by itself."));
	connect(m_modeGroup, &QButtonGroup::idClicked, this, [this](int id) { chooseMode(Mode(id)); });
	lay->addLayout(titleRow);

	auto *statusRow = new QHBoxLayout;
	statusRow->setSpacing(10);
	m_modeText = label(QString(), "Muted", this);
	m_modeText->setWordWrap(true);
	m_modeText->setTextFormat(Qt::PlainText);
	statusRow->addWidget(m_modeText, 1);
	m_queueText = label(QString(), "Muted", this);
	m_queueText->setTextFormat(Qt::PlainText);
	statusRow->addWidget(m_queueText);
	m_cancel = button(QStringLiteral("Cancel all"), QStringLiteral("ghost"), this);
	m_cancel->setToolTip(QStringLiteral("Stops the running rule and empties the queue. Steps already done stay done."));
	connect(m_cancel, &QPushButton::clicked, m_engine, &AutomationEngine::cancelAll);
	statusRow->addWidget(m_cancel);
	lay->addLayout(statusRow);

	m_tabs = new QTabWidget(this);
	m_tabs->addTab(buildRulesTab(), QStringLiteral("Rules"));
	m_tabs->addTab(buildCommandsTab(), QStringLiteral("Chat commands"));
	m_tabs->addTab(buildPointsTab(), QStringLiteral("Channel points"));
	m_tabs->addTab(buildLogTab(), QStringLiteral("Log"));
	connect(m_tabs, &QTabWidget::currentChanged, this, [this](int index) {
		// The reward list is read (never changed) the first time the tab opens.
		if (index == 2 && !m_pointsRead && m_rewards && m_rewards->readBlocker().isEmpty() &&
		    !m_rewards->known()) {
			m_pointsRead = true;
			m_rewards->refresh();
		}
	});
	lay->addWidget(m_tabs, 1);

	// Queued: a rule or command is switched from its own tree item's
	// itemChanged, and the refresh clears the trees (UIA-4).
	connect(
		m_engine, &AutomationEngine::rulesChanged, this,
		[this]() {
			refreshRules();
			refreshCommands();
		},
		Qt::QueuedConnection);
	connect(m_engine, &AutomationEngine::modeChanged, this, [this]() {
		refreshHeader();
		refreshRules();
		refreshCommands();
	});
	connect(m_engine, &AutomationEngine::queueChanged, this, &AutomationPage::refreshHeader);
	connect(m_engine, &AutomationEngine::auditChanged, this, &AutomationPage::refreshLog);
	if (m_rewards) {
		connect(m_rewards, &RewardsService::rewardsChanged, this, [this]() {
			refreshRewards();
			refreshRules();
			refreshHeader();
		});
		connect(m_rewards, &RewardsService::inboxChanged, this, &AutomationPage::refreshInbox);
		connect(m_rewards, &RewardsService::writeFinished, this,
			[this](const QString &what, bool ok, bool uncertain, const QString &message) {
				if (ok)
					setPointsStatus(QStringLiteral("%1: done on Twitch.").arg(what), QStringLiteral("ok"));
				else if (uncertain)
					setPointsStatus(QStringLiteral("%1: Twitch did not answer, so it is not known whether it "
								       "happened. Refresh, or check on Twitch, before trying again.")
								.arg(what),
							QStringLiteral("warn"));
				else
					setPointsStatus(QStringLiteral("%1: not done. %2").arg(what, message), QStringLiteral("error"));
			});
	}
	if (m_broker) {
		auto twitchChanged = [this]() {
			refreshHeader();
			refreshCommands();
			refreshRewards();
		};
		connect(m_broker, &twitch::TwitchBroker::stateChanged, this, twitchChanged);
		connect(m_broker, &twitch::TwitchBroker::identityChanged, this, twitchChanged);
		connect(m_broker, &twitch::TwitchBroker::botStateChanged, this, twitchChanged);
		connect(m_broker, &twitch::TwitchBroker::botIdentityChanged, this, twitchChanged);
	}
	if (alerts::AlertEngine *a = alerts::AlertEngine::instance()) {
		connect(a, &alerts::AlertEngine::changed, this, &AutomationPage::refreshRules);
		if (Studio *s = a->studio())
			if (engine::BroadcastEngine *e = s->engine()) {
				connect(e, &engine::BroadcastEngine::scenesChanged, this, &AutomationPage::refreshRules);
				connect(e, &engine::BroadcastEngine::sceneItemsChanged, this, &AutomationPage::refreshRules);
			}
	}

	refreshHeader();
	refreshRules();
	refreshCommands();
	refreshRewards();
	refreshInbox();
	refreshLog();
}

void AutomationPage::showTab(const QString &key)
{
	static const QStringList keys{QStringLiteral("rules"), QStringLiteral("commands"), QStringLiteral("points"),
				      QStringLiteral("log")};
	const int i = int(keys.indexOf(key));
	if (i >= 0)
		m_tabs->setCurrentIndex(i);
}

void AutomationPage::showEvent(QShowEvent *event)
{
	QFrame::showEvent(event);
	refreshHeader();
	refreshRules();
}

// --- tabs ----------------------------------------------------------------------------------------

QWidget *AutomationPage::buildRulesTab()
{
	auto *page = new QWidget(this);
	auto *v = new QVBoxLayout(page);
	v->setContentsMargins(0, 8, 0, 0);
	v->setSpacing(10);
	auto *card = panel(page);
	auto *cv = new QVBoxLayout(card);
	cv->setContentsMargins(16, 14, 16, 14);
	cv->setSpacing(10);

	QHBoxLayout *row = nullptr;
	cv->addWidget(toolbar(card, &row));
	// Flow (cards) or List (table): the same rules, the same saved model.
	auto *viewGroup = new QButtonGroup(card);
	viewGroup->setExclusive(true);
	auto viewButton = [&](const QString &text, const QString &iconName, const QString &tip, const QString &name) {
		auto *b = new QPushButton(icon(iconName), text, card);
		b->setObjectName(name);
		b->setProperty("toggle", true);
		b->setCheckable(true);
		holdCheckedWidth(b);
		b->setToolTip(tip);
		b->setAccessibleName(QStringLiteral("Show rules as a %1").arg(text.toLower()));
		viewGroup->addButton(b);
		row->addWidget(b);
		return b;
	};
	m_flowView = viewButton(QStringLiteral("Flow"), QStringLiteral("route"),
				QStringLiteral("Each rule as its steps: edit, reorder and trace them in place"),
				QStringLiteral("AutomationFlowView"));
	m_listView = viewButton(QStringLiteral("List"), QStringLiteral("list"),
				QStringLiteral("One line per rule, edited in a dialog; easier with a screen reader"),
				QStringLiteral("AutomationListView"));
	connect(m_flowView, &QPushButton::clicked, this, [this]() { setRulesView(true); });
	connect(m_listView, &QPushButton::clicked, this, [this]() { setRulesView(false); });
	row->addSpacing(8);
	auto *newRule = button(QStringLiteral("New rule…"), QStringLiteral("primary"), card);
	connect(newRule, &QPushButton::clicked, this, [this]() {
		if (m_flowMode)
			m_flow->newRule();
		else
			editRule(QString(), false);
	});
	row->addWidget(newRule);
	m_starterButton = new QToolButton(card);
	m_starterButton->setText(QStringLiteral("Add a starter"));
	m_starterButton->setProperty("menuButton", true);
	m_starterButton->setPopupMode(QToolButton::InstantPopup);
	m_starterButton->setToolTip(QStringLiteral("Ready-made rules to adapt. They are added turned off."));
	auto *menu = new QMenu(m_starterButton);
	for (const Starter &s : starters()) {
		if (s.rule.isCommand())
			continue; // offered on the Chat commands tab
		QAction *act = menu->addAction(s.title);
		act->setToolTip(s.description);
		connect(act, &QAction::triggered, this, [this, key = s.key, title = s.title]() {
			const QString id = m_engine->addStarter(key);
			if (id.isEmpty()) {
				showError(this, QStringLiteral("Starter not added"),
					  m_engine->readOnly() ? m_engine->loadProblem()
							       : QStringLiteral("There are already %1 rules.").arg(kMaxRules));
				return;
			}
			if (m_flowMode) {
				m_rulesNote->setText(m_flow->openRule(id)
							     ? QStringLiteral("Added \"%1\", turned off. Its steps are below: "
									      "change what you need, save, then turn it on.")
								       .arg(title)
							     : QStringLiteral("Added \"%1\", turned off. It is in the list on "
									      "the left.")
								       .arg(title));
			} else {
				m_rulesNote->setText(
					QStringLiteral("Added \"%1\", turned off. Check it with Edit, then turn it on.").arg(title));
				for (int i = 0; i < m_rulesTree->topLevelItemCount(); ++i)
					if (m_rulesTree->topLevelItem(i)->data(0, kIdRole).toString() == id)
						m_rulesTree->setCurrentItem(m_rulesTree->topLevelItem(i));
			}
			m_rulesNote->show();
		});
	}
	menu->setToolTipsVisible(true);
	m_starterButton->setMenu(menu);
	row->addWidget(m_starterButton);
	row->addStretch(1);
	m_editRule = button(QStringLiteral("Edit…"), QString(), card);
	m_testRule = button(QStringLiteral("Run test"), QString(), card);
	m_testRule->setToolTip(QStringLiteral("Sends a TEST event to this rule only. TEST events never write to Twitch."));
	m_deleteRule = button(QStringLiteral("Delete"), QStringLiteral("danger"), card);
	connect(m_editRule, &QPushButton::clicked, this, [this]() { editRule(selectedRule(m_rulesTree), false); });
	connect(m_testRule, &QPushButton::clicked, this, [this]() { testRule(currentRule()); });
	connect(m_deleteRule, &QPushButton::clicked, this, [this]() { deleteRule(currentRule()); });
	row->addWidget(m_editRule);
	row->addWidget(m_testRule);
	row->addWidget(m_deleteRule);

	m_rulesNote = label(QString(), "Hint", card);
	m_rulesNote->setTextFormat(Qt::PlainText);
	m_rulesNote->setWordWrap(true);
	m_rulesNote->hide();
	cv->addWidget(m_rulesNote);

	m_rulesStack = new QStackedWidget(card);
	m_rulesTree = makeTree({QStringLiteral("On"), QStringLiteral("Rule"), QStringLiteral("When"),
				QStringLiteral("Then"), QStringLiteral("Status")},
			       QStringLiteral("AutomationRules"), m_rulesStack);
	m_rulesTree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
	m_rulesTree->header()->resizeSection(1, 220);
	m_rulesTree->header()->resizeSection(2, 230);
	m_rulesTree->header()->resizeSection(3, 320);
	connect(m_rulesTree, &QTreeWidget::itemChanged, this, &AutomationPage::ruleToggled);
	connect(m_rulesTree, &QTreeWidget::itemSelectionChanged, this, &AutomationPage::updateRuleButtons);
	connect(m_rulesTree, &QTreeWidget::itemDoubleClicked, this,
		[this](QTreeWidgetItem *it) { editRule(it->data(0, kIdRole).toString(), false); });
	m_rulesStack->addWidget(m_rulesTree);
	m_rulesStack->addWidget(emptyState(QStringLiteral("No rules yet.\nAdd a starter or make a new rule. Rules are "
							  "saved turned off until you turn them on."),
					   m_rulesStack));
	m_flow = new RuleFlow(m_engine, m_rewards, m_rulesStack);
	m_flow->setStatusProvider(
		[this](const Rule &r, QString *tone, QString *tip) { return ruleStatus(r, tone, tip); });
	connect(m_flow, &RuleFlow::currentChanged, this, &AutomationPage::updateRuleButtons);
	m_rulesStack->addWidget(m_flow);
	cv->addWidget(m_rulesStack, 1);
	Studio *st = ruleedit::studio();
	m_flowMode = !st || st->settings().workspace.automationView != QLatin1String("list");
	m_flowView->setChecked(m_flowMode);
	m_listView->setChecked(!m_flowMode);
	m_editRule->setVisible(!m_flowMode);
	v->addWidget(card, 1);
	return page;
}

QWidget *AutomationPage::buildCommandsTab()
{
	auto *page = new QWidget(this);
	auto *v = new QVBoxLayout(page);
	v->setContentsMargins(0, 8, 0, 0);
	v->setSpacing(10);

	auto *bot = panel(page);
	auto *bh = new QHBoxLayout(bot);
	bh->setContentsMargins(16, 12, 16, 12);
	bh->setSpacing(12);
	m_botText = label(QString(), nullptr, bot);
	m_botText->setTextFormat(Qt::PlainText);
	m_botText->setWordWrap(true);
	bh->addWidget(m_botText, 1);
	m_botConnect = button(QStringLiteral("Open Connections"), QString(), bot);
	connect(m_botConnect, &QPushButton::clicked, this, &AutomationPage::openConnectionsRequested);
	bh->addWidget(m_botConnect);
	v->addWidget(bot);

	auto *card = panel(page);
	auto *cv = new QVBoxLayout(card);
	cv->setContentsMargins(16, 14, 16, 14);
	cv->setSpacing(10);
	QHBoxLayout *row = nullptr;
	cv->addWidget(toolbar(card, &row));
	auto *add = button(QStringLiteral("New command…"), QStringLiteral("primary"), card);
	connect(add, &QPushButton::clicked, this, [this]() { editRule(QString(), true); });
	row->addWidget(add);
	for (const Starter &s : starters()) {
		if (!s.rule.isCommand())
			continue;
		auto *b = button(QStringLiteral("Add %1").arg(QLatin1Char('!') + s.rule.trigger.command), QStringLiteral("ghost"),
				 card);
		b->setToolTip(s.description);
		connect(b, &QPushButton::clicked, this, [this, key = s.key]() {
			if (m_engine->addStarter(key).isEmpty())
				showError(this, QStringLiteral("Command not added"),
					  m_engine->readOnly() ? m_engine->loadProblem()
							       : QStringLiteral("There are already %1 rules.").arg(kMaxRules));
		});
		row->addWidget(b);
	}
	row->addStretch(1);
	m_editCommand = button(QStringLiteral("Edit…"), QString(), card);
	m_testCommand = button(QStringLiteral("Run test"), QString(), card);
	m_testCommand->setToolTip(QStringLiteral("Sends a TEST chat message. The reply is traced, never sent."));
	m_deleteCommand = button(QStringLiteral("Delete"), QStringLiteral("danger"), card);
	connect(m_editCommand, &QPushButton::clicked, this, [this]() { editRule(selectedRule(m_commandsTree), true); });
	connect(m_testCommand, &QPushButton::clicked, this, [this]() { testRule(selectedRule(m_commandsTree)); });
	connect(m_deleteCommand, &QPushButton::clicked, this, [this]() { deleteRule(selectedRule(m_commandsTree)); });
	row->addWidget(m_editCommand);
	row->addWidget(m_testCommand);
	row->addWidget(m_deleteCommand);

	QStringList reserved;
	for (const QString &c : reservedCommands())
		reserved << QLatin1Char('!') + c;
	auto *note = label(QStringLiteral("%1 belong to Spindle's request bot, so Studio never answers them. The bot "
					  "replies with its own account, at most once per command cooldown.")
				   .arg(reserved.join(QStringLiteral(", "))),
			   "Hint", card);
	note->setWordWrap(true);
	note->setTextFormat(Qt::PlainText);
	cv->addWidget(note);

	m_commandsStack = new QStackedWidget(card);
	m_commandsTree = makeTree({QStringLiteral("On"), QStringLiteral("Command"), QStringLiteral("Who can use it"),
				   QStringLiteral("Cooldown"), QStringLiteral("Reply"), QStringLiteral("Status")},
				  QStringLiteral("AutomationCommands"), m_commandsStack);
	m_commandsTree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
	m_commandsTree->header()->resizeSection(1, 130);
	m_commandsTree->header()->resizeSection(2, 160);
	m_commandsTree->header()->resizeSection(3, 160);
	m_commandsTree->header()->resizeSection(4, 300);
	connect(m_commandsTree, &QTreeWidget::itemChanged, this, &AutomationPage::ruleToggled);
	connect(m_commandsTree, &QTreeWidget::itemSelectionChanged, this, &AutomationPage::updateRuleButtons);
	connect(m_commandsTree, &QTreeWidget::itemDoubleClicked, this,
		[this](QTreeWidgetItem *it) { editRule(it->data(0, kIdRole).toString(), true); });
	m_commandsStack->addWidget(m_commandsTree);
	m_commandsStack->addWidget(emptyState(QStringLiteral("No chat commands yet.\nA command is a word after \"!\" "
							     "that the bot answers, such as !lurk."),
					      m_commandsStack));
	cv->addWidget(m_commandsStack, 1);
	v->addWidget(card, 1);
	return page;
}

QWidget *AutomationPage::buildPointsTab()
{
	auto *page = new QWidget(this);
	auto *v = new QVBoxLayout(page);
	v->setContentsMargins(0, 8, 0, 0);
	v->setSpacing(12);

	// The outcome of the last write to Twitch (a button here, or a rule).
	m_pointsStatus = label(QString(), "Hint", page);
	m_pointsStatus->setTextFormat(Qt::PlainText);
	m_pointsStatus->setWordWrap(true);
	m_pointsStatus->setContentsMargins(4, 0, 4, 0);
	m_pointsStatus->hide();
	v->addWidget(m_pointsStatus);

	// Rewards ----------------------------------------------------------------------------------
	auto *card = panel(page);
	auto *cv = new QVBoxLayout(card);
	cv->setContentsMargins(16, 14, 16, 14);
	cv->setSpacing(10);
	auto *head = new QHBoxLayout;
	head->setSpacing(10);
	head->addWidget(label(QStringLiteral("Rewards"), "PanelTitle", card));
	m_pointsText = label(QString(), "Muted", card);
	m_pointsText->setTextFormat(Qt::PlainText);
	m_pointsText->setWordWrap(true);
	head->addWidget(m_pointsText, 1);
	m_pointsConnect = button(QStringLiteral("Open Connections"), QString(), card);
	connect(m_pointsConnect, &QPushButton::clicked, this, &AutomationPage::openConnectionsRequested);
	head->addWidget(m_pointsConnect);
	m_refreshRewards = button(QStringLiteral("Refresh"), QString(), card);
	m_refreshRewards->setToolTip(QStringLiteral("Reads the reward list from Twitch. Nothing is changed."));
	connect(m_refreshRewards, &QPushButton::clicked, this, [this]() {
		m_pointsRead = true;
		m_rewards->refresh();
	});
	head->addWidget(m_refreshRewards);
	cv->addLayout(head);

	QHBoxLayout *row = nullptr;
	cv->addWidget(toolbar(card, &row));
	m_createReward = button(QStringLiteral("Create reward…"), QString(), card);
	m_createReward->setToolTip(QStringLiteral("Creates a reward that Spindle Studio can manage. It starts turned off."));
	connect(m_createReward, &QPushButton::clicked, this, &AutomationPage::createReward);
	row->addWidget(m_createReward);
	row->addStretch(1);
	m_toggleReward = button(QStringLiteral("Turn off…"), QString(), card);
	m_pauseReward = button(QStringLiteral("Pause…"), QString(), card);
	m_costReward = button(QStringLiteral("Cost and cooldown…"), QString(), card);
	m_manageOnTwitch = button(QStringLiteral("Manage on Twitch"), QStringLiteral("ghost"), card);
	m_manageOnTwitch->setToolTip(QStringLiteral("Opens your rewards on Twitch's dashboard in the browser."));
	connect(m_toggleReward, &QPushButton::clicked, this, [this]() { toggleReward(false); });
	connect(m_pauseReward, &QPushButton::clicked, this, [this]() { toggleReward(true); });
	connect(m_costReward, &QPushButton::clicked, this, &AutomationPage::editCostAndCooldown);
	connect(m_manageOnTwitch, &QPushButton::clicked, this, [this]() { openOnTwitch(false); });
	row->addWidget(m_toggleReward);
	row->addWidget(m_pauseReward);
	row->addWidget(m_costReward);
	row->addWidget(m_manageOnTwitch);

	m_rewardsStack = new QStackedWidget(card);
	m_rewardsTree = makeTree({QStringLiteral("Reward"), QStringLiteral("Cost"), QStringLiteral("State"),
				  QStringLiteral("Cooldown"), QStringLiteral("Made by")},
				 QStringLiteral("AutomationRewards"), m_rewardsStack);
	m_rewardsTree->header()->resizeSection(0, 260);
	m_rewardsTree->header()->resizeSection(1, 90);
	m_rewardsTree->header()->resizeSection(2, 150);
	m_rewardsTree->header()->resizeSection(3, 120);
	connect(m_rewardsTree, &QTreeWidget::itemSelectionChanged, this, &AutomationPage::updatePointButtons);
	m_rewardsStack->addWidget(m_rewardsTree);
	m_rewardsEmpty = emptyState(QString(), m_rewardsStack);
	m_rewardsStack->addWidget(m_rewardsEmpty);
	cv->addWidget(m_rewardsStack, 1);
	v->addWidget(card, 1);

	// Inbox ------------------------------------------------------------------------------------
	auto *inbox = panel(page);
	auto *iv = new QVBoxLayout(inbox);
	iv->setContentsMargins(16, 14, 16, 14);
	iv->setSpacing(10);
	QHBoxLayout *irow = nullptr;
	iv->addWidget(toolbar(inbox, &irow));
	irow->addWidget(label(QStringLiteral("Redemptions"), "PanelTitle", inbox));
	auto *ihint = label(QStringLiteral("This session only, newest first"), "Muted", inbox);
	irow->addWidget(ihint);
	irow->addStretch(1);
	m_fulfill = button(QStringLiteral("Mark fulfilled…"), QString(), inbox);
	m_refund = button(QStringLiteral("Refund…"), QString(), inbox);
	m_openQueue = button(QStringLiteral("Open Twitch's queue"), QStringLiteral("ghost"), inbox);
	m_openQueue->setToolTip(QStringLiteral("Opens your reward queue on Twitch in the browser."));
	m_clearInbox = button(QStringLiteral("Clear list"), QStringLiteral("ghost"), inbox);
	m_clearInbox->setToolTip(QStringLiteral("Empties this list. Twitch's queue is not touched."));
	connect(m_fulfill, &QPushButton::clicked, this, [this]() { resolveSelected(true); });
	connect(m_refund, &QPushButton::clicked, this, [this]() { resolveSelected(false); });
	connect(m_openQueue, &QPushButton::clicked, this, [this]() { openOnTwitch(true); });
	connect(m_clearInbox, &QPushButton::clicked, this, [this]() { m_rewards->clearInbox(); });
	irow->addWidget(m_fulfill);
	irow->addWidget(m_refund);
	irow->addWidget(m_openQueue);
	irow->addWidget(m_clearInbox);
	m_inboxStack = new QStackedWidget(inbox);
	m_inboxTree = makeTree({QStringLiteral("Time"), QStringLiteral("Reward"), QStringLiteral("Viewer"),
				QStringLiteral("Their message"), QStringLiteral("Status")},
			       QStringLiteral("AutomationInbox"), m_inboxStack);
	m_inboxTree->header()->resizeSection(0, 90);
	m_inboxTree->header()->resizeSection(1, 200);
	m_inboxTree->header()->resizeSection(2, 160);
	m_inboxTree->header()->resizeSection(3, 280);
	connect(m_inboxTree, &QTreeWidget::itemSelectionChanged, this, &AutomationPage::updatePointButtons);
	m_inboxStack->addWidget(m_inboxTree);
	m_inboxStack->addWidget(emptyState(QStringLiteral("No redemptions this session. They appear here as viewers "
							  "redeem rewards while Twitch is connected."),
					   m_inboxStack));
	iv->addWidget(m_inboxStack, 1);
	v->addWidget(inbox, 1);
	return page;
}

QWidget *AutomationPage::buildLogTab()
{
	auto *page = new QWidget(this);
	auto *v = new QVBoxLayout(page);
	v->setContentsMargins(0, 8, 0, 0);
	v->setSpacing(10);
	auto *card = panel(page);
	auto *cv = new QVBoxLayout(card);
	cv->setContentsMargins(16, 14, 16, 14);
	cv->setSpacing(10);
	QHBoxLayout *row = nullptr;
	cv->addWidget(toolbar(card, &row));
	row->addWidget(label(QStringLiteral("Show"), "Muted", card));
	m_logFilter = new QComboBox(card);
	m_logFilter->addItem(QStringLiteral("Everything"), QString());
	m_logFilter->addItem(QStringLiteral("Ran"), QStringLiteral("ran"));
	m_logFilter->addItem(QStringLiteral("Dry run"), QStringLiteral("dry"));
	m_logFilter->addItem(QStringLiteral("Problems"), QStringLiteral("problems"));
	m_logFilter->setAccessibleName(QStringLiteral("Show log entries"));
	m_logFilter->setSizeAdjustPolicy(QComboBox::AdjustToContents);
	connect(m_logFilter, &QComboBox::currentIndexChanged, this, &AutomationPage::refreshLog);
	row->addWidget(m_logFilter);
	m_logCount = label(QString(), "Muted", card);
	row->addWidget(m_logCount);
	row->addStretch(1);
	m_clearLog = button(QStringLiteral("Clear log…"), QStringLiteral("ghost"), card);
	connect(m_clearLog, &QPushButton::clicked, this, [this]() {
		if (confirm(this, QStringLiteral("Clear the automation log"),
			    QStringLiteral("Deletes every entry, here and in the log file. This cannot be undone."),
			    QStringLiteral("Clear log")))
			m_engine->clearAudit();
	});
	row->addWidget(m_clearLog);

	m_logStack = new QStackedWidget(card);
	m_logTree = makeTree({QStringLiteral("Time"), QStringLiteral("Rule"), QStringLiteral("Event"),
			      QStringLiteral("Outcome"), QStringLiteral("Details")},
			     QStringLiteral("AutomationLog"), m_logStack);
	m_logTree->setRootIsDecorated(true);
	m_logTree->setUniformRowHeights(false);
	m_logTree->header()->resizeSection(0, 110);
	m_logTree->header()->resizeSection(1, 240);
	m_logTree->header()->resizeSection(2, 240);
	m_logTree->header()->resizeSection(3, 130);
	m_logStack->addWidget(m_logTree);
	m_logStack->addWidget(emptyState(QStringLiteral("Nothing yet. Every rule that runs, would run in dry run, or is "
						       "held back is listed here with each step's outcome."),
					 m_logStack));
	cv->addWidget(m_logStack, 1);
	v->addWidget(card, 1);
	return page;
}

// --- refresh -------------------------------------------------------------------------------------

void AutomationPage::refreshHeader()
{
	const Mode mode = m_engine->mode();
	{
		const QSignalBlocker block(m_modeGroup);
		if (QAbstractButton *b = m_modeGroup->button(int(mode)))
			b->setChecked(true);
	}
	m_modeChip->setText(modeLabel(mode));
	setTone(m_modeChip, mode == Mode::Armed ? QStringLiteral("live")
			    : mode == Mode::DryRun ? QStringLiteral("accent")
						   : QStringLiteral("planned"));
	m_fixtureChip->setVisible(m_engine->usingFixture() || (m_rewards && m_rewards->usingFixture()));

	int enabled = 0;
	for (const Rule &r : m_engine->rules())
		enabled += r.enabled ? 1 : 0;
	QString text;
	if (!m_engine->loadProblem().isEmpty()) {
		text = m_engine->loadProblem();
		setTone(m_modeText, QStringLiteral("error"));
	} else {
		setTone(m_modeText, QString());
		if (mode == Mode::Off)
			text = QStringLiteral("Off: no event is looked at and nothing runs.");
		else if (mode == Mode::DryRun)
			text = QStringLiteral("Dry run: %1 enabled %2 traced in the Log. Nothing happens on stream or on "
					      "Twitch.")
				       .arg(enabled)
				       .arg(enabled == 1 ? QStringLiteral("rule is") : QStringLiteral("rules are"));
		else
			text = QStringLiteral("Armed: %1 enabled %2 for real. TEST events never write to Twitch, and "
					      "automation never starts or ends your stream.")
				       .arg(enabled)
				       .arg(enabled == 1 ? QStringLiteral("rule runs") : QStringLiteral("rules run"));
	}
	m_modeText->setText(text);
	const int queued = m_engine->queuedCount();
	const bool running = m_engine->running();
	QString q;
	if (running)
		q = QStringLiteral("Running \"%1\"").arg(m_engine->currentRuleName());
	if (queued > 0)
		q += (q.isEmpty() ? QString() : QStringLiteral(" · ")) + QStringLiteral("%1 waiting").arg(queued);
	m_queueText->setText(q);
	m_queueText->setVisible(!q.isEmpty());
	m_cancel->setVisible(running || queued > 0);
	m_armed->setEnabled(!m_engine->readOnly());
}

QString AutomationPage::ruleStatus(const Rule &rule, QString *tone, QString *tooltip) const
{
	const QStringList problems = m_engine->problems(rule);
	if (!problems.isEmpty()) {
		*tone = QStringLiteral("warn");
		*tooltip = problems.join(QLatin1Char('\n'));
		return problems.first();
	}
	tooltip->clear();
	if (!rule.enabled) {
		*tone = QStringLiteral("muted");
		return QStringLiteral("Turned off");
	}
	switch (m_engine->mode()) {
	case Mode::Armed:
		*tone = QStringLiteral("ok");
		return QStringLiteral("Live");
	case Mode::DryRun:
		*tone = QStringLiteral("accent");
		return QStringLiteral("Traced (dry run)");
	case Mode::Off:
		break;
	}
	*tone = QStringLiteral("muted");
	return QStringLiteral("Waiting (automation off)");
}

void AutomationPage::refreshRules()
{
	const QString keep = selectedRule(m_rulesTree);
	m_filling = true;
	m_rulesTree->clear();
	int count = 0;
	for (const Rule &r : m_engine->rules()) {
		if (r.isCommand())
			continue;
		++count;
		auto *it = new QTreeWidgetItem(m_rulesTree);
		it->setData(0, kIdRole, r.id);
		it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
		it->setCheckState(0, r.enabled ? Qt::Checked : Qt::Unchecked);
		it->setToolTip(0, r.enabled ? QStringLiteral("On: turn off to stop this rule") : QStringLiteral("Off: turn on "
														"to use this "
														"rule"));
		it->setText(1, r.name);
		it->setText(2, describeTrigger(r));
		it->setToolTip(2, describeTrigger(r));
		QStringList does;
		for (const Action &a : r.actions)
			does << describeAction(a);
		it->setText(3, does.join(QStringLiteral(" → ")));
		it->setToolTip(3, does.join(QLatin1Char('\n')));
		QString tone, tip;
		it->setText(4, ruleStatus(r, &tone, &tip));
		it->setToolTip(4, tip.isEmpty() ? it->text(4) : tip);
		it->setForeground(4, toneColor(tone));
		if (!r.enabled)
			for (int c = 1; c < 4; ++c)
				it->setForeground(c, theme::text2);
		if (r.id == keep)
			m_rulesTree->setCurrentItem(it);
	}
	m_filling = false;
	m_rulesStack->setCurrentIndex(m_flowMode ? 2 : (count == 0 ? 1 : 0));
	m_starterButton->setEnabled(!m_engine->readOnly());
	if (m_flow)
		m_flow->refreshStatus(); // scenes, sources and alerts change what a rule lacks
	updateRuleButtons();
}

void AutomationPage::refreshCommands()
{
	const QString keep = selectedRule(m_commandsTree);
	m_filling = true;
	m_commandsTree->clear();
	int count = 0;
	for (const Rule &r : m_engine->rules()) {
		if (!r.isCommand())
			continue;
		++count;
		auto *it = new QTreeWidgetItem(m_commandsTree);
		it->setData(0, kIdRole, r.id);
		it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
		it->setCheckState(0, r.enabled ? Qt::Checked : Qt::Unchecked);
		it->setText(1, QLatin1Char('!') + r.trigger.command);
		it->setText(2, roleLabel(r.when.minRole));
		it->setText(3, cooldownText(r.when));
		QString reply;
		for (const Action &a : r.actions)
			if (a.type == kActReply)
				reply = a.text;
		it->setText(4, reply);
		it->setToolTip(4, reply);
		QString tone, tip;
		it->setText(5, ruleStatus(r, &tone, &tip));
		it->setToolTip(5, tip.isEmpty() ? it->text(5) : tip);
		it->setForeground(5, toneColor(tone));
		if (!r.enabled)
			for (int c = 1; c < 5; ++c)
				it->setForeground(c, theme::text2);
		if (r.id == keep)
			m_commandsTree->setCurrentItem(it);
	}
	m_filling = false;
	m_commandsStack->setCurrentIndex(count == 0 ? 1 : 0);

	// Who answers: the bot account, through its own sign-in.
	QString botLine;
	bool needsConnections = false;
	if (m_engine->usingFixture()) {
		botLine = QStringLiteral("QA fixture: replies go to a recorded test stand-in and never reach Twitch chat.");
	} else if (!m_broker) {
		botLine = QStringLiteral("Twitch is not available in this session, so commands cannot be answered.");
	} else {
		QString why;
		if (m_broker->canSendAs(true, &why)) {
			const twitch::TwitchIdentity bot = m_broker->botIdentity();
			botLine = QStringLiteral("Replies come from the bot account %1. Nothing is sent unless automation "
						 "is armed.")
					  .arg(bot.displayName.isEmpty() ? bot.login : bot.displayName);
		} else {
			botLine = QStringLiteral("The bot can't reply yet: %1 Commands are still traced in dry run.").arg(why);
			needsConnections = true;
		}
	}
	m_botText->setText(botLine);
	m_botConnect->setVisible(needsConnections);
	updateRuleButtons();
}

void AutomationPage::refreshRewards()
{
	if (!m_rewards)
		return;
	const QString keep = selectedReward();
	m_rewardsTree->clear();
	const QString blocker = m_rewards->readBlocker();
	const QVector<Reward> list = m_rewards->rewards();
	int mine = 0;
	for (const Reward &r : list) {
		mine += r.manageable ? 1 : 0;
		auto *it = new QTreeWidgetItem(m_rewardsTree);
		it->setData(0, kIdRole, r.id);
		it->setText(0, r.title);
		it->setToolTip(0, r.prompt.isEmpty() ? r.title : r.title + QStringLiteral("\n") + r.prompt);
		it->setText(1, QLocale().toString(r.cost));
		it->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
		QString state = !r.enabled ? QStringLiteral("Off") : r.paused ? QStringLiteral("Paused") : QStringLiteral("On");
		if (r.enabled && !r.inStock)
			state += QStringLiteral(" · out of stock");
		it->setText(2, state);
		it->setForeground(2, toneColor(!r.enabled ? QStringLiteral("muted")
					       : r.paused ? QStringLiteral("warn")
							  : QStringLiteral("ok")));
		it->setText(3, r.cooldownOn && r.cooldownSec > 0 ? seconds(r.cooldownSec) : QStringLiteral("None"));
		it->setText(4, r.manageable ? QStringLiteral("Spindle Studio") : QStringLiteral("Another app or Twitch"));
		it->setForeground(4, r.manageable ? theme::lilac : theme::text2);
		it->setToolTip(4, r.manageable ? QStringLiteral("Spindle Studio can change this reward and complete its "
								"redemptions.")
					       : QStringLiteral("Twitch lets only the app that made this reward change it. "
								"Studio can still react to its redemptions. Change it on "
								"Twitch's dashboard."));
		if (r.id == keep)
			m_rewardsTree->setCurrentItem(it);
	}
	QString line;
	bool connectButton = false;
	if (!blocker.isEmpty()) {
		line = blocker;
		connectButton = !m_rewards->usingFixture();
		m_rewardsEmpty->setText(QStringLiteral("Your rewards appear here once Twitch is connected with permission "
						       "to read channel points."));
	} else if (m_rewards->refreshing()) {
		line = QStringLiteral("Reading rewards from Twitch…");
		m_rewardsEmpty->setText(line);
	} else if (!m_rewards->lastError().isEmpty()) {
		line = m_rewards->lastError();
		m_rewardsEmpty->setText(QStringLiteral("The reward list could not be read. Try Refresh."));
	} else if (!m_rewards->known()) {
		line = QStringLiteral("Not read yet.");
		m_rewardsEmpty->setText(QStringLiteral("Press Refresh to read your rewards from Twitch."));
	} else {
		line = QStringLiteral("%1 %2 · %3 made by Spindle Studio")
			       .arg(list.size())
			       .arg(list.size() == 1 ? QStringLiteral("reward") : QStringLiteral("rewards"))
			       .arg(mine);
		m_rewardsEmpty->setText(QStringLiteral("Your channel has no custom rewards yet."));
	}
	if (m_rewards->usingFixture())
		line = QStringLiteral("QA fixture: %1").arg(line);
	m_pointsText->setText(line);
	setTone(m_pointsText, !m_rewards->lastError().isEmpty() && blocker.isEmpty() ? QStringLiteral("warn") : QString());
	m_pointsConnect->setVisible(connectButton);
	m_refreshRewards->setEnabled(blocker.isEmpty() && !m_rewards->refreshing());
	m_rewardsStack->setCurrentIndex(list.isEmpty() ? 1 : 0);
	updatePointButtons();
}

void AutomationPage::refreshInbox()
{
	if (!m_rewards)
		return;
	const QString keep = selectedRedemption();
	m_inboxTree->clear();
	const QVector<Redemption> list = m_rewards->inbox();
	for (const Redemption &d : list) {
		auto *it = new QTreeWidgetItem(m_inboxTree);
		it->setData(0, kIdRole, d.id);
		it->setText(0, d.at.toLocalTime().toString(QStringLiteral("HH:mm:ss")));
		it->setText(1, (d.test ? QStringLiteral("TEST · ") : QString()) + d.rewardTitle);
		it->setText(2, d.user);
		// Viewer text: plain text, one line, never interpreted.
		const QString input = d.input.simplified();
		it->setText(3, input);
		// The app-wide guard escapes it when shown; escaping it here as well
		// would show the escaping (UIA-1).
		it->setToolTip(3, input);
		QString tone;
		it->setText(4, redemptionState(d, &tone));
		it->setToolTip(4, d.note.isEmpty() ? it->text(4) : d.note);
		it->setForeground(4, toneColor(tone));
		if (d.test)
			for (int c = 0; c < 4; ++c)
				it->setForeground(c, theme::text2);
		if (d.id == keep)
			m_inboxTree->setCurrentItem(it);
	}
	m_inboxStack->setCurrentIndex(list.isEmpty() ? 1 : 0);
	m_clearInbox->setEnabled(!list.isEmpty());
	updatePointButtons();
}

void AutomationPage::refreshLog()
{
	const QString filter = m_logFilter->currentData().toString();
	m_logTree->clear();
	const QVector<AuditEntry> entries = m_engine->audit();
	int shown = 0;
	for (const AuditEntry &e : entries) {
		const bool problem = e.outcome == QLatin1String("failed") || e.outcome == QLatin1String("uncertain") ||
				     e.outcome == QLatin1String("not run") || e.outcome == QLatin1String("dropped") ||
				     e.outcome == QLatin1String("cancelled");
		if (filter == QLatin1String("ran") && e.outcome != QLatin1String("done"))
			continue;
		if (filter == QLatin1String("dry") && e.outcome != QLatin1String("dry run"))
			continue;
		if (filter == QLatin1String("problems") && !problem)
			continue;
		++shown;
		auto *it = new QTreeWidgetItem(m_logTree);
		it->setText(0, e.at.toLocalTime().toString(QStringLiteral("HH:mm:ss")));
		it->setToolTip(0, e.at.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
		it->setText(1, e.ruleName);
		QStringList marks;
		if (e.test)
			marks << QStringLiteral("TEST");
		if (e.fixture)
			marks << QStringLiteral("QA fixture");
		it->setText(2, (marks.isEmpty() ? QString() : marks.join(QStringLiteral(" · ")) + QStringLiteral(" · ")) +
				       e.trigger);
		it->setToolTip(2, it->text(2));
		it->setText(3, outcomeLabel(e.outcome));
		it->setForeground(3, toneColor(outcomeTone(e.outcome)));
		it->setText(4, e.note);
		it->setToolTip(4, e.note);
		for (const AuditStep &s : e.steps) {
			auto *c = new QTreeWidgetItem(it);
			c->setText(1, s.action);
			c->setToolTip(1, s.action);
			c->setText(3, stepLabel(s.result));
			c->setForeground(3, toneColor(stepTone(s.result)));
			c->setText(4, s.detail);
			c->setToolTip(4, s.detail);
			for (int col : {1, 4})
				c->setForeground(col, theme::text1);
		}
		// The newest entries open by default, so the last test shows its trace.
		if (shown <= 3)
			it->setExpanded(true);
	}
	m_logCount->setText(entries.isEmpty() ? QString()
					      : QStringLiteral("%1 of %2 entries").arg(shown).arg(entries.size()));
	m_logStack->setCurrentIndex(shown == 0 ? 1 : 0);
	m_clearLog->setEnabled(!entries.isEmpty());
}

void AutomationPage::updateRuleButtons()
{
	const bool rule = !currentRule().isEmpty();
	m_editRule->setEnabled(rule && !m_engine->readOnly());
	m_testRule->setEnabled(rule);
	m_testRule->setToolTip(m_flowMode ? QStringLiteral("Sends a TEST event to the saved rule (Trace tries unsaved "
							   "changes). TEST events never write to Twitch.")
					  : QStringLiteral("Sends a TEST event to this rule only. TEST events never write "
							   "to Twitch."));
	m_deleteRule->setEnabled(rule && !m_engine->readOnly());
	const bool cmd = !selectedRule(m_commandsTree).isEmpty();
	m_editCommand->setEnabled(cmd && !m_engine->readOnly());
	m_testCommand->setEnabled(cmd);
	m_deleteCommand->setEnabled(cmd && !m_engine->readOnly());
}

void AutomationPage::updatePointButtons()
{
	if (!m_rewards)
		return;
	const QString write = m_rewards->writeBlocker();
	const auto r = m_rewards->reward(selectedReward());
	const QString foreign = QStringLiteral("Made by another app or on Twitch's site: Twitch lets only the app that made "
					       "it change it. Use Manage on Twitch.");
	auto gate = [&](QPushButton *b, const QString &normalTip) {
		QString tip = normalTip;
		bool on = r.has_value();
		if (!r)
			tip = QStringLiteral("Select a reward first.");
		else if (!r->manageable) {
			on = false;
			tip = foreign;
		} else if (!write.isEmpty()) {
			on = false;
			tip = write;
		}
		b->setEnabled(on);
		b->setToolTip(tip);
	};
	m_toggleReward->setText(r && !r->enabled ? QStringLiteral("Turn on…") : QStringLiteral("Turn off…"));
	m_pauseReward->setText(r && r->paused ? QStringLiteral("Resume…") : QStringLiteral("Pause…"));
	gate(m_toggleReward, QStringLiteral("Shows what changes, then asks before writing to Twitch."));
	gate(m_pauseReward, QStringLiteral("Paused rewards stay visible but can't be redeemed."));
	gate(m_costReward, QStringLiteral("Shows the current values, then asks before writing to Twitch."));
	m_createReward->setEnabled(write.isEmpty());
	m_createReward->setToolTip(write.isEmpty() ? QStringLiteral("Creates a reward that Spindle Studio can manage. It "
								    "starts turned off.")
						   : write);
	const bool haveLogin = m_broker && !m_broker->identity().login.isEmpty();
	m_manageOnTwitch->setEnabled(haveLogin);
	m_openQueue->setEnabled(haveLogin);

	const auto d = m_rewards->redemption(selectedRedemption());
	QString why;
	bool can = d.has_value();
	if (!d)
		why = QStringLiteral("Select a redemption first.");
	else if (d->test)
		why = QStringLiteral("TEST redemptions are not on Twitch.");
	else if (d->status != QLatin1String("unfulfilled"))
		why = QStringLiteral("Already %1.").arg(d->status == QLatin1String("canceled") ? QStringLiteral("refunded")
											      : d->status);
	else if (d->work == QLatin1String("working"))
		why = QStringLiteral("Waiting for Twitch's answer.");
	else if (d->work == QLatin1String("uncertain"))
		why = QStringLiteral("The last attempt got no answer. Check Twitch's queue; Studio will not retry it.");
	else if (!write.isEmpty())
		why = write;
	else if (const auto rr = m_rewards->reward(d->rewardId); !rr || !rr->manageable)
		why = QStringLiteral("Only the app that made this reward can complete it. Use Twitch's queue.");
	can = can && why.isEmpty();
	m_fulfill->setEnabled(can);
	m_refund->setEnabled(can);
	m_fulfill->setToolTip(can ? QStringLiteral("Asks first, then tells Twitch it was fulfilled.") : why);
	m_refund->setToolTip(can ? QStringLiteral("Asks first, then tells Twitch to give the points back.") : why);
}

// --- actions -------------------------------------------------------------------------------------

void AutomationPage::chooseMode(Mode mode)
{
	if (mode != Mode::Armed) {
		if (m_engine->mode() == Mode::Armed)
			m_engine->disarm();
		m_engine->setMode(mode);
		refreshHeader();
		return;
	}
	if (m_engine->mode() == Mode::Armed)
		return;
	// Arming: say exactly what will happen for real.
	QStringList broadcast, twitchWrites, blocked;
	int enabled = 0;
	for (const Rule &r : m_engine->rules()) {
		if (!r.enabled)
			continue;
		++enabled;
		const QStringList p = m_engine->problems(r);
		if (!p.isEmpty()) {
			blocked << QStringLiteral("• %1: %2").arg(r.name, p.first());
			continue;
		}
		if (r.affectsBroadcast())
			broadcast << QStringLiteral("• %1").arg(r.name);
		if (r.writesTwitch())
			twitchWrites << QStringLiteral("• %1").arg(r.name);
	}
	QString text;
	if (enabled == 0)
		text = QStringLiteral("No rule is turned on, so nothing will run until you turn one on.\n\n");
	if (!broadcast.isEmpty())
		text += QStringLiteral("These change what viewers see or hear:\n%1\n\n").arg(broadcast.join(QLatin1Char('\n')));
	if (!twitchWrites.isEmpty())
		text += QStringLiteral("These write to Twitch (bot replies or redemption status):\n%1\n\n")
				.arg(twitchWrites.join(QLatin1Char('\n')));
	if (!blocked.isEmpty())
		text += QStringLiteral("These will not run until fixed:\n%1\n\n").arg(blocked.join(QLatin1Char('\n')));
	text += QStringLiteral("Automation never starts or ends your stream. It stays armed only until you disarm it or "
			       "close Spindle Studio.");
	if (!confirm(this, QStringLiteral("Arm automation"), text, QStringLiteral("Arm"), false)) {
		refreshHeader();
		return;
	}
	QString why;
	if (!m_engine->arm(&why))
		showError(this, QStringLiteral("Automation not armed"), why);
	refreshHeader();
}

QString AutomationPage::currentRule() const
{
	if (m_flowMode && m_flow)
		return m_flow->isNew() ? QString() : m_flow->currentId();
	return selectedRule(m_rulesTree);
}

bool AutomationPage::setRulesView(bool flow)
{
	if (flow != m_flowMode) {
		if (!flow) {
			// Leaving the Flow: unsaved changes are settled first.
			if (!m_flow->settleChanges()) {
				m_flowView->setChecked(true);
				return false;
			}
			const QString id = m_flow->isNew() ? QString() : m_flow->currentId();
			m_flowMode = false;
			refreshRules();
			for (int i = 0; i < m_rulesTree->topLevelItemCount(); ++i)
				if (m_rulesTree->topLevelItem(i)->data(0, kIdRole).toString() == id)
					m_rulesTree->setCurrentItem(m_rulesTree->topLevelItem(i));
		} else {
			const QString id = selectedRule(m_rulesTree);
			m_flowMode = true;
			refreshRules();
			if (!id.isEmpty())
				m_flow->openRule(id);
		}
		if (Studio *st = ruleedit::studio()) {
			const QString view = flow ? QStringLiteral("flow") : QStringLiteral("list");
			if (st->settings().workspace.automationView != view) {
				st->settings().workspace.automationView = view;
				st->saveSettings();
			}
		}
	}
	m_flowView->setChecked(m_flowMode);
	m_listView->setChecked(!m_flowMode);
	m_editRule->setVisible(!m_flowMode);
	m_rulesNote->hide();
	updateRuleButtons();
	return true;
}

QString AutomationPage::selectedRule(QTreeWidget *tree) const
{
	const QList<QTreeWidgetItem *> sel = tree ? tree->selectedItems() : QList<QTreeWidgetItem *>();
	return sel.isEmpty() ? QString() : sel.first()->data(0, kIdRole).toString();
}

void AutomationPage::editRule(const QString &id, bool command)
{
	if (m_engine->readOnly()) {
		showError(this, QStringLiteral("Rules can't be changed"), m_engine->loadProblem());
		return;
	}
	Rule rule;
	if (!id.isEmpty()) {
		const auto found = m_engine->rule(id);
		if (!found)
			return;
		rule = *found;
		command = rule.isCommand();
	}
	RuleDialog dlg(m_engine, m_rewards, rule, command, this);
	while (dlg.exec() == QDialog::Accepted) {
		QString why;
		if (m_engine->saveRule(dlg.rule(), &why))
			return;
		showError(this, QStringLiteral("Rule not saved"), why);
	}
}

void AutomationPage::testRule(const QString &id)
{
	const auto r = m_engine->rule(id);
	if (!r)
		return;
	if (m_engine->mode() == Mode::Armed && r->affectsBroadcast()) {
		QStringList does;
		for (const Action &a : r->actions)
			if (actionAffectsBroadcast(a.type))
				does << QStringLiteral("• %1").arg(describeAction(a));
		if (!confirm(this, QStringLiteral("Run a test while armed"),
			     QStringLiteral("Automation is armed, so this TEST event really does this on your program "
					    "output (and on stream, if you are live):\n%1\n\nTwitch is never written to "
					    "for TEST events.")
				     .arg(does.join(QLatin1Char('\n'))),
			     QStringLiteral("Run test"), false))
			return;
	}
	QString why;
	m_engine->runTest(id, &why);
	// The trace (or the reason it did not run) is in the Log.
	m_logFilter->setCurrentIndex(0);
	showTab(QStringLiteral("log"));
	if (m_logTree->topLevelItemCount() > 0)
		m_logTree->setCurrentItem(m_logTree->topLevelItem(0));
}

void AutomationPage::deleteRule(const QString &id)
{
	const auto r = m_engine->rule(id);
	if (!r)
		return;
	const bool inFlow = m_flowMode && m_flow && m_flow->currentId() == id && !r->isCommand();
	const bool unsaved = inFlow && m_flow->isDirty();
	if (!confirm(this, r->isCommand() ? QStringLiteral("Delete command") : QStringLiteral("Delete rule"),
		     QStringLiteral("Delete \"%1\"?%2 Its log entries stay.")
			     .arg(r->name, unsaved ? QStringLiteral(" Your unsaved changes to it go too.") : QString()),
		     QStringLiteral("Delete")))
		return;
	// In the Flow, the rule after it opens next (or the one before).
	QString next;
	if (inFlow) {
		QStringList ids;
		for (const Rule &x : m_engine->rules())
			if (!x.isCommand())
				ids << x.id;
		const int at = int(ids.indexOf(id));
		if (at >= 0)
			next = at + 1 < ids.size() ? ids.at(at + 1) : (at > 0 ? ids.at(at - 1) : QString());
		m_flow->closeRule();
	}
	m_engine->removeRule(id);
	if (!next.isEmpty())
		m_flow->openRule(next);
}

void AutomationPage::ruleToggled(QTreeWidgetItem *item, int column)
{
	if (m_filling || column != 0 || !item)
		return;
	const QString id = item->data(0, kIdRole).toString();
	const bool on = item->checkState(0) == Qt::Checked;
	QString why;
	if (!m_engine->setRuleEnabled(id, on, &why)) {
		// After itemChanged has returned: the refresh deletes this item (UIA-4).
		QTimer::singleShot(0, this, [this, why]() {
			refreshRules();
			refreshCommands();
			showError(this, QStringLiteral("Rule not changed"), why);
		});
	}
}

// --- channel points ------------------------------------------------------------------------------

QString AutomationPage::selectedReward() const
{
	const QList<QTreeWidgetItem *> sel = m_rewardsTree->selectedItems();
	return sel.isEmpty() ? QString() : sel.first()->data(0, kIdRole).toString();
}

QString AutomationPage::selectedRedemption() const
{
	const QList<QTreeWidgetItem *> sel = m_inboxTree->selectedItems();
	return sel.isEmpty() ? QString() : sel.first()->data(0, kIdRole).toString();
}

void AutomationPage::setPointsStatus(const QString &text, const QString &tone)
{
	m_pointsStatus->setText(text);
	setTone(m_pointsStatus, tone);
	m_pointsStatus->setVisible(!text.isEmpty());
}

void AutomationPage::createReward()
{
	QDialog dlg(this);
	dlg.setWindowTitle(QStringLiteral("Create a reward"));
	dlg.setModal(true);
	dlg.setMinimumWidth(480);
	auto *v = new QVBoxLayout(&dlg);
	v->setContentsMargins(22, 20, 22, 16);
	v->setSpacing(14);
	v->addWidget(label(QStringLiteral("Create a reward"), "SectionTitle", &dlg));
	auto *note = label(QStringLiteral("Creates the reward on your Twitch channel, turned off: viewers see it only "
					  "after you turn it on. Spindle Studio can change only rewards it created."),
			   "Hint", &dlg);
	note->setWordWrap(true);
	v->addWidget(note);
	auto *form = new QFormLayout;
	form->setHorizontalSpacing(12);
	form->setVerticalSpacing(10);
	auto *title = new QLineEdit(&dlg);
	title->setMaxLength(45);
	title->setPlaceholderText(QStringLiteral("Hydrate!"));
	auto *cost = new QSpinBox(&dlg);
	cost->setRange(1, 10000000);
	cost->setValue(500);
	cost->setGroupSeparatorShown(true);
	cost->setSuffix(QStringLiteral(" points"));
	auto *prompt = new QLineEdit(&dlg);
	prompt->setMaxLength(200);
	prompt->setPlaceholderText(QStringLiteral("Optional description viewers see"));
	form->addRow(label(QStringLiteral("Title"), "Muted", &dlg), title);
	form->addRow(label(QStringLiteral("Cost"), "Muted", &dlg), cost);
	form->addRow(label(QStringLiteral("Description"), "Muted", &dlg), prompt);
	v->addLayout(form);
	auto *buttons = new QDialogButtonBox(&dlg);
	buttons->addButton(QStringLiteral("Cancel"), QDialogButtonBox::RejectRole);
	QPushButton *ok = buttons->addButton(QStringLiteral("Create on Twitch"), QDialogButtonBox::AcceptRole);
	ok->setProperty("variant", QStringLiteral("primary"));
	ok->setEnabled(false);
	repolish(ok);
	connect(title, &QLineEdit::textChanged, &dlg,
		[ok](const QString &t) { ok->setEnabled(!t.simplified().isEmpty()); });
	connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	v->addWidget(buttons);
	applyDarkTitleBar(&dlg);
	if (dlg.exec() != QDialog::Accepted)
		return;
	QString why;
	if (!m_rewards->createReward(title->text(), cost->value(), prompt->text(), &why, {}))
		showError(this, QStringLiteral("Reward not created"), why);
	else
		setPointsStatus(QStringLiteral("Creating \"%1\" on Twitch…").arg(title->text().simplified()),
				QStringLiteral("accent"));
}

void AutomationPage::toggleReward(bool pauseInstead)
{
	const auto r = m_rewards->reward(selectedReward());
	if (!r)
		return;
	QString title, text, accept;
	if (pauseInstead) {
		const bool pause = !r->paused;
		title = pause ? QStringLiteral("Pause reward") : QStringLiteral("Resume reward");
		text = QStringLiteral("\"%1\"\nNow: %2\nAfter: %3")
			       .arg(r->title, r->paused ? QStringLiteral("paused") : QStringLiteral("redeemable"),
				    pause ? QStringLiteral("paused — still listed, but viewers can't redeem it")
					  : QStringLiteral("redeemable"));
		accept = pause ? QStringLiteral("Pause on Twitch") : QStringLiteral("Resume on Twitch");
		if (!confirm(this, title, text, accept, false))
			return;
		QString why;
		if (!m_rewards->setPaused(r->id, pause, &why, {}))
			showError(this, QStringLiteral("Reward not changed"), why);
		else
			setPointsStatus(QStringLiteral("Sending to Twitch…"), QStringLiteral("accent"));
		return;
	}
	const bool enable = !r->enabled;
	title = enable ? QStringLiteral("Turn reward on") : QStringLiteral("Turn reward off");
	text = QStringLiteral("\"%1\"\nNow: %2\nAfter: %3")
		       .arg(r->title, r->enabled ? QStringLiteral("on") : QStringLiteral("off"),
			    enable ? QStringLiteral("on — viewers can see and redeem it")
				   : QStringLiteral("off — hidden from viewers until you turn it on"));
	accept = enable ? QStringLiteral("Turn on on Twitch") : QStringLiteral("Turn off on Twitch");
	if (!confirm(this, title, text, accept, false))
		return;
	QString why;
	if (!m_rewards->setEnabled(r->id, enable, &why, {}))
		showError(this, QStringLiteral("Reward not changed"), why);
	else
		setPointsStatus(QStringLiteral("Sending to Twitch…"), QStringLiteral("accent"));
}

void AutomationPage::editCostAndCooldown()
{
	const auto r = m_rewards->reward(selectedReward());
	if (!r)
		return;
	QDialog dlg(this);
	dlg.setWindowTitle(QStringLiteral("Cost and cooldown"));
	dlg.setModal(true);
	dlg.setMinimumWidth(440);
	auto *v = new QVBoxLayout(&dlg);
	v->setContentsMargins(22, 20, 22, 16);
	v->setSpacing(14);
	v->addWidget(label(r->title, "SectionTitle", &dlg));
	const QString nowCooldown = r->cooldownOn && r->cooldownSec > 0 ? seconds(r->cooldownSec) : QStringLiteral("none");
	auto *now = label(QStringLiteral("Now: %1 points, cooldown %2").arg(QLocale().toString(r->cost), nowCooldown),
			  "Muted", &dlg);
	v->addWidget(now);
	auto *form = new QFormLayout;
	form->setHorizontalSpacing(12);
	form->setVerticalSpacing(10);
	auto *cost = new QSpinBox(&dlg);
	cost->setRange(1, 10000000);
	cost->setValue(r->cost);
	cost->setGroupSeparatorShown(true);
	cost->setSuffix(QStringLiteral(" points"));
	auto *cooldown = new QSpinBox(&dlg);
	cooldown->setRange(0, 604800);
	cooldown->setValue(r->cooldownOn ? r->cooldownSec : 0);
	cooldown->setSuffix(QStringLiteral(" s"));
	cooldown->setSpecialValueText(QStringLiteral("None"));
	form->addRow(label(QStringLiteral("Cost"), "Muted", &dlg), cost);
	form->addRow(label(QStringLiteral("Cooldown"), "Muted", &dlg), cooldown);
	v->addLayout(form);
	auto *after = label(QString(), "Hint", &dlg);
	v->addWidget(after);
	auto *buttons = new QDialogButtonBox(&dlg);
	buttons->addButton(QStringLiteral("Cancel"), QDialogButtonBox::RejectRole);
	QPushButton *ok = buttons->addButton(QStringLiteral("Change on Twitch"), QDialogButtonBox::AcceptRole);
	ok->setProperty("variant", QStringLiteral("primary"));
	repolish(ok);
	auto update = [&]() {
		const bool same = cost->value() == r->cost && cooldown->value() == (r->cooldownOn ? r->cooldownSec : 0);
		ok->setEnabled(!same);
		after->setText(same ? QStringLiteral("No change yet.")
				    : QStringLiteral("After: %1 points, cooldown %2")
					      .arg(QLocale().toString(cost->value()),
						   cooldown->value() > 0 ? seconds(cooldown->value()) : QStringLiteral("none")));
	};
	connect(cost, &QSpinBox::valueChanged, &dlg, update);
	connect(cooldown, &QSpinBox::valueChanged, &dlg, update);
	update();
	connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	v->addWidget(buttons);
	applyDarkTitleBar(&dlg);
	if (dlg.exec() != QDialog::Accepted)
		return;
	QString why;
	if (!m_rewards->setCostAndCooldown(r->id, cost->value(), cooldown->value(), &why, {}))
		showError(this, QStringLiteral("Reward not changed"), why);
	else
		setPointsStatus(QStringLiteral("Sending to Twitch…"), QStringLiteral("accent"));
}

void AutomationPage::resolveSelected(bool fulfill)
{
	const auto d = m_rewards->redemption(selectedRedemption());
	if (!d)
		return;
	const QString text =
		fulfill ? QStringLiteral("\"%1\" from %2 (%3 points)\nNow: waiting in Twitch's queue\nAfter: fulfilled — "
					 "the points stay spent")
				  .arg(d->rewardTitle, d->user, QLocale().toString(d->cost))
			: QStringLiteral("\"%1\" from %2 (%3 points)\nNow: waiting in Twitch's queue\nAfter: refunded — "
					 "Twitch gives %2 the %3 points back")
				  .arg(d->rewardTitle, d->user, QLocale().toString(d->cost));
	if (!confirm(this, fulfill ? QStringLiteral("Mark fulfilled") : QStringLiteral("Refund redemption"), text,
		     fulfill ? QStringLiteral("Mark fulfilled") : QStringLiteral("Refund"), !fulfill))
		return;
	QString why;
	if (!m_rewards->resolve(d->id, fulfill, &why, {}))
		showError(this, QStringLiteral("Redemption not changed"), why);
}

void AutomationPage::openOnTwitch(bool queue)
{
	const QString login = m_broker ? m_broker->identity().login : QString();
	// Twitch logins are [a-z0-9_]; anything else is not put in a URL.
	static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9_]{1,25}$"));
	if (!valid.match(login).hasMatch())
		return;
	const QString url = queue ? QStringLiteral("https://www.twitch.tv/popout/%1/reward-queue").arg(login.toLower())
				  : QStringLiteral("https://dashboard.twitch.tv/u/%1/viewer-rewards/channel-points/rewards")
					    .arg(login.toLower());
	QDesktopServices::openUrl(QUrl(url));
}

} // namespace spindle::ui
