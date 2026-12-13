// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/Log.hpp"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

#include <util/base.h>

#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>

#include <Windows.h>

namespace spindle::log {

namespace {

constexpr int kMaxFiles = 10;
constexpr long long kMaxBytes = 32LL * 1024 * 1024; // bounded: never grow without limit

std::mutex g_mutex;
FILE *g_file = nullptr;
long long g_written = 0;
bool g_capped = false;
QString g_path;
QtMessageHandler g_prevQt = nullptr;

// Registered secrets. Guarded by g_secretMutex (not g_mutex) so redact() can be
// used from UI code without touching the file lock.
std::mutex g_secretMutex;
QSet<QString> g_secrets;

QString scrub(const QString &in)
{
	QString out = in;
	{
		std::lock_guard<std::mutex> lock(g_secretMutex);
		for (const QString &s : g_secrets)
			out.replace(s, QStringLiteral("[redacted]"));
	}
	// Shapes that must never be written even if nobody registered them:
	// Twitch stream keys, "oauth:" chat tokens, bearer/authorization values
	// and token-like query or JSON parameters.
	static const QRegularExpression patterns[] = {
		QRegularExpression(QStringLiteral("live_[0-9]+_[A-Za-z0-9]{8,}")),
		QRegularExpression(QStringLiteral("oauth:[A-Za-z0-9]{8,}"), QRegularExpression::CaseInsensitiveOption),
		QRegularExpression(QStringLiteral("(Bearer|OAuth)\\s+[A-Za-z0-9._~+/=-]{8,}"),
				   QRegularExpression::CaseInsensitiveOption),
		QRegularExpression(QStringLiteral("((access|refresh)_token|device_code|client_secret|stream_key|\"key\")"
						  "([\"']?\\s*[:=]\\s*[\"']?)[A-Za-z0-9._~+/=-]{6,}"),
				   QRegularExpression::CaseInsensitiveOption),
	};
	out.replace(patterns[0], QStringLiteral("[redacted-stream-key]"));
	out.replace(patterns[1], QStringLiteral("oauth:[redacted]"));
	out.replace(patterns[2], QStringLiteral("\\1 [redacted]"));
	out.replace(patterns[3], QStringLiteral("\\1\\3[redacted]"));
	return out;
}

const char *levelName(int level)
{
	switch (level) {
	case LOG_ERROR:
		return "error";
	case LOG_WARNING:
		return "warning";
	case LOG_INFO:
		return "info";
	default:
		return "debug";
	}
}

void writeLine(int level, const char *msg)
{
#ifndef _DEBUG
	if (level > LOG_INFO)
		return;
#endif
	const QByteArray ts = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz")).toUtf8();

	std::lock_guard<std::mutex> lock(g_mutex);
	if (!g_file)
		return;
	if (g_written >= kMaxBytes) {
		if (!g_capped) {
			fputs("--- log size limit reached; further messages dropped ---\n", g_file);
			fflush(g_file);
			g_capped = true;
		}
		return;
	}
	const QByteArray clean = scrub(QString::fromUtf8(msg)).toUtf8();
	const int n = fprintf(g_file, "%s [%s] %s\n", ts.constData(), levelName(level), clean.constData());
	if (n > 0)
		g_written += n;
	// Every line is flushed: the log has to survive a crash, and the volume
	// is low once the engine has started.
	fflush(g_file);
}

void obsLogHandler(int level, const char *format, va_list args, void *)
{
	char buf[8192];
	va_list copy;
	va_copy(copy, args);
	vsnprintf(buf, sizeof(buf), format, copy);
	va_end(copy);

#ifdef _DEBUG
	OutputDebugStringA(buf);
	OutputDebugStringA("\n");
#endif
	writeLine(level, buf);
}

void qtHandler(QtMsgType type, const QMessageLogContext &, const QString &msg)
{
	int level = LOG_INFO;
	switch (type) {
	case QtDebugMsg:
		level = LOG_DEBUG;
		break;
	case QtInfoMsg:
		level = LOG_INFO;
		break;
	case QtWarningMsg:
		level = LOG_WARNING;
		break;
	case QtCriticalMsg:
	case QtFatalMsg:
		level = LOG_ERROR;
		break;
	}
	const QByteArray utf8 = QStringLiteral("[qt] %1").arg(msg).toUtf8();
	writeLine(level, utf8.constData());
}

void pruneOldLogs(const QString &dir)
{
	QDir d(dir);
	const QFileInfoList files = d.entryInfoList({QStringLiteral("spindle-*.txt")}, QDir::Files, QDir::Time);
	for (int i = kMaxFiles - 1; i < files.size(); ++i)
		QFile::remove(files[i].absoluteFilePath());
}

void vlog(int level, const char *fmt, va_list args)
{
	blogva(level, fmt, args);
}

} // namespace

void install(const QString &logsDir)
{
	pruneOldLogs(logsDir);
	const QString name =
		QStringLiteral("spindle-%1.txt").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH-mm-ss")));
	g_path = QDir(logsDir).filePath(name);

	{
		std::lock_guard<std::mutex> lock(g_mutex);
		g_file = _wfopen(reinterpret_cast<const wchar_t *>(g_path.utf16()), L"wb");
		g_written = 0;
		g_capped = false;
	}

	base_set_log_handler(obsLogHandler, nullptr);
	g_prevQt = qInstallMessageHandler(qtHandler);
}

void uninstall()
{
	qInstallMessageHandler(g_prevQt);
	std::lock_guard<std::mutex> lock(g_mutex);
	if (g_file) {
		fclose(g_file);
		g_file = nullptr;
	}
}

QString currentLogFile()
{
	return g_path;
}

void info(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	vlog(LOG_INFO, fmt, args);
	va_end(args);
}

void warn(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	vlog(LOG_WARNING, fmt, args);
	va_end(args);
}

void error(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	vlog(LOG_ERROR, fmt, args);
	va_end(args);
}

void registerSecret(const QString &secret)
{
	if (secret.size() < 6)
		return;
	std::lock_guard<std::mutex> lock(g_secretMutex);
	g_secrets.insert(secret);
}

void forgetSecret(const QString &secret)
{
	std::lock_guard<std::mutex> lock(g_secretMutex);
	g_secrets.remove(secret);
}

QString redact(const QString &text)
{
	return scrub(text);
}

} // namespace spindle::log
