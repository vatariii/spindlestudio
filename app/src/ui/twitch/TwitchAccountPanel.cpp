// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/twitch/TwitchAccountPanel.hpp"

#include "core/Log.hpp"
#include "twitch/TwitchAuth.hpp"
#include "twitch/TwitchBroker.hpp"
#include "twitch/TwitchScopes.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QCheckBox>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QFont>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QPushButton>
#include <QRectF>
#include <QRegularExpression>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace spindle::ui {

using twitch::ConnectionState;

namespace {

QLabel *plainLabel(const QString &text, const char *objectName, QWidget *parent)
{
	auto *l = label(text, objectName, parent);
	l->setTextFormat(Qt::PlainText);
	l->setWordWrap(true);
	return l;
}

QPixmap avatarPixmap(const QString &name, int size, qreal dpr)
{
	QPixmap pm(int(size * dpr), int(size * dpr));
	pm.setDevicePixelRatio(dpr);
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setPen(QPen(theme::line, 1.0));
	p.setBrush(theme::bg4);
	p.drawEllipse(QRectF(0.5, 0.5, size - 1.0, size - 1.0));
	const QString initial = name.isEmpty() ? QStringLiteral("?") : name.left(1).toUpper();
	QFont f(theme::fontFamily());
	f.setPixelSize(std::max(10, size * 2 / 5));
	f.setWeight(QFont::DemiBold);
	p.setFont(f);
	p.setPen(theme::lilac);
	p.drawText(QRectF(0, 0, size, size), Qt::AlignCenter, initial);
	return pm;
}

QString chipText(ConnectionState s)
{
	switch (s) {
	case ConnectionState::SignedOut:
		return QStringLiteral("Not connected");
	case ConnectionState::NeedsClientId:
		return QStringLiteral("Needs Client ID");
	case ConnectionState::AwaitingUser:
		return QStringLiteral("Waiting for approval");
	case ConnectionState::Authorizing:
		return QStringLiteral("Checking…");
	case ConnectionState::Connected:
		return QStringLiteral("Connected");
	case ConnectionState::Refreshing:
		return QStringLiteral("Renewing…");
	case ConnectionState::Expired:
		return QStringLiteral("Sign-in expired");
	case ConnectionState::Error:
		return QStringLiteral("Problem");
	}
	return QString();
}

QString chipTone(ConnectionState s)
{
	switch (s) {
	case ConnectionState::Connected:
		return QStringLiteral("live");
	case ConnectionState::NeedsClientId:
	case ConnectionState::Expired:
		return QStringLiteral("warn");
	case ConnectionState::Error:
		return QStringLiteral("error");
	case ConnectionState::AwaitingUser:
	case ConnectionState::Authorizing:
	case ConnectionState::Refreshing:
		return QStringLiteral("accent");
	case ConnectionState::SignedOut:
		break;
	}
	return QString();
}

QWidget *section(QWidget *parent, QVBoxLayout **body)
{
	auto *w = new QWidget(parent);
	auto *lay = new QVBoxLayout(w);
	lay->setContentsMargins(0, 0, 0, 0);
	lay->setSpacing(8);
	*body = lay;
	return w;
}

} // namespace

