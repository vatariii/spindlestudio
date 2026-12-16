// SPDX-License-Identifier: GPL-2.0-or-later
//
// Automation workspace: the mode switch (Off, Dry run, Armed), rules, chat
// commands, channel points (reward list and redemption inbox) and the audit
// log of everything automation did or would have done.
#pragma once

#include "automation/AutomationEngine.hpp"

#include <QFrame>

class QButtonGroup;
class QComboBox;
class QLabel;
class QPushButton;
class QStackedWidget;
class QTabWidget;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace spindle::automation {
class RewardsService;
}
namespace spindle::twitch {
class TwitchBroker;
}

namespace spindle::ui {

class RuleFlow;

class AutomationPage final : public QFrame {
	Q_OBJECT

public:
	AutomationPage(automation::AutomationEngine *engine, automation::RewardsService *rewards,
		       twitch::TwitchBroker *broker, QWidget *parent = nullptr);

	// "rules", "commands", "points" or "log".
	void showTab(const QString &key);
	// Rules as a Flow (cards, the default) or a List (table and dialog).
	// Leaving the Flow with unsaved changes asks first; false when the owner
	// kept editing.
	bool setRulesView(bool flow);
	bool rulesFlowView() const { return m_flowMode; }
	RuleFlow *ruleFlow() const { return m_flow; }

signals:
	void openConnectionsRequested();

protected:
	void showEvent(QShowEvent *event) override;

private:
	QWidget *buildRulesTab();
	QWidget *buildCommandsTab();
	QWidget *buildPointsTab();
	QWidget *buildLogTab();

	void refreshHeader();
	void refreshRules();
	void refreshCommands();
	void refreshRewards();
	void refreshInbox();
	void refreshLog();
	void updateRuleButtons();
	void updatePointButtons();

	void chooseMode(automation::Mode mode);
	void editRule(const QString &id, bool command);
	void testRule(const QString &id);
	void deleteRule(const QString &id);
	void ruleToggled(QTreeWidgetItem *item, int column);
	QString selectedRule(QTreeWidget *tree) const;
	QString currentRule() const; // the rule the Rules tab's buttons act on
	QString ruleStatus(const automation::Rule &rule, QString *tone, QString *tooltip) const;

	QString selectedReward() const;
	QString selectedRedemption() const;
	void createReward();
	void toggleReward(bool pauseInstead);
	void editCostAndCooldown();
	void resolveSelected(bool fulfill);
	void openOnTwitch(bool queue);
	void setPointsStatus(const QString &text, const QString &tone);

	automation::AutomationEngine *m_engine;
	automation::RewardsService *m_rewards;
	twitch::TwitchBroker *m_broker;
	bool m_filling = false;
	bool m_pointsRead = false;

	// header
	QLabel *m_modeChip = nullptr;
	QLabel *m_fixtureChip = nullptr;
	QButtonGroup *m_modeGroup = nullptr;
	QPushButton *m_off = nullptr;
	QPushButton *m_dry = nullptr;
	QPushButton *m_armed = nullptr;
	QLabel *m_modeText = nullptr;
	QLabel *m_queueText = nullptr;
	QPushButton *m_cancel = nullptr;
	QTabWidget *m_tabs = nullptr;

	// rules
	QStackedWidget *m_rulesStack = nullptr;
	QTreeWidget *m_rulesTree = nullptr;
	QToolButton *m_starterButton = nullptr;
	QPushButton *m_editRule = nullptr;
	QPushButton *m_testRule = nullptr;
	QPushButton *m_deleteRule = nullptr;
	QLabel *m_rulesNote = nullptr;
	RuleFlow *m_flow = nullptr;
	QPushButton *m_listView = nullptr;
	QPushButton *m_flowView = nullptr;
	bool m_flowMode = true;

	// commands
	QStackedWidget *m_commandsStack = nullptr;
	QTreeWidget *m_commandsTree = nullptr;
	QLabel *m_botText = nullptr;
	QPushButton *m_botConnect = nullptr;
	QPushButton *m_editCommand = nullptr;
	QPushButton *m_testCommand = nullptr;
	QPushButton *m_deleteCommand = nullptr;

	// channel points
	QLabel *m_pointsText = nullptr;
	QPushButton *m_pointsConnect = nullptr;
	QPushButton *m_refreshRewards = nullptr;
	QPushButton *m_createReward = nullptr;
	QPushButton *m_toggleReward = nullptr;
	QPushButton *m_pauseReward = nullptr;
	QPushButton *m_costReward = nullptr;
	QPushButton *m_manageOnTwitch = nullptr;
	QStackedWidget *m_rewardsStack = nullptr;
	QLabel *m_rewardsEmpty = nullptr;
	QTreeWidget *m_rewardsTree = nullptr;
	QLabel *m_pointsStatus = nullptr;
	QStackedWidget *m_inboxStack = nullptr;
	QTreeWidget *m_inboxTree = nullptr;
	QPushButton *m_fulfill = nullptr;
	QPushButton *m_refund = nullptr;
	QPushButton *m_openQueue = nullptr;
	QPushButton *m_clearInbox = nullptr;

	// log
	QComboBox *m_logFilter = nullptr;
	QStackedWidget *m_logStack = nullptr;
	QTreeWidget *m_logTree = nullptr;
	QLabel *m_logCount = nullptr;
	QPushButton *m_clearLog = nullptr;
};

} // namespace spindle::ui
