// SPDX-License-Identifier: GPL-2.0-or-later
//
// Editor for one automation rule: trigger, conditions and ordered actions,
// each picked from lists (scenes, sources, rewards, alerts) so a rule only
// ever names things that exist. In command mode it shows the short form of a
// chat command (name, reply, who may use it, cooldowns).
#pragma once

#include "automation/Automation.hpp"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QToolButton;

namespace spindle::automation {
class AutomationEngine;
class RewardsService;
} // namespace spindle::automation

namespace spindle::ui {

class RuleDialog final : public QDialog {
	Q_OBJECT

public:
	RuleDialog(automation::AutomationEngine *engine, automation::RewardsService *rewards, automation::Rule rule,
		   bool commandMode, QWidget *parent = nullptr);
	automation::Rule rule() const { return m_rule; }

private:
	void buildTrigger(QFormLayout *form);
	void buildConditions(QFormLayout *form);
	QWidget *buildActions();
	void loadTrigger();
	void triggerEdited();
	void conditionsEdited();
	void refreshActionList();
	void selectAction(int index);
	void actionEdited();
	void addAction(const QString &type);
	void moveAction(int delta);
	void removeAction();
	void fillScenes(QComboBox *box, const QString &current, bool anyEntry);
	void fillSources(const QString &sceneUuid, qint64 current);
	void validate();
	void accept() override;

	automation::AutomationEngine *m_engine;
	automation::RewardsService *m_rewards;
	automation::Rule m_rule;
	bool m_command;
	bool m_loading = false;
	int m_actionIndex = -1;

	QLineEdit *m_name = nullptr;
	QCheckBox *m_enabled = nullptr;
	QComboBox *m_trigger = nullptr;
	QComboBox *m_reward = nullptr;
	QLabel *m_rewardLabel = nullptr;
	QLineEdit *m_commandName = nullptr;
	QLabel *m_commandLabel = nullptr;
	QSpinBox *m_minAmount = nullptr;
	QLabel *m_minAmountLabel = nullptr;
	QComboBox *m_role = nullptr;
	QLabel *m_roleLabel = nullptr;
	QComboBox *m_scene = nullptr;
	QSpinBox *m_cooldown = nullptr;
	QSpinBox *m_userCooldown = nullptr;

	// Command mode: the single reply.
	QLineEdit *m_reply = nullptr;
	QLabel *m_replyPreview = nullptr;

	QListWidget *m_actions = nullptr;
	QToolButton *m_addAction = nullptr;
	QPushButton *m_up = nullptr;
	QPushButton *m_down = nullptr;
	QPushButton *m_remove = nullptr;
	QStackedWidget *m_editors = nullptr;
	QLabel *m_noAction = nullptr;
	QComboBox *m_alertKind = nullptr;
	QComboBox *m_sceneTarget = nullptr;
	QComboBox *m_sourceScene = nullptr;
	QComboBox *m_source = nullptr;
	QComboBox *m_visibility = nullptr;
	QSpinBox *m_showFor = nullptr;
	QDoubleSpinBox *m_wait = nullptr;
	QLineEdit *m_actionReply = nullptr;
	QLabel *m_actionReplyPreview = nullptr;
	QComboBox *m_redemptionStatus = nullptr;
	QLabel *m_redemptionNote = nullptr;

	QLabel *m_problems = nullptr;
	QPushButton *m_save = nullptr;
};

} // namespace spindle::ui