TwitchAccountPanel::TwitchAccountPanel(twitch::TwitchBroker *broker, QWidget *parent)
	: QFrame(parent),
	  m_broker(broker)
{
	setObjectName(QStringLiteral("Card"));
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(18, 16, 18, 16);
	lay->setSpacing(12);

	auto *titleRow = new QHBoxLayout;
	titleRow->addWidget(label(QStringLiteral("Twitch"), "SectionTitle", this));
	titleRow->addStretch(1);
	m_stateChip = chip(QString(), QString(), this);
	titleRow->addWidget(m_stateChip);
	lay->addLayout(titleRow);
	lay->addWidget(plainLabel(QStringLiteral("Connect your Twitch account to see chat, follows, subscriptions, cheers, "
						 "raids and channel point redemptions in Chat, Activity, Alerts and "
						 "Automation, and to fetch your stream key. You approve access on "
						 "twitch.tv: Spindle Studio never sees your Twitch password."),
				  "Muted", this));

	// --- Twitch application ------------------------------------------------
	QVBoxLayout *appLay = nullptr;
	auto *appSection = section(this, &appLay);
	appLay->addWidget(label(QStringLiteral("Your Twitch application"), "PanelTitle", appSection));
	appLay->addWidget(plainLabel(
		QStringLiteral("Spindle Studio signs in through a Twitch application you register yourself, so no shared "
			       "credentials are built in. At dev.twitch.tv/console, register an application with Client "
			       "Type \"Public\" and OAuth Redirect URL http://localhost, and enable the Device Code flow if "
			       "the console offers that option. Then paste its Client ID here. The Client ID is not a "
			       "secret; never paste a client secret."),
		"Hint", appSection));
	auto *idRow = new QHBoxLayout;
	m_clientId = new QLineEdit(appSection);
	m_clientId->setPlaceholderText(QStringLiteral("Client ID"));
	m_clientId->setAccessibleName(QStringLiteral("Twitch application Client ID"));
	m_clientId->setMaxLength(64);
	m_clientId->setText(broker->clientId());
	m_saveClientId = button(QStringLiteral("Save Client ID"), QString(), appSection);
	idRow->addWidget(m_clientId, 1);
	idRow->addWidget(m_saveClientId);
	appLay->addLayout(idRow);
	m_clientIdHint = plainLabel(QString(), "Hint", appSection);
	appLay->addWidget(m_clientIdHint);
	lay->addWidget(appSection);
	lay->addWidget(divider(this));

	// --- Features / scopes -------------------------------------------------
	QVBoxLayout *featLay = nullptr;
	auto *featSection = section(this, &featLay);
	featLay->addWidget(label(QStringLiteral("Permissions"), "PanelTitle", featSection));
	featLay->addWidget(plainLabel(QStringLiteral("Reading is on by default. Sending chat, moderating and managing "
						     "rewards stay off until you turn them on, and each of those "
						     "actions still asks you before anything is sent to Twitch."),
				      "Hint", featSection));
	for (const twitch::FeatureGroup &g : twitch::featureGroups()) {
		GroupRow row;
		row.key = g.key;
		row.write = g.write;
		auto *head = new QHBoxLayout;
		head->setSpacing(8);
		row.box = new QCheckBox(g.title, featSection);
		row.box->setChecked(g.defaultOn);
		row.box->setAccessibleName(QStringLiteral("Allow %1").arg(g.title));
		row.box->setToolTip(QStringLiteral("Twitch permission: %1").arg(g.scopes.join(QStringLiteral(", "))));
		head->addWidget(row.box);
		if (g.write) {
			auto *w = chip(QStringLiteral("Changes Twitch"), QStringLiteral("warn"), featSection);
			w->setToolTip(QStringLiteral("This permission lets Spindle Studio change something on Twitch when you "
						     "ask it to."));
			head->addWidget(w);
		}
		head->addStretch(1);
		row.status = label(QString(), "Hint", featSection);
		row.status->setTextFormat(Qt::PlainText);
		head->addWidget(row.status);
		featLay->addLayout(head);
		auto *desc = plainLabel(g.description, "Hint", featSection);
		desc->setContentsMargins(26, 0, 0, 4);
		featLay->addWidget(desc);
		connect(row.box, &QCheckBox::toggled, this, [this, key = g.key](bool on) {
			// Managing rewards includes reading them.
			if (on && key == QLatin1String("rewards"))
				for (const GroupRow &r : m_groups)
					if (r.key == QLatin1String("redemptions"))
						r.box->setChecked(true);
			refreshPermissions();
		});
		m_groups.append(row);
	}
	auto *permRow = new QHBoxLayout;
	m_permissionsHint = plainLabel(QStringLiteral("Raids and going live or offline need no permission."), "Hint",
				       featSection);
	permRow->addWidget(m_permissionsHint, 1);
	m_updatePermissions = button(QStringLiteral("Update permissions…"), QString(), featSection);
	m_updatePermissions->setToolTip(QStringLiteral("Signs in again for exactly the checked permissions. Your current "
						       "sign-in keeps working until you approve on Twitch."));
	permRow->addWidget(m_updatePermissions, 0, Qt::AlignTop);
	featLay->addLayout(permRow);
	lay->addWidget(featSection);
	lay->addWidget(divider(this));

	m_accountWarning = plainLabel(QString(), nullptr, this);
	setTone(m_accountWarning, QStringLiteral("warn"));
	m_accountWarning->hide();
	lay->addWidget(m_accountWarning);

	// --- Signed out / expired / error --------------------------------------
	m_signedOutView = new QWidget(this);
	{
		auto *v = new QVBoxLayout(m_signedOutView);
		v->setContentsMargins(0, 0, 0, 0);
		v->setSpacing(10);
		m_message = plainLabel(QString(), nullptr, m_signedOutView);
		v->addWidget(m_message);
		auto *row = new QHBoxLayout;
		m_signIn = button(QStringLiteral("Sign in with Twitch"), QStringLiteral("primary"), m_signedOutView);
		m_signIn->setAccessibleName(QStringLiteral("Sign in with Twitch"));
		row->addWidget(m_signIn);
		row->addStretch(1);
		v->addLayout(row);
	}
	lay->addWidget(m_signedOutView);

	// --- Device code -------------------------------------------------------
	m_codeView = new QWidget(this);
	{
		auto *v = new QVBoxLayout(m_codeView);
		v->setContentsMargins(0, 0, 0, 0);
		v->setSpacing(8);
		v->addWidget(plainLabel(QStringLiteral("Open the activation page on Twitch, sign in there if asked, and "
						       "enter this code:"),
					nullptr, m_codeView));
		m_userCode = label(QString(), "Value", m_codeView);
		m_userCode->setTextFormat(Qt::PlainText);
		m_userCode->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
		m_userCode->setAccessibleName(QStringLiteral("Sign-in code"));
		QFont codeFont = m_userCode->font();
		codeFont.setPointSizeF(24.0);
		codeFont.setWeight(QFont::DemiBold);
		codeFont.setLetterSpacing(QFont::AbsoluteSpacing, 4.0);
		m_userCode->setFont(codeFont);
		m_userCode->setStyleSheet(QStringLiteral("QLabel { font-size: 24pt; font-weight: 600; color: %1; }")
						  .arg(theme::lilac.name(QColor::HexRgb)));
		v->addWidget(m_userCode);
		m_verificationUri = label(QString(), "Muted", m_codeView);
		m_verificationUri->setTextFormat(Qt::PlainText);
		m_verificationUri->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
		m_verificationUri->setWordWrap(true);
		v->addWidget(m_verificationUri);
		auto *row = new QHBoxLayout;
		m_openActivation = button(QStringLiteral("Open activation page"), QStringLiteral("primary"), m_codeView);
		m_copyCode = button(QStringLiteral("Copy code"), QStringLiteral("ghost"), m_codeView);
		m_cancel = button(QStringLiteral("Cancel"), QString(), m_codeView);
		row->addWidget(m_openActivation);
		row->addWidget(m_copyCode);
		row->addStretch(1);
		row->addWidget(m_cancel);
		v->addLayout(row);
		m_countdown = plainLabel(QString(), "Hint", m_codeView);
		v->addWidget(m_countdown);
	}
	lay->addWidget(m_codeView);

	// --- Busy --------------------------------------------------------------
	m_busyView = new QWidget(this);
	{
		auto *v = new QVBoxLayout(m_busyView);
		v->setContentsMargins(0, 0, 0, 0);
		m_busyText = plainLabel(QString(), "Muted", m_busyView);
		v->addWidget(m_busyText);
	}
	lay->addWidget(m_busyView);

	// --- Connected ---------------------------------------------------------
	m_connectedView = new QWidget(this);
	{
		auto *v = new QVBoxLayout(m_connectedView);
		v->setContentsMargins(0, 0, 0, 0);
		v->setSpacing(10);
		auto *who = new QHBoxLayout;
		who->setSpacing(12);
		m_avatar = new QLabel(m_connectedView);
		m_avatar->setFixedSize(44, 44);
		m_avatar->setAccessibleName(QStringLiteral("Account picture placeholder"));
		who->addWidget(m_avatar, 0, Qt::AlignTop);
		auto *names = new QVBoxLayout;
		names->setSpacing(2);
		m_displayName = label(QString(), "SectionTitle", m_connectedView);
		m_displayName->setTextFormat(Qt::PlainText);
		m_login = label(QString(), "Muted", m_connectedView);
		m_login->setTextFormat(Qt::PlainText);
		names->addWidget(m_displayName);
		names->addWidget(m_login);
		who->addLayout(names, 1);
		v->addLayout(who);
		m_scopes = plainLabel(QString(), "Hint", m_connectedView);
		m_expiry = plainLabel(QString(), "Hint", m_connectedView);
		m_validateHint = plainLabel(QString(), "Hint", m_connectedView);
		m_streamKeyStatus = plainLabel(QString(), "Hint", m_connectedView);
		v->addWidget(m_scopes);
		v->addWidget(m_expiry);
		v->addWidget(m_validateHint);
		auto *row = new QHBoxLayout;
		m_validate = button(QStringLiteral("Validate now"), QString(), m_connectedView);
		m_fetchKey = button(QStringLiteral("Get stream key from Twitch"), QString(), m_connectedView);
		m_fetchKey->setToolTip(QStringLiteral("Fetches your stream key and saves it to the Windows Credential "
						      "Manager for Settings › Stream. The key is never shown."));
		m_signOut = button(QStringLiteral("Sign out"), QStringLiteral("danger"), m_connectedView);
		row->addWidget(m_validate);
		row->addWidget(m_fetchKey);
		row->addStretch(1);
		row->addWidget(m_signOut);
		v->addLayout(row);
		v->addWidget(m_streamKeyStatus);
	}
	lay->addWidget(m_connectedView);

	// --- Bot account -------------------------------------------------------
	lay->addWidget(divider(this));
	{
		auto *head = new QHBoxLayout;
		head->addWidget(label(QStringLiteral("Bot account (optional)"), "PanelTitle", this));
		head->addStretch(1);
		m_botChip = chip(QString(), QString(), this);
		head->addWidget(m_botChip);
		lay->addLayout(head);
		lay->addWidget(plainLabel(QStringLiteral("A second Twitch account that sends the bot's replies, so they "
							 "are not posted as you. It only gets permission to send chat, and "
							 "nothing is sent until you arm the bot in Automation. Sign in with "
							 "the bot account on twitch.tv, not your own."),
					  "Hint", this));
		m_botText = plainLabel(QString(), "Muted", this);
		lay->addWidget(m_botText);
		m_botCode = label(QString(), "Value", this);
		m_botCode->setTextFormat(Qt::PlainText);
		m_botCode->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
		m_botCode->setAccessibleName(QStringLiteral("Bot sign-in code"));
		m_botCode->setStyleSheet(QStringLiteral("QLabel { font-size: 18pt; font-weight: 600; color: %1; }")
						 .arg(theme::lilac.name(QColor::HexRgb)));
		lay->addWidget(m_botCode);
		auto *row = new QHBoxLayout;
		m_botSignIn = button(QStringLiteral("Sign in bot account"), QString(), this);
		m_botOpen = button(QStringLiteral("Open activation page"), QStringLiteral("primary"), this);
		m_botCancel = button(QStringLiteral("Cancel"), QString(), this);
		m_botSignOut = button(QStringLiteral("Sign out bot"), QStringLiteral("danger"), this);
		row->addWidget(m_botSignIn);
		row->addWidget(m_botOpen);
		row->addStretch(1);
		row->addWidget(m_botCancel);
		row->addWidget(m_botSignOut);
		lay->addLayout(row);
		connect(m_botSignIn, &QPushButton::clicked, this, [this]() {
			if (m_broker->state() != ConnectionState::Connected) {
				showError(this, QStringLiteral("Sign in first"),
					  QStringLiteral("Sign in with your own account before adding a bot account."));
				return;
			}
			m_broker->botSignIn();
		});
		connect(m_botOpen, &QPushButton::clicked, this, [this]() {
			const QUrl url(m_broker->botAuth()->verificationUri());
			if (url.isValid() && url.scheme().toLower() == QLatin1String("https"))
				QDesktopServices::openUrl(url);
		});
		connect(m_botCancel, &QPushButton::clicked, this, [this]() { m_broker->botCancelSignIn(); });
		connect(m_botSignOut, &QPushButton::clicked, this, [this]() {
			if (confirm(this, QStringLiteral("Sign out the bot account?"),
				    QStringLiteral("The bot's access is revoked and removed from the Windows Credential "
						   "Manager. Bot replies stop until it signs in again."),
				    QStringLiteral("Sign out bot"), true))
				m_broker->botSignOut();
		});
		connect(m_broker, &twitch::TwitchBroker::botStateChanged, this, [this]() { refreshBot(); });
		connect(m_broker, &twitch::TwitchBroker::botDeviceCode, this, [this]() { refreshBot(); });
		connect(m_broker, &twitch::TwitchBroker::botIdentityChanged, this, [this]() { refreshBot(); });
	}

	m_countdownTimer.setInterval(1000);
	connect(&m_countdownTimer, &QTimer::timeout, this, &TwitchAccountPanel::updateCountdown);

	connect(m_saveClientId, &QPushButton::clicked, this, [this]() {
		QString error;
		if (!saveClientIdFromField(&error))
			showError(this, QStringLiteral("Client ID not saved"), error);
	});
	connect(m_clientId, &QLineEdit::returnPressed, m_saveClientId, &QPushButton::click);
	connect(m_clientId, &QLineEdit::textChanged, this, [this]() { refresh(); });
	connect(m_signIn, &QPushButton::clicked, this, &TwitchAccountPanel::startSignIn);
	connect(m_openActivation, &QPushButton::clicked, this, &TwitchAccountPanel::openActivationPage);
	connect(m_copyCode, &QPushButton::clicked, this, [this]() {
		if (QClipboard *cb = QGuiApplication::clipboard())
			cb->setText(m_userCode->text());
	});
	connect(m_cancel, &QPushButton::clicked, this, [this]() { m_broker->cancelSignIn(); });
	connect(m_validate, &QPushButton::clicked, this, [this]() {
		m_validateHint->setText(QStringLiteral("Checking with Twitch…"));
		m_broker->validateNow();
	});
	connect(m_fetchKey, &QPushButton::clicked, this, [this]() {
		setStreamKeyStatus(QStringLiteral("Fetching the stream key from Twitch…"), QString());
		m_fetchKey->setEnabled(false);
		m_broker->fetchStreamKeyToStore();
	});
	connect(m_signOut, &QPushButton::clicked, this, &TwitchAccountPanel::confirmSignOut);
	connect(m_updatePermissions, &QPushButton::clicked, this, &TwitchAccountPanel::updatePermissions);

	connect(m_broker, &twitch::TwitchBroker::stateChanged, this, [this]() { refresh(); });
	connect(m_broker, &twitch::TwitchBroker::deviceCode, this, [this]() { refresh(); });
	connect(m_broker, &twitch::TwitchBroker::identityChanged, this, [this]() {
		if (m_broker->state() == ConnectionState::Connected)
			m_validateHint->setText(QStringLiteral("Checked with Twitch at %1.")
							.arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss"))));
		refresh();
	});
	connect(m_broker, &twitch::TwitchBroker::clientIdChanged, this, [this](const QString &id) {
		if (m_clientId->text().trimmed() != id)
			m_clientId->setText(id);
		refresh();
	});
	connect(m_broker, &twitch::TwitchBroker::accountChanged, this,
		[this](const QString &oldLogin, const QString &newLogin) {
			m_accountWarning->setText(
				QStringLiteral("You signed in as %1, a different Twitch account than before (%2). If this "
					       "is not the account you meant, sign out and sign in with the right one.")
					.arg(newLogin, oldLogin));
			m_accountWarning->show();
		});
	connect(m_broker, &twitch::TwitchBroker::streamKeyStored, this, [this]() {
		setStreamKeyStatus(QStringLiteral("Stream key saved to Windows Credential Manager."), QStringLiteral("ok"));
		refresh();
	});
	connect(m_broker, &twitch::TwitchBroker::streamKeyFailed, this, [this](const QString &error) {
		setStreamKeyStatus(QStringLiteral("Stream key not saved: %1").arg(error), QStringLiteral("error"));
		refresh();
	});

	refresh();
}

QStringList TwitchAccountPanel::selectedGroups() const
{
	QStringList keys;
	for (const GroupRow &g : m_groups)
		if (g.box->isChecked())
			keys << g.key;
	return keys;
}

void TwitchAccountPanel::setSelectedGroups(const QStringList &groupKeys)
{
	for (const GroupRow &g : m_groups)
		g.box->setChecked(groupKeys.contains(g.key));
}

bool TwitchAccountPanel::saveClientIdFromField(QString *error)
{
	const QString id = m_clientId->text().trimmed();
	static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9]{8,64}$"));
	if (!id.isEmpty() && !valid.match(id).hasMatch()) {
		if (error)
			*error = QStringLiteral("A Twitch Client ID is a string of letters and digits, as shown in the Twitch "
						"developer console.");
		return false;
	}
	const ConnectionState s = m_broker->state();
	if (id != m_broker->clientId() &&
	    (s == ConnectionState::Connected || s == ConnectionState::Refreshing || s == ConnectionState::AwaitingUser ||
	     s == ConnectionState::Authorizing)) {
		if (error)
			*error = QStringLiteral("Sign out of Twitch before changing the Client ID.");
		return false;
	}
	m_broker->setClientId(id);
	m_clientIdHint->setText(id.isEmpty() ? QStringLiteral("Client ID cleared.") : QStringLiteral("Client ID saved."));
	refresh();
	return true;
}

