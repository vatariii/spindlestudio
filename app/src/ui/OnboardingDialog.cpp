// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/OnboardingDialog.hpp"

#include "app/Studio.hpp"
#include "core/Paths.hpp"
#include "ui/Widgets.hpp"

#include <QButtonGroup>
#include <QCheckBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPixmap>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>

namespace spindle::ui {

OnboardingDialog::OnboardingDialog(Studio *studio, QWidget *parent) : QDialog(parent), m_studio(studio)
{
	setWindowTitle(QStringLiteral("Welcome to Spindle Studio"));
	setModal(true);
	setMinimumWidth(560);
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(28, 24, 28, 20);
	lay->setSpacing(14);

	auto *head = new QHBoxLayout;
	auto *mark = new QLabel(this);
	mark->setPixmap(QPixmap(QStringLiteral(":/res/images/spindle-mark.png"))
				.scaled(48, 48, Qt::KeepAspectRatio, Qt::SmoothTransformation));
	head->addWidget(mark, 0, Qt::AlignTop);
	auto *headText = new QVBoxLayout;
	headText->addWidget(label(QStringLiteral("Set up a test workspace"), "PageTitle", this));
	auto *intro = label(QStringLiteral("Spindle Studio keeps its own settings, scenes and logs. It does not read or "
					   "change OBS Studio's profiles, scenes or stream settings. You can review "
					   "an OBS import later from the Scenes page."),
			    "Muted", this);
	intro->setWordWrap(true);
	headText->addWidget(intro);
	head->addLayout(headText, 1);
	lay->addLayout(head);

	lay->addWidget(label(QStringLiteral("Canvas"), "SectionTitle", this));
	m_1080 = new QRadioButton(QStringLiteral("1920×1080 at 60 fps — lighter, good for a first test"), this);
	m_1440 = new QRadioButton(QStringLiteral("2560×1440 at 60 fps — matches a 1440p display"), this);
	m_1080->setChecked(true);
	auto *group = new QButtonGroup(this);
	group->addButton(m_1080);
	group->addButton(m_1440);
	lay->addWidget(m_1080);
	lay->addWidget(m_1440);

	lay->addWidget(label(QStringLiteral("Recordings"), "SectionTitle", this));
	auto *folderRow = new QHBoxLayout;
	m_folder = new QLineEdit(QDir::toNativeSeparators(paths::defaultRecordingDir()), this);
	m_folder->setAccessibleName(QStringLiteral("Recording folder"));
	m_folder->setObjectName(QStringLiteral("onboardingFolder"));
	auto *browse = button(QStringLiteral("Browse…"), QString(), this);
	folderRow->addWidget(m_folder, 1);
	folderRow->addWidget(browse);
	lay->addLayout(folderRow);
	lay->addWidget(label(QStringLiteral("This sets up local recording. Streaming and a Twitch account are optional "
					    "and set up later in Settings, only when you choose."),
			     "Hint", this));

	lay->addWidget(label(QStringLiteral("Starting point"), "SectionTitle", this));
	m_scenes = new QCheckBox(QStringLiteral("Add test scenes (generated test card, tone, captions and a break scene)"),
				 this);
	m_scenes->setChecked(true);
	lay->addWidget(m_scenes);

	lay->addWidget(label(QStringLiteral("Capture devices"), "SectionTitle", this));
	m_desktop = new QCheckBox(QStringLiteral("Capture desktop audio (default output device)"), this);
	m_mic = new QCheckBox(QStringLiteral("Capture microphone (default input device)"), this);
	lay->addWidget(m_desktop);
	lay->addWidget(m_mic);
	auto *devHint = label(QStringLiteral("Both are off until you choose them. You can change devices any time on the "
					     "Audio page."),
			      "Hint", this);
	devHint->setWordWrap(true);
	lay->addWidget(devHint);

	lay->addSpacing(6);
	auto *buttons = new QHBoxLayout;
	auto *skip = button(QStringLiteral("Start with an empty collection"), QStringLiteral("ghost"), this);
	auto *create = button(QStringLiteral("Create test workspace"), QStringLiteral("primary"), this);
	create->setDefault(true);
	buttons->addWidget(skip);
	buttons->addStretch(1);
	buttons->addWidget(create);
	lay->addLayout(buttons);

	connect(browse, &QPushButton::clicked, this, [this]() {
		const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Recording folder"), m_folder->text());
		if (!dir.isEmpty())
			m_folder->setText(QDir::toNativeSeparators(dir));
	});
	connect(skip, &QPushButton::clicked, this, &QDialog::reject);
	connect(create, &QPushButton::clicked, this, &OnboardingDialog::accept);
	applyDarkTitleBar(this);
}

OnboardingChoices OnboardingDialog::choices() const
{
	OnboardingChoices c;
	c.canvas = m_1440->isChecked() ? QStringLiteral("1440p60") : QStringLiteral("1080p60");
	c.recordingDir = QDir::fromNativeSeparators(m_folder->text().trimmed());
	c.buildTestScenes = m_scenes->isChecked();
	c.desktopAudio = m_desktop->isChecked();
	c.microphone = m_mic->isChecked();
	return c;
}

void OnboardingDialog::accept()
{
	const OnboardingChoices c = choices();
	if (c.recordingDir.isEmpty() || QFileInfo(c.recordingDir).isRelative()) {
		showError(this, QStringLiteral("Recording folder"), QStringLiteral("Choose an absolute folder for recordings."));
		return;
	}
	QString error;
	if (!completeOnboarding(*m_studio, c, &error)) {
		showError(this, QStringLiteral("Setup did not finish"), error);
		return;
	}
	QDialog::accept();
}

} // namespace spindle::ui
