// SPDX-License-Identifier: GPL-2.0-or-later
//
// Settings › Connections › Twitch. Client ID of the user's own public Twitch
// application, feature (scope) choices, device code sign-in, and the
// signed-in account with validate, stream key and sign-out actions.
//
// "Connected" is shown only for a token that validated against Twitch. The
// stream key is never displayed: it goes straight to the Windows Credential
// Manager. No network image is fetched for the avatar (a local placeholder).
#pragma once

#include "twitch/TwitchEvents.hpp"

#include <QFrame>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QTimer>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QWidget;

namespace spindle::twitch {
class TwitchBroker;
}

namespace spindle::ui {

class TwitchAccountPanel final : public QFrame {
	Q_OBJECT

public:
	explicit TwitchAccountPanel(twitch::TwitchBroker *broker, QWidget *parent = nullptr);

	// QA entry points: the same code paths as the buttons.
	QLineEdit *clientIdField() const { return m_clientId; }
	QPushButton *signInButton() const { return m_signIn; }
	QStringList selectedGroups() const;
	void setSelectedGroups(const QStringList &groupKeys);
	// Validates the field and hands the Client ID to the broker (which emits
	// clientIdChanged so the application can save it).
	bool saveClientIdFromField(QString *error);

private:
	void refresh();
	void refreshIdentity();
	void startSignIn();
	void updateCountdown();
	void openActivationPage();
	void confirmSignOut();
	void setStreamKeyStatus(const QString &text, const QString &tone);

	twitch::TwitchBroker *m_broker;

	QLabel *m_stateChip;
	QLineEdit *m_clientId;
	QPushButton *m_saveClientId;
	QLabel *m_clientIdHint;
	QList<QPair<QString, QCheckBox *>> m_groups;
	QLabel *m_accountWarning;

	QWidget *m_signedOutView;
	QLabel *m_message;
	QPushButton *m_signIn;

	QWidget *m_codeView;
	QLabel *m_userCode;
	QLabel *m_verificationUri;
	QLabel *m_countdown;
	QPushButton *m_openActivation;
	QPushButton *m_copyCode;
	QPushButton *m_cancel;
	QTimer m_countdownTimer;

	QWidget *m_busyView;
	QLabel *m_busyText;

	QWidget *m_connectedView;
	QLabel *m_avatar;
	QLabel *m_displayName;
	QLabel *m_login;
	QLabel *m_scopes;
	QLabel *m_expiry;
	QLabel *m_validateHint;
	QLabel *m_streamKeyStatus;
	QPushButton *m_validate;
	QPushButton *m_fetchKey;
	QPushButton *m_signOut;
};

} // namespace spindle::ui