void TwitchAccountPanel::startSignIn()
{
	if (m_clientId->text().trimmed() != m_broker->clientId()) {
		QString error;
		if (!saveClientIdFromField(&error)) {
			showError(this, QStringLiteral("Cannot sign in"), error);
			return;
		}
	}
	if (m_broker->clientId().isEmpty()) {
		showError(this, QStringLiteral("Client ID needed"),
			  QStringLiteral("Enter the Client ID of your Twitch application first."));
		return;
	}
	m_accountWarning->hide();
	m_broker->signIn(selectedGroups());
}

void TwitchAccountPanel::openActivationPage()
{
	// Only on this explicit click; the URL came from Twitch's device response.
	const QUrl url(m_broker->auth()->verificationUri());
	const QString scheme = url.scheme().toLower();
	if (!url.isValid() || (scheme != QLatin1String("https") && scheme != QLatin1String("http")))
		return;
	QDesktopServices::openUrl(url);
}

void TwitchAccountPanel::confirmSignOut()
{
	if (!confirm(this, QStringLiteral("Sign out of Twitch?"),
		     QStringLiteral("Spindle Studio revokes its access token and removes the saved sign-in from the "
				    "Windows Credential Manager. Activity stops until you sign in again. A stream key "
				    "you already saved stays in Settings › Stream."),
		     QStringLiteral("Sign out"), true))
		return;
	m_broker->signOut();
}

