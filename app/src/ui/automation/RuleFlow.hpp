// SPDX-License-Identifier: GPL-2.0-or-later
//
// Flow view of the automation rules: a rail of rules and, for the chosen one,
// its steps as cards in the order the engine runs them: When (the trigger,
// with a reward's immutable id), Only if (amount, role, scene, cooldowns),
// then each action. It edits the same typed Rule as the List view's rule
// dialog, with the same pickers, and saves it through the same
// AutomationEngine::saveRule, so a rule means the same thing whichever view
// made it.
//
// It is linear on purpose: the engine runs actions one after another, so
// there are no branches, loops or scripts to draw.
//
// Edits go to a draft with undo and redo; nothing changes until Save, and
// leaving a changed draft asks first. Turning a saved rule on or off acts at
// once, as the List view's checkbox does, and a new rule is saved turned off.
// Trace runs the draft (saved or not) as a TEST dry run: nothing happens on
// stream or on Twitch even when automation is armed, and each card shows what
// its step would do. Arming stays in the page header; nothing here arms.
#pragma once

#include "automation/AutomationEngine.hpp"

#include <QDateTime>
#include <QElapsedTimer>
#include <QFrame>
#include <QJsonObject>
#include <QPointer>
#include <QVector>

#include <functional>
#include <optional>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QScrollArea;
class QSpinBox;
class QStackedWidget;
class QToolButton;
class QVBoxLayout;

namespace spindle::automation {
class RewardsService;
}

namespace spindle::ui {

class RuleFlow final : public QFrame {
	Q_OBJECT

public:
	// The rule's status line as the List view words it (text, tone, tooltip).
	using StatusFn = std::function<QString(const automation::Rule &rule, QString *tone, QString *tip)>;

	RuleFlow(automation::AutomationEngine *engine, automation::RewardsService *rewards, QWidget *parent = nullptr);

	void setStatusProvider(StatusFn fn);

	// Shows a saved rule. With unsaved changes it asks first (Save, Discard,
	// Keep editing); false when the owner kept editing.
	bool openRule(const QString &id);
	// Starts a new rule (asks about unsaved changes first).
	bool newRule();
	// Asks about unsaved changes; true when the draft may be left.
	bool settleChanges();
	// Closes the open rule without asking (it is being deleted).
	void closeRule() { clearEditor(); }
	// Statuses and problems again (scenes, sources or alerts changed).
	void refreshStatus();
	QString currentId() const { return m_draft.id; }
	bool isNew() const { return m_isNew; }
	bool isDirty() const;
	const automation::Rule &draft() const { return m_draft; }

	bool save(QString *why = nullptr);
	void revert();
	bool undo();
	bool redo();
	bool canUndo() const { return !m_undo.isEmpty(); }
	bool canRedo() const { return !m_redo.isEmpty(); }
	// A TEST dry run of the draft, never acting; its steps show on the cards.
	bool trace(QString *why = nullptr);

	// Editing, as the controls do it.
	void setName(const QString &name);
	void setTrigger(const QString &kind);
	void addAction(const QString &type);
	// Moves an action to a new position (0-based, the position it ends at).
	void moveAction(int from, int to);
	void removeAction(int index);

	// Inspection, for QA and accessibility checks.
	QListWidget *rail() const { return m_rail; }
	int actionCount() const { return int(m_cards.size()); }
	QFrame *actionCard(int index) const;
	QString actionTrace(int index) const; // the trace badge on a card, "" when none
	QString traceSummary() const;
	QString problemsText() const;
	QString effectsText() const;
	QPushButton *saveButton() const { return m_save; }
	QPushButton *traceButton() const { return m_trace; }
	QCheckBox *enabledBox() const { return m_enabled; }
	QComboBox *triggerBox() const { return m_triggerBox; }
	QLabel *rewardIdLabel() const { return m_rewardId; }
	QWidget *actionsArea() const { return m_actionsBox; } // takes action drops
	QToolButton *addActionButton() const { return m_addAction; }

signals:
	void dirtyChanged(bool dirty);
	void currentChanged(const QString &id);

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void showEvent(QShowEvent *event) override;

private:
	void buildRail(QWidget *parent);
	QWidget *buildHeader(QWidget *parent);
	QFrame *buildTriggerCard(QWidget *parent);
	QFrame *buildConditionsCard(QWidget *parent);
	void refreshRail();
	void load(const automation::Rule &rule, bool isNew);
	void clearEditor(); // nothing open
	void applyTriggerRows(); // which trigger and condition rows apply
	void rebuild(); // every control from the draft
	void rebuildActions();
	QFrame *makeActionCard(int index);
	void refreshDerived(); // status, effects, problems, previews, buttons
	void refreshTrace();
	// Records an undo step. Edits of the same field within a moment make one
	// step (typing a name); fields starting "struct:" never merge.
	void commit(const QString &field);
	void triggerEdited(const QString &field);
	void conditionsEdited(const QString &field);
	void actionEdited(int index, const QString &field);
	void engineRulesChanged();
	void pickTrace();
	void syncNewRailItem();
	void startDrag(int index);
	int dropIndexAt(int y) const; // insertion point 0..n
	void showDropLine(int index);
	void focusCard(int index, const char *control);
	void restoreFocus(int card, const QString &accessibleName);
	void placeCommandBar(); // beside the name when wide, below it when narrow
	automation::Rule blankRule() const;
	automation::Action defaultAction(const QString &type) const;

