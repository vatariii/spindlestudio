// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/automation/RuleDialog.hpp"

#include "alerts/AlertEngine.hpp"
#include "app/Studio.hpp"
#include "automation/AutomationEngine.hpp"
#include "automation/Rewards.hpp"
#include "ui/Widgets.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>

namespace spindle::ui {

using namespace automation;

namespace {

QLabel *formLabel(const QString &text, QWidget *parent)
{
	auto *l = label(text, "Muted", parent);
	l->setMinimumWidth(110);
	return l;
}

void compact(QWidget *w, int width = 120)
{
	w->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
	w->setMinimumWidth(width);
}

int indexOfData(QComboBox *box, const QVariant &data)
{
	for (int i = 0; i < box->count(); ++i)
		if (box->itemData(i) == data)
			return i;
	return -1;
}

Studio *studio()
{
	alerts::AlertEngine *a = alerts::AlertEngine::instance();
	return a ? a->studio() : nullptr;
}

TemplateValues sampleValues(const Rule &r)
{
	TemplateValues v;
	v.user = QStringLiteral("Test_Viewer");
	v.amount = std::max(r.when.minAmount, 12);
	v.reward = r.trigger.rewardTitle.isEmpty() ? QStringLiteral("Hydrate") : r.trigger.rewardTitle;
	v.command = r.trigger.command.isEmpty() ? QStringLiteral("hello") : r.trigger.command;
	return v;
}

} // namespace

RuleDialog::RuleDialog(AutomationEngine *engine, RewardsService *rewards, Rule rule, bool commandMode, QWidget *parent)
	: QDialog(parent),
	  m_engine(engine),
	  m_rewards(rewards),
	  m_rule(std::move(rule)),
	  m_command(commandMode)
{
	if (m_command) {
		m_rule.trigger.kind = QStringLiteral("command");
		if (m_rule.actions.isEmpty()) {
			Action a;
			a.type = kActReply;
			m_rule.actions << a;
		}
	}
	const bool isNew = m_rule.id.isEmpty();
	setWindowTitle(m_command ? (isNew ? QStringLiteral("New chat command") : QStringLiteral("Chat command"))
				 : (isNew ? QStringLiteral("New rule") : QStringLiteral("Automation rule")));
	setModal(true);
	setMinimumWidth(m_command ? 560 : 760);
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(22, 20, 22, 16);
	lay->setSpacing(14);
	lay->addWidget(label(windowTitle(), "SectionTitle", this));

	auto *form = new QFormLayout;
	form->setHorizontalSpacing(12);
	form->setVerticalSpacing(10);
	form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);

	if (!m_command) {
		m_name = new QLineEdit(m_rule.name, this);
		m_name->setMaxLength(80);
		m_name->setPlaceholderText(QStringLiteral("What the rule does, in a few words"));
		m_name->setAccessibleName(QStringLiteral("Rule name"));
		connect(m_name, &QLineEdit::textEdited, this, [this](const QString &t) {
			m_rule.name = t;
			validate();
		});
		form->addRow(formLabel(QStringLiteral("Name"), this), m_name);
	}
	buildTrigger(form);
	buildConditions(form);
	if (m_command) {
		m_reply = new QLineEdit(m_rule.actions.first().text, this);
		m_reply->setMaxLength(kMaxTemplateChars);
		m_reply->setPlaceholderText(QStringLiteral("Hi {user}, welcome in!"));
		m_reply->setAccessibleName(QStringLiteral("Bot reply"));
		form->addRow(formLabel(QStringLiteral("Bot replies"), this), m_reply);
		m_replyPreview = label(QString(), "Hint", this);
		m_replyPreview->setTextFormat(Qt::PlainText);
		m_replyPreview->setWordWrap(true);
		form->addRow(new QLabel(this), m_replyPreview);
		connect(m_reply, &QLineEdit::textEdited, this, [this](const QString &t) {
			m_rule.actions.first().text = t;
			validate();
		});
	}
	m_enabled = new QCheckBox(QStringLiteral("Enabled"), this);
	m_enabled->setChecked(m_rule.enabled);
	m_enabled->setToolTip(QStringLiteral("Enabled rules run when automation is armed, and are traced in dry run."));
	connect(m_enabled, &QCheckBox::toggled, this, [this](bool on) { m_rule.enabled = on; });
	form->addRow(new QLabel(this), m_enabled);
	lay->addLayout(form);