void TwitchAccountPanel::setStreamKeyStatus(const QString &text, const QString &tone)
{
	m_streamKeyStatus->setText(text);
	setTone(m_streamKeyStatus, tone);
}

void TwitchAccountPanel::updateCountdown()
{
	const QDateTime expires = m_broker->auth()->deviceCodeExpiresAt();
	if (!expires.isValid()) {
		m_countdown->clear();
		return;
	}
	const qint64 left = std::max<qint64>(0, QDateTime::currentDateTimeUtc().secsTo(expires));
	m_countdown->setText(QStringLiteral("The code expires in %1:%2. This page updates by itself once you approve.")
				     .arg(left / 60)
				     .arg(left % 60, 2, 10, QLatin1Char('0')));
}

void TwitchAccountPanel::refresh()
{
	const ConnectionState s = m_broker->state();
	const QString detail = m_broker->stateDetail();
	const bool validated = m_broker->auth()->isValidated() && m_broker->auth()->hasToken();

	m_stateChip->setText(chipText(s));
	setTone(m_stateChip, chipTone(s));
	m_stateChip->setToolTip(detail);

	const bool showSignIn = s == ConnectionState::SignedOut || s == ConnectionState::NeedsClientId ||
				s == ConnectionState::Expired || (s == ConnectionState::Error && !validated);
	const bool showCode = s == ConnectionState::AwaitingUser;
	const bool showConnected = validated && (s == ConnectionState::Connected || s == ConnectionState::Refreshing ||
						 s == ConnectionState::Error);
	const bool showBusy = !showSignIn && !showCode && !showConnected;
	m_signedOutView->setVisible(showSignIn);
	m_codeView->setVisible(showCode);
	m_connectedView->setVisible(showConnected);
	m_busyView->setVisible(showBusy);

	const bool locked = s == ConnectionState::Connected || s == ConnectionState::Refreshing ||
			    s == ConnectionState::AwaitingUser || s == ConnectionState::Authorizing || validated;
	m_clientId->setReadOnly(locked);
	m_saveClientId->setEnabled(!locked && m_clientId->text().trimmed() != m_broker->clientId());
	const bool flowRunning = s == ConnectionState::AwaitingUser || s == ConnectionState::Authorizing;
	for (const GroupRow &g : m_groups)
		g.box->setEnabled(!flowRunning);
	if (locked)
		m_clientIdHint->setText(QStringLiteral("Sign out to change the Client ID."));
	else if (m_clientIdHint->text().startsWith(QLatin1String("Sign out")))
		m_clientIdHint->clear();

	if (showSignIn) {
		QString text = detail;
		QString tone;
		switch (s) {
		case ConnectionState::SignedOut:
			if (text.isEmpty())
				text = QStringLiteral("Not connected. Sign in to show your channel's activity in Spindle Studio.");
			break;
		case ConnectionState::NeedsClientId:
			tone = QStringLiteral("warn");
			break;
		case ConnectionState::Expired:
			tone = QStringLiteral("warn");
			break;
		case ConnectionState::Error:
			tone = QStringLiteral("error");
			break;
		default:
			break;
		}
		m_message->setText(text);
		setTone(m_message, tone);
		m_signIn->setText(s == ConnectionState::Expired ? QStringLiteral("Sign in again")
				  : s == ConnectionState::Error ? QStringLiteral("Try again")
								: QStringLiteral("Sign in with Twitch"));
		m_signIn->setEnabled(!m_clientId->text().trimmed().isEmpty());
	}

	if (showCode) {
		m_userCode->setText(m_broker->auth()->userCode());
		m_verificationUri->setText(m_broker->auth()->verificationUri());
		updateCountdown();
		if (!m_countdownTimer.isActive())
			m_countdownTimer.start();
	} else {
		m_countdownTimer.stop();
		m_userCode->clear();
		m_verificationUri->clear();
		m_countdown->clear();
	}

	if (showBusy)
		m_busyText->setText(detail.isEmpty() ? QStringLiteral("Working…") : detail);

	if (showConnected)
		refreshIdentity();
	refreshPermissions();
	refreshBot();
}

