// SPDX-License-Identifier: GPL-2.0-or-later
#include "engine/ObsPropertiesDialog.hpp"
#include "engine/ObsBrowserEvents.hpp"

#include <obs.hpp>
#include <properties-view.hpp>

#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace spindle::engine {

namespace {

class SourcePropertiesDialog final : public QDialog {
public:
	SourcePropertiesDialog(QWidget *parent, obs_source_t *source) : QDialog(parent), m_source(source)
	{
		setAttribute(Qt::WA_DeleteOnClose);
		setObjectName(QStringLiteral("PropertiesDialog"));
		setWindowTitle(QStringLiteral("Properties — %1").arg(QString::fromUtf8(obs_source_get_name(source))));
		setWindowModality(Qt::WindowModal);
		resize(640, 560);

		OBSDataAutoRelease current = obs_source_get_settings(source);
		m_original = obs_data_create();
		obs_data_apply(m_original, current);

		auto *layout = new QVBoxLayout(this);
		layout->setContentsMargins(16, 16, 16, 16);
		layout->setSpacing(12);

		auto *hint = new QLabel(QStringLiteral("Changes apply to the live program immediately. "
						       "Cancel restores the previous settings."),
					this);
		hint->setObjectName(QStringLiteral("Hint"));
		hint->setWordWrap(true);
		layout->addWidget(hint);

		m_view = new OBSPropertiesView(
			current.Get(), source, reinterpret_cast<PropertiesReloadCallback>(obs_source_properties),
			[](void *obj, obs_data_t *, obs_data_t *settings) {
				auto *src = static_cast<obs_source_t *>(obj);
				browser::clampBeforeUpdate(src, settings);
				obs_source_update(src, settings);
			});
		m_view->setMinimumHeight(240);
		layout->addWidget(m_view, 1);

		auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
		auto *defaults = buttons->addButton(QStringLiteral("Defaults"), QDialogButtonBox::ResetRole);
		connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
		connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
		connect(defaults, &QPushButton::clicked, this, [this]() {
			OBSDataAutoRelease settings = obs_source_get_settings(m_source);
			obs_data_clear(settings);
			obs_source_update(m_source, settings);
			m_view->ReloadProperties();
		});
		layout->addWidget(buttons);
	}

	void reject() override
	{
		if (m_source) {
			OBSDataAutoRelease settings = obs_source_get_settings(m_source);
			obs_data_clear(settings);
			obs_source_update(m_source, m_original);
		}
		QDialog::reject();
	}

private:
	OBSSource m_source;
	OBSDataAutoRelease m_original;
	OBSPropertiesView *m_view = nullptr;
};

class EncoderEditor final : public SettingsEditor {
public:
	EncoderEditor(QWidget *parent, const QString &encoderId, const QString &settingsJson) : m_id(encoderId.toUtf8())
	{
		m_settings = obs_encoder_defaults(m_id.constData());
		if (!m_settings)
			m_settings = obs_data_create();
		if (!settingsJson.isEmpty()) {
			OBSDataAutoRelease user = obs_data_create_from_json(settingsJson.toUtf8().constData());
			if (user)
				obs_data_apply(m_settings, user);
		}
		m_view = new OBSPropertiesView(m_settings.Get(), m_id.constData(),
					       [](void *type) {
						       return obs_get_encoder_properties(static_cast<const char *>(type));
					       },
					       170);
		m_view->setParent(parent);
	}

	QString settingsJson() const override
	{
		const char *json = obs_data_get_json(m_settings);
		return json ? QString::fromUtf8(json) : QString();
	}

	QWidget *widget() override { return m_view; }

private:
	QByteArray m_id;
	OBSDataAutoRelease m_settings;
	OBSPropertiesView *m_view = nullptr;
};

} // namespace

void openSourceProperties(QWidget *parent, obs_source_t *source, std::function<void()> onClosed)
{
	auto *dialog = new SourcePropertiesDialog(parent, source);
	if (onClosed)
		QObject::connect(dialog, &QDialog::finished, dialog, [onClosed = std::move(onClosed)]() { onClosed(); });
	dialog->open();
}

SettingsEditor *createEncoderSettingsEditor(QWidget *parent, const QString &encoderId, const QString &settingsJson)
{
	obs_properties_t *probe = obs_get_encoder_properties(encoderId.toUtf8().constData());
	if (!probe)
		return nullptr;
	obs_properties_destroy(probe);
	return new EncoderEditor(parent, encoderId, settingsJson);
}

} // namespace spindle::engine