	if (!m_command)
		lay->addWidget(buildActions(), 1);

	m_problems = label(QString(), "Hint", this);
	m_problems->setTextFormat(Qt::PlainText);
	m_problems->setWordWrap(true);
	lay->addWidget(m_problems);

	auto *buttons = new QDialogButtonBox(this);
	buttons->addButton(QStringLiteral("Cancel"), QDialogButtonBox::RejectRole);
	m_save = buttons->addButton(QStringLiteral("Save"), QDialogButtonBox::AcceptRole);
	m_save->setProperty("variant", QStringLiteral("primary"));
	m_save->setDefault(true);
	repolish(m_save);
	connect(buttons, &QDialogButtonBox::accepted, this, &RuleDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
	lay->addWidget(buttons);

	loadTrigger();
	if (!m_command) {
		refreshActionList();
		selectAction(m_rule.actions.isEmpty() ? -1 : 0);
	}
	validate();
	applyDarkTitleBar(this);
}

// --- trigger and conditions ----------------------------------------------------------------------

void RuleDialog::buildTrigger(QFormLayout *form)
{
	if (!m_command) {
		m_trigger = new QComboBox(this);
		for (const QString &k : triggerKeys())
			m_trigger->addItem(triggerLabel(k), k);
		m_trigger->setAccessibleName(QStringLiteral("When"));
		connect(m_trigger, &QComboBox::currentIndexChanged, this, [this]() { triggerEdited(); });
		form->addRow(formLabel(QStringLiteral("When"), this), m_trigger);

		m_reward = new QComboBox(this);
		m_reward->setAccessibleName(QStringLiteral("Reward"));
		connect(m_reward, &QComboBox::currentIndexChanged, this, [this]() { triggerEdited(); });
		m_rewardLabel = formLabel(QStringLiteral("Reward"), this);
		form->addRow(m_rewardLabel, m_reward);
	}
	m_commandName = new QLineEdit(m_rule.trigger.command.isEmpty() ? QString() : QLatin1Char('!') + m_rule.trigger.command,
				      this);
	m_commandName->setPlaceholderText(QStringLiteral("!lurk"));
	m_commandName->setMaxLength(26);
	m_commandName->setAccessibleName(QStringLiteral("Command"));
	compact(m_commandName, 180);
	connect(m_commandName, &QLineEdit::textEdited, this, [this]() { triggerEdited(); });
	m_commandLabel = formLabel(QStringLiteral("Command"), this);
	form->addRow(m_commandLabel, m_commandName);
}

void RuleDialog::buildConditions(QFormLayout *form)
{
	m_minAmount = new QSpinBox(this);
	m_minAmount->setRange(0, 1000000);
	m_minAmount->setSpecialValueText(QStringLiteral("Any amount"));
	m_minAmount->setValue(m_rule.when.minAmount);
	m_minAmount->setAccessibleName(QStringLiteral("At least"));
	compact(m_minAmount, 160);
	connect(m_minAmount, &QSpinBox::valueChanged, this, [this]() { conditionsEdited(); });
	m_minAmountLabel = formLabel(QStringLiteral("At least"), this);
	form->addRow(m_minAmountLabel, m_minAmount);

	m_role = new QComboBox(this);
	m_role->addItem(QStringLiteral("Everyone"), QStringLiteral("viewer"));
	m_role->addItem(QStringLiteral("Subscribers and up"), QStringLiteral("subscriber"));
	m_role->addItem(QStringLiteral("VIPs and up"), QStringLiteral("vip"));
	m_role->addItem(QStringLiteral("Moderators and you"), QStringLiteral("moderator"));
	m_role->addItem(QStringLiteral("Only you"), QStringLiteral("broadcaster"));
	m_role->setCurrentIndex(std::max(0, indexOfData(m_role, m_rule.when.minRole)));
	m_role->setToolTip(QStringLiteral("Roles come from Twitch's own badges on the message, never from what a viewer "
					  "types."));
	m_role->setAccessibleName(QStringLiteral("Who can use it"));
	compact(m_role, 200);
	connect(m_role, &QComboBox::currentIndexChanged, this, [this]() { conditionsEdited(); });
	m_roleLabel = formLabel(QStringLiteral("Who can use it"), this);
	form->addRow(m_roleLabel, m_role);

	if (!m_command) {
		m_scene = new QComboBox(this);
		m_scene->setAccessibleName(QStringLiteral("Only while this scene is on program"));
		fillScenes(m_scene, m_rule.when.sceneUuid, true);
		connect(m_scene, &QComboBox::currentIndexChanged, this, [this]() { conditionsEdited(); });
		form->addRow(formLabel(QStringLiteral("Only on scene"), this), m_scene);
	}

	auto *cooldowns = new QHBoxLayout;
	cooldowns->setSpacing(8);
	m_cooldown = new QSpinBox(this);
	m_cooldown->setRange(0, 86400);
	m_cooldown->setSuffix(QStringLiteral(" s"));
	m_cooldown->setSpecialValueText(QStringLiteral("None"));
	m_cooldown->setValue(m_rule.when.cooldownSec);
	m_cooldown->setAccessibleName(QStringLiteral("Cooldown for everyone"));
	compact(m_cooldown, 110);
	m_userCooldown = new QSpinBox(this);
	m_userCooldown->setRange(0, 86400);
	m_userCooldown->setSuffix(QStringLiteral(" s"));
	m_userCooldown->setSpecialValueText(QStringLiteral("None"));
	m_userCooldown->setValue(m_rule.when.userCooldownSec);
	m_userCooldown->setAccessibleName(QStringLiteral("Cooldown per viewer"));
	compact(m_userCooldown, 110);
	cooldowns->addWidget(m_cooldown);
	cooldowns->addWidget(label(QStringLiteral("for everyone,"), "Muted", this));
	cooldowns->addWidget(m_userCooldown);
	cooldowns->addWidget(label(QStringLiteral("per viewer"), "Muted", this));
	cooldowns->addStretch(1);
	connect(m_cooldown, &QSpinBox::valueChanged, this, [this]() { conditionsEdited(); });
	connect(m_userCooldown, &QSpinBox::valueChanged, this, [this]() { conditionsEdited(); });
	form->addRow(formLabel(QStringLiteral("Cooldown"), this), cooldowns);
}

void RuleDialog::loadTrigger()
{
	m_loading = true;
	if (m_trigger)
		m_trigger->setCurrentIndex(std::max(0, indexOfData(m_trigger, m_rule.trigger.kind)));
	if (m_reward) {
		m_reward->clear();
		m_reward->addItem(QStringLiteral("Any reward"), QString());
		bool found = m_rule.trigger.rewardId.isEmpty();
		if (m_rewards)
			for (const Reward &r : m_rewards->rewards()) {
				m_reward->addItem(QStringLiteral("%1 · %2 points%3")
							  .arg(r.title)
							  .arg(r.cost)
							  .arg(r.manageable ? QStringLiteral(" · Studio's") : QString()),
						  r.id);
				found = found || r.id == m_rule.trigger.rewardId;
			}
		if (!found)
			m_reward->addItem(QStringLiteral("%1 (not in the current list)").arg(m_rule.trigger.rewardTitle),
					  m_rule.trigger.rewardId);
		m_reward->setCurrentIndex(std::max(0, indexOfData(m_reward, m_rule.trigger.rewardId)));
		if (m_rewards && !m_rewards->known())
			m_reward->setToolTip(m_rewards->readBlocker().isEmpty() ? QStringLiteral("Refresh Channel points to list "
												  "your rewards.")
										: m_rewards->readBlocker());
	}
	m_loading = false;
	triggerEdited();
}

void RuleDialog::triggerEdited()
{
	if (m_loading)
		return;
	if (m_trigger)
		m_rule.trigger.kind = m_trigger->currentData().toString();
	const QString k = m_rule.trigger.kind;
	const bool isCommand = k == QLatin1String("command");
	const bool isReward = k == QLatin1String("redemption");
	if (m_reward) {
		m_reward->setVisible(isReward);
		m_rewardLabel->setVisible(isReward);
		if (isReward) {
			m_rule.trigger.rewardId = m_reward->currentData().toString();
			const auto r = m_rewards ? m_rewards->reward(m_rule.trigger.rewardId) : std::nullopt;
			if (r)
				m_rule.trigger.rewardTitle = r->title;
			else if (m_rule.trigger.rewardId.isEmpty())
				m_rule.trigger.rewardTitle.clear();
		}
	}
	m_commandName->setVisible(isCommand);
	m_commandLabel->setVisible(isCommand);
	if (isCommand)
		m_rule.trigger.command = normaliseCommand(m_commandName->text());
	m_roleLabel->setVisible(isCommand);
	m_role->setVisible(isCommand);
	const bool amount = triggerHasAmount(k);
	m_minAmount->setVisible(amount);
	m_minAmountLabel->setVisible(amount);
	if (amount)
		m_minAmount->setSuffix(QLatin1Char(' ') + amountLabel(k));
	// Conditions that do not apply to this trigger are not kept.
	m_rule.when.minAmount = amount ? m_minAmount->value() : 0;
	m_rule.when.minRole = isCommand ? m_role->currentData().toString() : QStringLiteral("viewer");
	if (m_command && m_name == nullptr)
		m_rule.name = m_rule.trigger.command.isEmpty() ? QString() : QLatin1Char('!') + m_rule.trigger.command;
	validate();
}

void RuleDialog::conditionsEdited()
{
	if (m_loading)
		return;
	m_rule.when.minAmount = triggerHasAmount(m_rule.trigger.kind) ? m_minAmount->value() : 0;
	m_rule.when.minRole = m_rule.isCommand() ? m_role->currentData().toString() : QStringLiteral("viewer");
	if (m_scene) {
		m_rule.when.sceneUuid = m_scene->currentData().toString();
		m_rule.when.sceneName = m_rule.when.sceneUuid.isEmpty() ? QString() : m_scene->currentText();
	}
	m_rule.when.cooldownSec = m_cooldown->value();
	m_rule.when.userCooldownSec = m_userCooldown->value();
	validate();
}

// --- actions -------------------------------------------------------------------------------------

QWidget *RuleDialog::buildActions()
{
	auto *box = new QFrame(this);
	box->setObjectName(QStringLiteral("Panel"));
	auto *v = new QVBoxLayout(box);
	v->setContentsMargins(14, 12, 14, 12);
	v->setSpacing(10);
	auto *head = new QHBoxLayout;
	head->addWidget(label(QStringLiteral("Then, in order"), "PanelTitle", box));
	head->addStretch(1);
	m_addAction = new QToolButton(box);
	m_addAction->setText(QStringLiteral("Add action"));
	m_addAction->setProperty("menuButton", true);
	m_addAction->setPopupMode(QToolButton::InstantPopup);
	auto *menu = new QMenu(m_addAction);
	for (const QString &k : actionKeys())
		menu->addAction(actionLabel(k), this, [this, k]() { addAction(k); });
	m_addAction->setMenu(menu);
	head->addWidget(m_addAction);
	v->addLayout(head);

	auto *body = new QHBoxLayout;
	body->setSpacing(14);
	auto *left = new QVBoxLayout;
	left->setSpacing(6);
	m_actions = new QListWidget(box);
	m_actions->setAccessibleName(QStringLiteral("Actions"));
	m_actions->setMinimumWidth(300);
	m_actions->setMinimumHeight(150);
	connect(m_actions, &QListWidget::currentRowChanged, this, [this](int row) {
		if (!m_loading)
			selectAction(row);
	});
	left->addWidget(m_actions, 1);
	auto *order = new QHBoxLayout;
	order->setSpacing(6);
	m_up = button(QStringLiteral("Move up"), QStringLiteral("ghost"), box);
	m_down = button(QStringLiteral("Move down"), QStringLiteral("ghost"), box);
	m_remove = button(QStringLiteral("Remove"), QStringLiteral("ghost"), box);
	connect(m_up, &QPushButton::clicked, this, [this]() { moveAction(-1); });
	connect(m_down, &QPushButton::clicked, this, [this]() { moveAction(1); });
	connect(m_remove, &QPushButton::clicked, this, &RuleDialog::removeAction);
	order->addWidget(m_up);
	order->addWidget(m_down);
	order->addStretch(1);
	order->addWidget(m_remove);
	left->addLayout(order);
	body->addLayout(left, 1);

	m_editors = new QStackedWidget(box);
	m_editors->setObjectName(QStringLiteral("RuleActionEditor"));
	m_editors->setStyleSheet(QStringLiteral("QStackedWidget#RuleActionEditor, QStackedWidget#RuleActionEditor > QWidget "
						"{ background: transparent; }"));
	m_editors->setMinimumWidth(320);
	auto page = [this](QFormLayout **form) {
		auto *w = new QWidget(m_editors);
		auto *f = new QFormLayout(w);
		f->setContentsMargins(0, 0, 0, 0);
		f->setHorizontalSpacing(10);
		f->setVerticalSpacing(10);
		f->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
		*form = f;
		m_editors->addWidget(w);
		return w;
	};
	QFormLayout *f = nullptr;
	// 0: nothing selected
	m_noAction = label(QStringLiteral("Add an action, or select one to change it."), "Hint", m_editors);
	m_noAction->setAlignment(Qt::AlignCenter);
	m_editors->addWidget(m_noAction);
	// 1: alert
	page(&f);
	m_alertKind = new QComboBox(m_editors);
	for (const QString &k : alerts::alertKindKeys())
		m_alertKind->addItem(alerts::alertKindLabel(k), k);
	f->addRow(formLabel(QStringLiteral("Alert"), m_editors), m_alertKind);
	f->addRow(new QLabel(m_editors), label(QStringLiteral("Plays the clip mapped on the Alerts page, with the "
							     "viewer's name, after any alert already playing."),
						       "Hint", m_editors));
	connect(m_alertKind, &QComboBox::currentIndexChanged, this, [this]() { actionEdited(); });
	// 2: scene
	page(&f);
	m_sceneTarget = new QComboBox(m_editors);
	f->addRow(formLabel(QStringLiteral("Scene"), m_editors), m_sceneTarget);
	connect(m_sceneTarget, &QComboBox::currentIndexChanged, this, [this]() { actionEdited(); });
	// 3: source
	page(&f);
	m_sourceScene = new QComboBox(m_editors);
	m_source = new QComboBox(m_editors);
	m_visibility = new QComboBox(m_editors);
	m_visibility->addItem(QStringLiteral("Show it"), true);
	m_visibility->addItem(QStringLiteral("Hide it"), false);
	m_showFor = new QSpinBox(m_editors);
	m_showFor->setRange(0, kMaxShowMs / 1000);
	m_showFor->setSuffix(QStringLiteral(" s"));
	m_showFor->setSpecialValueText(QStringLiteral("Leave it so"));
	compact(m_showFor, 140);
	f->addRow(formLabel(QStringLiteral("In scene"), m_editors), m_sourceScene);
	f->addRow(formLabel(QStringLiteral("Source"), m_editors), m_source);
	f->addRow(formLabel(QStringLiteral("Do"), m_editors), m_visibility);
	f->addRow(formLabel(QStringLiteral("Put back after"), m_editors), m_showFor);
	connect(m_sourceScene, &QComboBox::currentIndexChanged, this, [this]() {
		if (m_loading)
			return;
		fillSources(m_sourceScene->currentData().toString(), 0);
		actionEdited();
	});
	connect(m_source, &QComboBox::currentIndexChanged, this, [this]() { actionEdited(); });
	connect(m_visibility, &QComboBox::currentIndexChanged, this, [this]() { actionEdited(); });
	connect(m_showFor, &QSpinBox::valueChanged, this, [this]() { actionEdited(); });
	// 4: wait
	page(&f);
	m_wait = new QDoubleSpinBox(m_editors);
	m_wait->setRange(0.1, kMaxWaitMs / 1000.0);
	m_wait->setDecimals(1);
	m_wait->setSingleStep(0.5);
	m_wait->setSuffix(QStringLiteral(" s"));
	compact(m_wait, 120);
	f->addRow(formLabel(QStringLiteral("Wait"), m_editors), m_wait);
	connect(m_wait, &QDoubleSpinBox::valueChanged, this, [this]() { actionEdited(); });
	// 5: reply
	page(&f);
	m_actionReply = new QLineEdit(m_editors);
	m_actionReply->setMaxLength(kMaxTemplateChars);
	m_actionReply->setPlaceholderText(QStringLiteral("Thanks {user}!"));
	f->addRow(formLabel(QStringLiteral("Bot says"), m_editors), m_actionReply);
	m_actionReplyPreview = label(QString(), "Hint", m_editors);
	m_actionReplyPreview->setTextFormat(Qt::PlainText);
	m_actionReplyPreview->setWordWrap(true);
	f->addRow(new QLabel(m_editors), m_actionReplyPreview);
	connect(m_actionReply, &QLineEdit::textEdited, this, [this]() { actionEdited(); });
	// 6: redemption
	page(&f);
	m_redemptionStatus = new QComboBox(m_editors);
	m_redemptionStatus->addItem(QStringLiteral("Mark it fulfilled"), QStringLiteral("fulfill"));
	m_redemptionStatus->addItem(QStringLiteral("Refund the points"), QStringLiteral("cancel"));
	f->addRow(formLabel(QStringLiteral("Redemption"), m_editors), m_redemptionStatus);
	m_redemptionNote = label(QStringLiteral("Runs only after every action before it worked. If one failed, the "
						"redemption stays in Twitch's queue for you."),
				 "Hint", m_editors);
	m_redemptionNote->setWordWrap(true);
	f->addRow(new QLabel(m_editors), m_redemptionNote);
	connect(m_redemptionStatus, &QComboBox::currentIndexChanged, this, [this]() { actionEdited(); });

	body->addWidget(m_editors, 1);
	v->addLayout(body, 1);
	return box;
}

void RuleDialog::fillScenes(QComboBox *box, const QString &current, bool anyEntry)
{
	const QSignalBlocker block(box);
	box->clear();
	if (anyEntry)
		box->addItem(QStringLiteral("Any scene"), QString());
	Studio *s = studio();
	if (s && s->engine())
		for (const engine::SceneInfo &sc : s->engine()->scenes())
			box->addItem(sc.name, sc.uuid);
	if (!current.isEmpty() && indexOfData(box, current) < 0)
		box->addItem(QStringLiteral("(missing scene)"), current);
	box->setCurrentIndex(std::max(0, indexOfData(box, current)));
}

void RuleDialog::fillSources(const QString &sceneUuid, qint64 current)
{
	const QSignalBlocker block(m_source);
	m_source->clear();
	Studio *s = studio();
	if (s && s->engine() && !sceneUuid.isEmpty())
		for (const engine::SceneItemInfo &it : s->engine()->sceneItems(sceneUuid))
			m_source->addItem(it.name, QVariant::fromValue<qlonglong>(it.id));
	if (current != 0 && indexOfData(m_source, QVariant::fromValue<qlonglong>(current)) < 0)
		m_source->addItem(QStringLiteral("(missing source)"), QVariant::fromValue<qlonglong>(current));
	m_source->setCurrentIndex(std::max(0, indexOfData(m_source, QVariant::fromValue<qlonglong>(current))));
}

void RuleDialog::refreshActionList()
{
	m_loading = true;
	const int row = m_actions->currentRow();
	m_actions->clear();
	for (int i = 0; i < m_rule.actions.size(); ++i)
		m_actions->addItem(QStringLiteral("%1.  %2").arg(i + 1).arg(describeAction(m_rule.actions[i])));
	m_actions->setCurrentRow(std::min(row, int(m_rule.actions.size()) - 1));
	m_loading = false;
	m_addAction->setEnabled(m_rule.actions.size() < kMaxActions);
}

void RuleDialog::selectAction(int index)
{
	m_actionIndex = index;
	const bool has = index >= 0 && index < m_rule.actions.size();
	m_up->setEnabled(has && index > 0);
	m_down->setEnabled(has && index + 1 < m_rule.actions.size());
	m_remove->setEnabled(has);
	if (!has) {
		m_editors->setCurrentIndex(0);
		return;
	}
	m_loading = true;
	const Action &a = m_rule.actions[index];
	if (a.type == kActAlert) {
		m_alertKind->setCurrentIndex(std::max(0, indexOfData(m_alertKind, a.alertKind)));
		m_editors->setCurrentIndex(1);
	} else if (a.type == kActScene) {
		fillScenes(m_sceneTarget, a.sceneUuid, false);
		m_editors->setCurrentIndex(2);
	} else if (a.type == kActSource) {
		fillScenes(m_sourceScene, a.sceneUuid, false);
		fillSources(m_sourceScene->currentData().toString(), a.itemId);
		m_visibility->setCurrentIndex(a.visible ? 0 : 1);
		m_showFor->setValue(a.durationMs / 1000);
		m_editors->setCurrentIndex(3);
	} else if (a.type == kActWait) {
		m_wait->setValue(std::max(100, a.durationMs) / 1000.0);
		m_editors->setCurrentIndex(4);
	} else if (a.type == kActReply) {
		m_actionReply->setText(a.text);
		m_editors->setCurrentIndex(5);
	} else if (a.type == kActRedemption) {
		m_redemptionStatus->setCurrentIndex(a.status == QLatin1String("cancel") ? 1 : 0);
		m_editors->setCurrentIndex(6);
	}
	m_loading = false;
	actionEdited(); // the pickers may have resolved defaults (first scene, first source)
}

void RuleDialog::actionEdited()
{
	if (m_loading || m_actionIndex < 0 || m_actionIndex >= m_rule.actions.size())
		return;
	Action &a = m_rule.actions[m_actionIndex];
	if (a.type == kActAlert) {
		a.alertKind = m_alertKind->currentData().toString();
	} else if (a.type == kActScene) {
		a.sceneUuid = m_sceneTarget->currentData().toString();
		a.sceneName = m_sceneTarget->currentText();
	} else if (a.type == kActSource) {
		a.sceneUuid = m_sourceScene->currentData().toString();
		a.sceneName = m_sourceScene->currentText();
		a.itemId = m_source->currentData().toLongLong();
		a.itemName = m_source->currentText();
		a.visible = m_visibility->currentData().toBool();
		a.durationMs = m_showFor->value() * 1000;
	} else if (a.type == kActWait) {
		a.durationMs = int(m_wait->value() * 1000);
	} else if (a.type == kActReply) {
		a.text = m_actionReply->text();
	} else if (a.type == kActRedemption) {
		a.status = m_redemptionStatus->currentData().toString();
	}
	if (QListWidgetItem *item = m_actions->item(m_actionIndex))
		item->setText(QStringLiteral("%1.  %2").arg(m_actionIndex + 1).arg(describeAction(a)));
	validate();
}

void RuleDialog::addAction(const QString &type)
{
	if (m_rule.actions.size() >= kMaxActions)
		return;
	Action a;
	a.type = type;
	if (type == kActWait)
		a.durationMs = 2000;
	if (type == kActAlert)
		a.alertKind = QStringLiteral("follow");
	if (type == kActReply)
		a.text = QStringLiteral("Thanks {user}!");
	// The redemption status is the outcome: it always goes last.
	int at = int(m_rule.actions.size());
	if (type != kActRedemption && !m_rule.actions.isEmpty() && m_rule.actions.last().type == kActRedemption)
		at = int(m_rule.actions.size()) - 1;
	m_rule.actions.insert(at, a);
	refreshActionList();
	m_actions->setCurrentRow(at);
	selectAction(at);
}

void RuleDialog::moveAction(int delta)
{
	const int i = m_actionIndex;
	const int j = i + delta;
	if (i < 0 || j < 0 || j >= m_rule.actions.size())
		return;
	m_rule.actions.swapItemsAt(i, j);
	refreshActionList();
	m_actions->setCurrentRow(j);
	selectAction(j);
	validate();
}

void RuleDialog::removeAction()
{
	if (m_actionIndex < 0 || m_actionIndex >= m_rule.actions.size())
		return;
	m_rule.actions.removeAt(m_actionIndex);
	refreshActionList();
	const int next = std::min(m_actionIndex, int(m_rule.actions.size()) - 1);
	m_actions->setCurrentRow(next);
	selectAction(next);
	validate();
}

// --- validation ----------------------------------------------------------------------------------

void RuleDialog::validate()
{
	if (!m_problems)
		return;
	const TemplateValues sample = sampleValues(m_rule);
	auto preview = [&sample](QLabel *l, const QString &tmpl) {
		if (!l)
			return;
		const QStringList p = checkTemplate(tmpl);
		l->setText(p.isEmpty() ? QStringLiteral("Preview: %1").arg(renderTemplate(tmpl, sample))
				       : QStringLiteral("Placeholders: %1. Only names and numbers from Twitch are "
							"inserted, never what a viewer typed.")
						 .arg(templatePlaceholders().join(QStringLiteral(" "))));
	};
	if (m_command)
		preview(m_replyPreview, m_rule.actions.first().text);
	if (m_actionIndex >= 0 && m_actionIndex < m_rule.actions.size() &&
	    m_rule.actions[m_actionIndex].type == kActReply)
		preview(m_actionReplyPreview, m_rule.actions[m_actionIndex].text);

	const QStringList shape = checkRuleShape(m_rule);
	QStringList all = m_engine ? m_engine->problems(m_rule) : shape;
	if (m_rule.writesTwitch() && !m_rule.isCommand() && m_rule.trigger.kind == QLatin1String("manual"))
		all << QStringLiteral("Run tests never write to Twitch, so this rule's bot reply is only traced.");
	all.removeDuplicates();
	m_problems->setText(all.join(QLatin1Char('\n')));
	setTone(m_problems, shape.isEmpty() ? (all.isEmpty() ? QString() : QStringLiteral("warn")) : QStringLiteral("error"));
	m_problems->setVisible(!all.isEmpty());
	m_save->setEnabled(shape.isEmpty());
}

void RuleDialog::accept()
{
	if (m_command && m_rule.name.isEmpty())
		m_rule.name = QLatin1Char('!') + m_rule.trigger.command;
	if (!checkRuleShape(m_rule).isEmpty())
		return;
	QDialog::accept();
}

} // namespace spindle::ui