void TwitchAccountPanel::refreshPermissions()
{
	const bool signedIn = m_broker->auth()->isValidated() && m_broker->auth()->hasToken();
	const QStringList granted = signedIn ? m_broker->grantedGroups() : QStringList();
	for (const GroupRow &g : m_groups) {
		if (!signedIn) {
			g.status->clear();
			continue;
		}
		const bool has = granted.contains(g.key);
		g.status->setText(has ? QStringLiteral("Granted") : QStringLiteral("Not granted"));
		setTone(g.status, has ? QStringLiteral("ok") : QString());
	}
	const QStringList wanted = selectedGroups();
	QStringList a = wanted, b = granted;
	std::sort(a.begin(), a.end());
	std::sort(b.begin(), b.end());
	const bool differs = signedIn && a != b;
	m_updatePermissions->setVisible(signedIn);
	m_updatePermissions->setEnabled(differs && m_broker->state() == ConnectionState::Connected);
	m_permissionsHint->setText(differs ? QStringLiteral("Your choices differ from what Twitch granted. Update to "
							    "approve the new set on twitch.tv.")
					   : QStringLiteral("Raids and going live or offline need no permission."));
}

void TwitchAccountPanel::updatePermissions()
{
	const QStringList granted = m_broker->grantedGroups();
	const QStringList wanted = selectedGroups();
	QStringList added, removed;
	for (const twitch::FeatureGroup &g : twitch::featureGroups()) {
		if (wanted.contains(g.key) && !granted.contains(g.key))
			added << (g.write ? QStringLiteral("%1 (changes Twitch when you ask)").arg(g.title) : g.title);
		if (!wanted.contains(g.key) && granted.contains(g.key))
			removed << g.title;
	}
	QString text;
	if (!added.isEmpty())
		text += QStringLiteral("Add: %1.\n").arg(added.join(QStringLiteral(", ")));
	if (!removed.isEmpty())
		text += QStringLiteral("Drop: %1.\n").arg(removed.join(QStringLiteral(", ")));
	text += QStringLiteral("\nTwitch shows a new code to approve. Your current sign-in keeps working until you "
			       "approve, and stays if you cancel.");
	if (!confirm(this, QStringLiteral("Change Twitch permissions?"), text, QStringLiteral("Continue"), false))
		return;
	m_accountWarning->hide();
	m_broker->signIn(wanted);
}

