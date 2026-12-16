// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/SecretStore.hpp"

#include "core/Log.hpp"

#include <QMutex>
#include <QMutexLocker>

#include <Windows.h>
#include <wincred.h>

namespace spindle::secrets {

namespace {
QMutex g_mutex;
QString g_namespace = QStringLiteral("Vatari/Spindle Studio");

QString lastErrorText(DWORD code)
{
	wchar_t *buf = nullptr;
	FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
		       nullptr, code, 0, reinterpret_cast<wchar_t *>(&buf), 0, nullptr);
	QString text = buf ? QString::fromWCharArray(buf).trimmed() : QString();
	if (buf)
		LocalFree(buf);
	return text.isEmpty() ? QStringLiteral("Windows error %1").arg(code) : text;
}
} // namespace

void setNamespace(const QString &ns)
{
	QMutexLocker lock(&g_mutex);
	g_namespace = ns;
}

void wipe(QString &value)
{
	if (!value.isEmpty() && value.isDetached())
		SecureZeroMemory(value.data(), static_cast<SIZE_T>(value.size()) * sizeof(QChar));
	value.clear();
}

void wipe(QByteArray &value)
{
	if (!value.isEmpty() && value.isDetached())
		SecureZeroMemory(value.data(), static_cast<SIZE_T>(value.size()));
	value.clear();
}

QString targetName(const QString &name)
{
	QMutexLocker lock(&g_mutex);
	return g_namespace + QLatin1Char('/') + name;
}

bool write(const QString &name, const QByteArray &value, QString *error)
{
	if (value.isEmpty()) {
		if (error)
			*error = QStringLiteral("Refusing to store an empty secret.");
		return false;
	}
	if (value.size() > CRED_MAX_CREDENTIAL_BLOB_SIZE) {
		if (error)
			*error = QStringLiteral("The secret is too large for the Windows Credential Manager.");
		return false;
	}
	const std::wstring target = targetName(name).toStdWString();
	const std::wstring user = QStringLiteral("Spindle Studio").toStdWString();

	CREDENTIALW cred = {};
	cred.Type = CRED_TYPE_GENERIC;
	cred.TargetName = const_cast<wchar_t *>(target.c_str());
	cred.CredentialBlobSize = DWORD(value.size());
	cred.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char *>(value.constData()));
	// LOCAL_MACHINE: stays on this PC, never roams with the Windows profile.
	cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
	cred.UserName = const_cast<wchar_t *>(user.c_str());
	if (!CredWriteW(&cred, 0)) {
		const DWORD code = GetLastError();
		if (error)
			*error = QStringLiteral("The Windows Credential Manager refused the secret: %1").arg(lastErrorText(code));
		log::error("[secrets] could not store %s (Windows error %lu)", name.toUtf8().constData(), code);
		return false;
	}
	log::registerSecret(QString::fromUtf8(value));
	log::info("[secrets] stored %s in the Windows Credential Manager", name.toUtf8().constData());
	return true;
}

std::optional<QByteArray> read(const QString &name, QString *error)
{
	const std::wstring target = targetName(name).toStdWString();
	PCREDENTIALW cred = nullptr;
	if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &cred)) {
		const DWORD code = GetLastError();
		if (code != ERROR_NOT_FOUND) {
			if (error)
				*error = QStringLiteral("The Windows Credential Manager could not read the secret: %1")
						 .arg(lastErrorText(code));
			log::error("[secrets] could not read %s (Windows error %lu)", name.toUtf8().constData(), code);
		}
		return std::nullopt;
	}
	QByteArray value(reinterpret_cast<const char *>(cred->CredentialBlob), int(cred->CredentialBlobSize));
	SecureZeroMemory(cred->CredentialBlob, cred->CredentialBlobSize);
	CredFree(cred);
	if (!value.isEmpty())
		log::registerSecret(QString::fromUtf8(value));
	return value;
}

bool exists(const QString &name)
{
	const std::wstring target = targetName(name).toStdWString();
	PCREDENTIALW cred = nullptr;
	if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &cred))
		return false;
	SecureZeroMemory(cred->CredentialBlob, cred->CredentialBlobSize);
	CredFree(cred);
	return true;
}

bool remove(const QString &name, QString *error)
{
	const std::wstring target = targetName(name).toStdWString();
	if (!CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0)) {
		const DWORD code = GetLastError();
		if (code == ERROR_NOT_FOUND)
			return true;
		if (error)
			*error = QStringLiteral("The Windows Credential Manager could not remove the secret: %1")
					 .arg(lastErrorText(code));
		return false;
	}
	log::info("[secrets] removed %s from the Windows Credential Manager", name.toUtf8().constData());
	return true;
}

} // namespace spindle::secrets
