// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "app/Onboarding.hpp"

#include <QDialog>

class QCheckBox;
class QLineEdit;
class QRadioButton;

namespace spindle {
class Studio;
}

namespace spindle::ui {

// First-run setup. Creates a Spindle-only test profile and scene collection;
// OBS Studio's own files are never opened. Capture devices are opt-in.
class OnboardingDialog final : public QDialog {
	Q_OBJECT

public:
	OnboardingDialog(Studio *studio, QWidget *parent = nullptr);

	OnboardingChoices choices() const;

	void accept() override;

private:
	Studio *m_studio;
	QRadioButton *m_1080;
	QRadioButton *m_1440;
	QLineEdit *m_folder;
	QCheckBox *m_scenes;
	QCheckBox *m_desktop;
	QCheckBox *m_mic;
};

} // namespace spindle::ui