void TwitchAccountPanel::refreshBot()
{
	const ConnectionState s = m_broker->botState();
	const twitch::TwitchIdentity bot = m_broker->botIdentity();
	const bool ready = m_broker->botReady();
	const bool awaiting = s == ConnectionState::AwaitingUser;
	const bool busy = s == ConnectionState::Authorizing || s == ConnectionState::Refreshing;
	m_botChip->setText(ready ? QStringLiteral("Ready") : awaiting ? QStringLiteral("Waiting for approval")
						  : busy    ? QStringLiteral("Checking…")
						  : s == ConnectionState::Error ? QStringLiteral("Problem")
										: QStringLiteral("Not signed in"));
	setTone(m_botChip, ready ? QStringLiteral("live") : s == ConnectionState::Error ? QStringLiteral("error")
							: awaiting || busy ? QStringLiteral("accent")
									   : QString());
	QString text;
	if (ready)
		text = QStringLiteral("Signed in as %1 (@%2). It can send chat only.")
			       .arg(bot.displayName.isEmpty() ? bot.login : bot.displayName, bot.login);
	else if (awaiting)
		text = QStringLiteral("On twitch.tv, sign in as the bot account and enter this code:");
	else if (!m_broker->botStateDetail().isEmpty() && s != ConnectionState::SignedOut)
		text = m_broker->botStateDetail();
	else
		text = QStringLiteral("No bot account. Automation replies can only be previewed until one signs in.");
	m_botText->setText(text);
	setTone(m_botText, s == ConnectionState::Error ? QStringLiteral("error") : QString());
	m_botCode->setVisible(awaiting);
	m_botCode->setText(awaiting ? m_broker->botAuth()->userCode() : QString());
	m_botOpen->setVisible(awaiting);
	m_botCancel->setVisible(awaiting || busy);
	m_botSignIn->setVisible(!ready && !awaiting && !busy);
	m_botSignIn->setEnabled(m_broker->state() == ConnectionState::Connected);
	m_botSignOut->setVisible(ready || (m_broker->botAuth()->hasToken() && !awaiting));
}