	automation::AutomationEngine *m_engine;
	QPointer<automation::RewardsService> m_rewards;
	StatusFn m_status;

	automation::Rule m_draft;
	automation::Rule m_baseline;  // what Save would change (enabled excluded)
	automation::Rule m_committed; // the draft as of the last undo step
	bool m_isNew = false;
	bool m_loading = false;
	bool m_saving = false;
	bool m_wasDirty = false;
	QVector<automation::Rule> m_undo;
	QVector<automation::Rule> m_redo;
	QString m_lastField;
	QElapsedTimer m_lastEdit;
	QString m_note; // changed or deleted elsewhere

	// The latest trace of this rule and the draft it traced.
	std::optional<automation::AuditEntry> m_traceEntry;
	QJsonObject m_tracedDraft;
	quint64 m_traceAfter = 0;
	QDateTime m_traceStarted;
	bool m_traceWaiting = false;
	QString m_traceRefused; // why the last trace did not start

	// rail
	QWidget *m_railBox = nullptr;
	QListWidget *m_rail = nullptr;
	QLabel *m_railCount = nullptr;
	bool m_railFilling = false;
	// editor
	QStackedWidget *m_stack = nullptr;
	QLabel *m_empty = nullptr;
	QScrollArea *m_scroll = nullptr;
	QLineEdit *m_name = nullptr;
	QLabel *m_statusChip = nullptr;
	QLabel *m_dirtyChip = nullptr;
	QLabel *m_streamChip = nullptr;
	QLabel *m_twitchChip = nullptr;
	QCheckBox *m_enabled = nullptr;
	QLabel *m_effects = nullptr;
	QLabel *m_noteLabel = nullptr;
	QLabel *m_modeLine = nullptr; // armed and on: saving acts at once
	QHBoxLayout *m_headRow = nullptr;
	QHBoxLayout *m_commandRow = nullptr;
	QWidget *m_commandBar = nullptr; // undo, redo, trace, revert, save: beside the name when it fits
	QToolButton *m_undoButton = nullptr;
	QToolButton *m_redoButton = nullptr;
	QPushButton *m_trace = nullptr;
	QPushButton *m_revert = nullptr;
	QPushButton *m_save = nullptr;
	// trigger
	QComboBox *m_triggerBox = nullptr;
	QWidget *m_rewardRow = nullptr;
	QComboBox *m_rewardBox = nullptr;
	QLabel *m_rewardId = nullptr;
	QLabel *m_rewardOwner = nullptr;
	QLabel *m_triggerSummary = nullptr;
	QFrame *m_triggerCard = nullptr;
	QFrame *m_conditionsCard = nullptr;
	QLineEdit *m_commandEdit = nullptr;
	QFormLayout *m_triggerForm = nullptr;
	// conditions
	QFormLayout *m_conditionsForm = nullptr;
	QSpinBox *m_amount = nullptr;
	QComboBox *m_role = nullptr;
	QComboBox *m_sceneBox = nullptr;
	QSpinBox *m_cooldown = nullptr;
	QSpinBox *m_userCooldown = nullptr;
	QLabel *m_conditionsSummary = nullptr;
	// actions
	QWidget *m_actionsBox = nullptr;
	QVBoxLayout *m_actionsLay = nullptr;
	QVector<QFrame *> m_cards;
	QVector<QLabel *> m_cardTrace;
	QVector<QLabel *> m_cardSummary;
	QVector<QLabel *> m_cardPreview; // reply preview, nullptr for other actions
	QWidget *m_actionsTitle = nullptr; // the spine's "Then, in order" label
	QWidget *m_addConnector = nullptr;
	QToolButton *m_addAction = nullptr;
	QFrame *m_dropLine = nullptr;
	int m_dragFrom = -1;
	QPoint m_pressPos;
	bool m_dragActive = false;
	int m_pendingDrop = -1; // where a drop asked the dragged action to go
	QLabel *m_problems = nullptr;
	QLabel *m_traceLabel = nullptr;
};

} // namespace spindle::ui
