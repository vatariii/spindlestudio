// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/automation/RuleEditing.hpp"

#include "alerts/AlertEngine.hpp"
#include "app/Studio.hpp"
#include "automation/Rewards.hpp"
#include "engine/BroadcastEngine.hpp"

#include <QComboBox>
#include <QSignalBlocker>

#include <algorithm>

namespace spindle::ui::ruleedit {

using namespace automation;

namespace {
// On the "(missing)" entry of a scene or source box: the name the rule remembers.
constexpr int kRememberedNameRole = Qt::UserRole + 40;

QString missingLabel(const QString &name, const char *fallback)
{
	return name.isEmpty() ? QString::fromLatin1(fallback) : QStringLiteral("%1 (missing)").arg(name);
}
} // namespace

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

QString templatePreview(const QString &tmpl, const Rule &rule)
{
	const QStringList p = checkTemplate(tmpl);
	if (p.isEmpty())
		return QStringLiteral("Preview: %1").arg(renderTemplate(tmpl, sampleValues(rule)));
	return QStringLiteral("Placeholders: %1. Only names and numbers from Twitch are inserted, never what a viewer "
			      "typed.")
		.arg(templatePlaceholders().join(QStringLiteral(" ")));
}

void fillScenes(QComboBox *box, const QString &current, bool anyEntry, const QString &currentName)
{
	const QSignalBlocker block(box);
	box->clear();
	if (anyEntry)
		box->addItem(QStringLiteral("Any scene"), QString());
	Studio *s = studio();
	if (s && s->engine())
		for (const engine::SceneInfo &sc : s->engine()->scenes())
			box->addItem(sc.name, sc.uuid);
	if (!current.isEmpty() && indexOfData(box, current) < 0) {
		box->addItem(missingLabel(currentName, "(missing scene)"), current);
		box->setItemData(box->count() - 1, currentName, kRememberedNameRole);
	}
	box->setCurrentIndex(std::max(0, indexOfData(box, current)));
}

void fillSources(QComboBox *box, const QString &sceneUuid, qint64 current, const QString &currentName)
{
	const QSignalBlocker block(box);
	box->clear();
	Studio *s = studio();
	if (s && s->engine() && !sceneUuid.isEmpty())
		for (const engine::SceneItemInfo &it : s->engine()->sceneItems(sceneUuid))
			box->addItem(it.name, QVariant::fromValue<qlonglong>(it.id));
	if (current != 0 && indexOfData(box, QVariant::fromValue<qlonglong>(current)) < 0) {
		box->addItem(missingLabel(currentName, "(missing source)"), QVariant::fromValue<qlonglong>(current));
		box->setItemData(box->count() - 1, currentName, kRememberedNameRole);
	}
	box->setCurrentIndex(std::max(0, indexOfData(box, QVariant::fromValue<qlonglong>(current))));
}

QString pickedName(QComboBox *box)
{
	const int i = box->currentIndex();
	if (i < 0)
		return QString();
	const QVariant remembered = box->itemData(i, kRememberedNameRole);
	return remembered.isValid() ? remembered.toString() : box->itemText(i);
}

void fillRewards(QComboBox *box, RewardsService *rewards, const Trigger &trigger)
{
	const QSignalBlocker block(box);
	box->clear();
	box->addItem(QStringLiteral("Any reward"), QString());
	bool found = trigger.rewardId.isEmpty();
	if (rewards)
		for (const Reward &r : rewards->rewards()) {
			box->addItem(QStringLiteral("%1 · %2 points%3")
					     .arg(r.title)
					     .arg(r.cost)
					     .arg(r.manageable ? QStringLiteral(" · Studio's") : QString()),
				     r.id);
			found = found || r.id == trigger.rewardId;
		}
	if (!found)
		box->addItem(QStringLiteral("%1 (not in the current list)").arg(trigger.rewardTitle), trigger.rewardId);
	box->setCurrentIndex(std::max(0, indexOfData(box, trigger.rewardId)));
	if (rewards && !rewards->known())
		box->setToolTip(rewards->readBlocker().isEmpty() ? QStringLiteral("Refresh Channel points to list your "
										  "rewards.")
								 : rewards->readBlocker());
	else
		box->setToolTip(QString());
}

void fillRoles(QComboBox *box, const QString &current)
{
	const QSignalBlocker block(box);
	box->clear();
	box->addItem(QStringLiteral("Everyone"), QStringLiteral("viewer"));
	box->addItem(QStringLiteral("Subscribers and up"), QStringLiteral("subscriber"));
	box->addItem(QStringLiteral("VIPs and up"), QStringLiteral("vip"));
	box->addItem(QStringLiteral("Moderators and you"), QStringLiteral("moderator"));
	box->addItem(QStringLiteral("Only you"), QStringLiteral("broadcaster"));
	box->setCurrentIndex(std::max(0, indexOfData(box, current)));
	box->setToolTip(QStringLiteral("Roles come from Twitch's own badges on the message, never from what a viewer "
				       "types."));
}

} // namespace spindle::ui::ruleedit