void TwitchAccountPanel::refreshIdentity()
{
	const twitch::TwitchIdentity id = m_broker->identity();
	const QString shown = id.displayName.isEmpty() ? id.login : id.displayName;
	m_displayName->setText(shown);
	m_login->setText(id.login.isEmpty() ? QString() : QStringLiteral("@%1").arg(id.login));
	const qreal dpr = devicePixelRatio();
	m_avatar->setPixmap(avatarPixmap(shown, 44, dpr > 0 ? dpr : 1.0));

	QStringList granted;
	for (const QString &scope : id.scopes)
		granted << twitch::describeScope(scope);
	m_scopes->setText(granted.isEmpty()
				  ? QStringLiteral("Permissions: none beyond raids and live/offline.")
				  : QStringLiteral("Permissions: %1.").arg(granted.join(QStringLiteral(" · "))));

	const ConnectionState s = m_broker->state();
	if (s == ConnectionState::Refreshing)
		m_expiry->setText(QStringLiteral("Renewing the access token…"));
	else if (s == ConnectionState::Error)
		m_expiry->setText(m_broker->stateDetail());
	else if (id.expiresAt.isValid())
		m_expiry->setText(QStringLiteral("The access token renews automatically before it expires (the current one "
						 "is valid until %1).")
					  .arg(id.expiresAt.toLocalTime().toString(QStringLiteral("HH:mm"))));
	else
		m_expiry->setText(QStringLiteral("Twitch reported no expiry for this access token."));
	setTone(m_expiry, s == ConnectionState::Error ? QStringLiteral("error") : QString());

	const bool keyScope = id.scopes.contains(QStringLiteral("channel:read:stream_key"));
	m_fetchKey->setEnabled(keyScope && s == ConnectionState::Connected && !m_broker->streamKeyRequestRunning());
	if (!keyScope)
		m_fetchKey->setToolTip(QStringLiteral("Sign out and sign in again with Stream key enabled to use this."));
	m_validate->setEnabled(s == ConnectionState::Connected || s == ConnectionState::Error);
}

} // namespace spindle::ui
