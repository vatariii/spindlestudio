// SPDX-License-Identifier: GPL-2.0-or-later
//
// Pickers and previews shared by the two rule editors (the rule dialog of the
// List view and the Flow view), so both offer the same choices and write the
// same values into the typed Rule.
#pragma once

#include "automation/Automation.hpp"

#include <QString>
#include <QVariant>

class QComboBox;

namespace spindle {
class Studio;
}
namespace spindle::automation {
class RewardsService;
}

namespace spindle::ui::ruleedit {

int indexOfData(QComboBox *box, const QVariant &data);
Studio *studio();
// Sample values for template previews.
automation::TemplateValues sampleValues(const automation::Rule &rule);
// "Preview: …" or the placeholder hint when the template has a problem.
QString templatePreview(const QString &tmpl, const automation::Rule &rule);
// Scenes of the open collection ("Any scene" first when anyEntry); a scene
// that no longer exists stays listed as missing, under the name the rule
// remembers for it (currentName).
void fillScenes(QComboBox *box, const QString &current, bool anyEntry, const QString &currentName = QString());
// Sources of a scene; a source that no longer exists stays listed as missing.
void fillSources(QComboBox *box, const QString &sceneUuid, qint64 current, const QString &currentName = QString());
// The name to remember for the scene or source picked in a box filled above:
// its name now, or for a missing one the name the rule already remembered
// (never the "(missing)" label).
QString pickedName(QComboBox *box);
// "Any reward" and the channel's rewards; a reward not in the list stays.
void fillRewards(QComboBox *box, automation::RewardsService *rewards, const automation::Trigger &trigger);
// Who can use a command: data is the role key.
void fillRoles(QComboBox *box, const QString &current);

} // namespace spindle::ui::ruleedit
