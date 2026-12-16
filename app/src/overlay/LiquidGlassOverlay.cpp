// SPDX-License-Identifier: GPL-2.0-or-later
#include "overlay/LiquidGlassOverlay.hpp"

#include "app/Studio.hpp"
#include "chat/ChatAssets.hpp"
#include "chat/ChatService.hpp"
#include "core/JsonStore.hpp"
#include "core/Log.hpp"
#include "core/Paths.hpp"
#include "engine/BroadcastEngine.hpp"
#include "events/EventBus.hpp"
#include "events/TestEvents.hpp"
#include "twitch/TwitchBroker.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>

namespace spindle::overlay {

using events::BusEvent;
using events::Kind;

namespace {

LiquidGlassOverlay *g_instance = nullptr;

constexpr qint64 kAvatarWaitMs = 1500;
// Above this many lines waiting for a profile picture, none waits any longer and
// the queue drains at once, so it never holds more than a burst's worth.
constexpr size_t kMaxQueue = 300;
constexpr int kMaxTextCodePoints = 500;
// Delivery to the pages. obs-browser's javascript_event is one way and a page
// that is still loading drops events, so every event is numbered (gen, seq)
// and a snapshot of what should be on screen follows anything that can
// (re)load a page: at these delays, and on a slow heartbeat for reloads
// Studio cannot see. The bridge applies each event once.
constexpr size_t kShownMax = 64;              // messages kept per stream of pages
constexpr qint64 kMinReplayMs = 1500;         // a message about to fade is not shown again
constexpr qsizetype kMaxSyncBytes = 192 * 1024; // obs-browser events are limited to 256 KiB
constexpr int kSyncDelaysMs[] = {150, 500, 1000, 1600, 2400, 4000, 8000};
constexpr int kSyncHeartbeatMs = 20000;
// The owner's folder is looked at (sizes and times) at most this often and
// hashed again when they change, or at least this often.
constexpr qint64 kSourceCheckMs = 5000;
constexpr qint64 kSourceRehashMs = 5 * 60 * 1000;
constexpr const char *kStore = "chat-overlay";
constexpr const char *kTypeId = "browser_source";

struct CopyRule {
	const char *name;
	bool required;
	qint64 maxBytes;
};

// The only files Studio copies from the owner's folder. index.html is read
// to generate index-studio.html; twitch-auth.js, dev/ and tools/ are never
// read or copied.
const CopyRule kFiles[] = {
	{"index.html", true, 256 * 1024},     {"script.js", true, 4 * 1024 * 1024},
	{"config.js", true, 512 * 1024},      {"styles.css", true, 2 * 1024 * 1024},
	{"badges.js", false, 4 * 1024 * 1024},
};
constexpr int kMaxFonts = 24;
constexpr qint64 kMaxFontBytes = 16 * 1024 * 1024;

const char *kCsp = "default-src 'none'; script-src 'self'; style-src 'self' 'unsafe-inline'; "
		   "font-src 'self' data:; img-src 'self' data: https://static-cdn.jtvnw.net https://cdn.7tv.app; "
		   "connect-src 'none'; media-src 'none'; object-src 'none'; frame-src 'none'; worker-src 'none'; "
		   "base-uri 'none'; form-action 'none'";

QString defaultCss()
{
	return QStringLiteral("body { background-color: rgba(0, 0, 0, 0); margin: 0px auto; overflow: hidden; }");
}

bool isFontFile(const QString &name)
{
	static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9 ._-]{1,80}\\.(ttf|otf|woff|woff2|txt)$"),
					   QRegularExpression::CaseInsensitiveOption);
	return re.match(name).hasMatch();
}

// Files to copy (relative path -> bytes), read once so the hash and the copy
// always describe the same bytes.
struct Collected {
	QMap<QString, QByteArray> files;
	LgSourceCheck check;
};

QString transformIndex(const QString &html, QString *error);

bool cancelled(const std::atomic_bool *cancel)
{
	return cancel && cancel->load();
}

Collected collect(const QString &folder, const std::atomic_bool *cancel = nullptr)
{
	Collected c;
	QDir dir(folder);
	if (folder.trimmed().isEmpty() || !dir.exists()) {
		c.check.problem = QStringLiteral("The overlay folder was not found.");
		return c;
	}
	for (const CopyRule &rule : kFiles) {
		if (cancelled(cancel)) {
			c.check.problem = QStringLiteral("Stopped.");
			return c;
		}
		const QString name = QString::fromLatin1(rule.name);
		const QFileInfo fi(dir.filePath(name));
		if (!fi.isFile()) {
			if (rule.required) {
				c.check.problem = QStringLiteral("%1 is missing from the folder.").arg(name);
				return c;
			}
			continue;
		}
		if (fi.size() > rule.maxBytes) {
			c.check.problem = QStringLiteral("%1 is larger than a Liquid Glass file should be.").arg(name);
			return c;
		}
		QFile f(fi.absoluteFilePath());
		if (!f.open(QIODevice::ReadOnly)) {
			c.check.problem = QStringLiteral("%1 could not be read.").arg(name);
			return c;
		}
		c.files.insert(name, f.read(rule.maxBytes + 1));
	}
	const QString script = QString::fromUtf8(c.files.value(QStringLiteral("script.js")));
	if (!script.contains(QStringLiteral("window.LiquidGlassChat")) || !script.contains(QStringLiteral("pushMessage"))) {
		c.check.problem = QStringLiteral("This folder does not contain Liquid Glass Messages.");
		return c;
	}
	static const QRegularExpression versionRe(QStringLiteral("version:\\s*'([0-9][0-9A-Za-z.-]{0,15})'"));
	const auto vm = versionRe.match(script);
	c.check.version = vm.hasMatch() ? vm.captured(1) : QStringLiteral("unknown");
	QString why;
	if (transformIndex(QString::fromUtf8(c.files.value(QStringLiteral("index.html"))), &why).isEmpty()) {
		c.check.problem = why;
		return c;
	}
	const QDir fonts(dir.filePath(QStringLiteral("fonts")));
	if (fonts.exists()) {
		int count = 0;
		for (const QFileInfo &fi : fonts.entryInfoList(QDir::Files, QDir::Name)) {
			if (cancelled(cancel)) {
				c.check.problem = QStringLiteral("Stopped.");
				return c;
			}
			if (!isFontFile(fi.fileName()) || fi.size() > kMaxFontBytes)
				continue;
			if (++count > kMaxFonts)
				break;
			QFile f(fi.absoluteFilePath());
			if (f.open(QIODevice::ReadOnly))
				c.files.insert(QStringLiteral("fonts/") + fi.fileName(), f.read(kMaxFontBytes + 1));
		}
	}
	QCryptographicHash hash(QCryptographicHash::Sha256);
	for (auto it = c.files.cbegin(); it != c.files.cend(); ++it) {
		hash.addData(it.key().toUtf8());
		hash.addData(QByteArray(1, '\0'));
		hash.addData(it.value());
		hash.addData(QByteArray(1, '\0'));
	}
	c.check.hash = QString::fromLatin1(hash.result().toHex());
	c.check.ok = true;
	return c;
}

// Index just past the '>' that ends the tag starting at `from` (its '<'),
// with quoted attribute values respected; -1 when the tag never ends.
qsizetype tagEnd(const QString &s, qsizetype from)
{
	QChar quote;
	bool afterEquals = false;
	for (qsizetype i = from + 1; i < s.size(); ++i) {
		const QChar c = s.at(i);
		if (!quote.isNull()) {
			if (c == quote)
				quote = QChar();
			continue;
		}
		if (c == QLatin1Char('>'))
			return i + 1;
		if (c == QLatin1Char('=')) {
			afterEquals = true;
		} else if (afterEquals && (c == QLatin1Char('"') || c == QLatin1Char('\''))) {
			quote = c;
			afterEquals = false;
		} else if (!c.isSpace()) {
			afterEquals = false;
		}
	}
	return -1;
}

// Lower-case name of the tag in `tag` ("<name ..." or "</name ...").
QString tagName(const QString &tag)
{
	qsizetype i = tag.startsWith(QLatin1String("</")) ? 2 : 1;
	const qsizetype start = i;
	while (i < tag.size() && !tag.at(i).isSpace() && tag.at(i) != QLatin1Char('/') && tag.at(i) != QLatin1Char('>'))
		++i;
	return tag.mid(start, i - start).toLower();
}

// Attributes of a start tag, names in lower case. As in HTML, the first of a
// repeated name wins.
QHash<QString, QString> tagAttributes(const QString &tag)
{
	static const QRegularExpression attrRe(
		QStringLiteral("([^\\s\"'>/=]+)(?:\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)'|([^\\s\"'=<>`]+)))?"));
	QHash<QString, QString> out;
	qsizetype i = 1;
	while (i < tag.size() && !tag.at(i).isSpace() && tag.at(i) != QLatin1Char('/') && tag.at(i) != QLatin1Char('>'))
		++i;
	const QString attrs = tag.mid(i, tag.endsWith(QLatin1Char('>')) ? tag.size() - i - 1 : -1);
	auto it = attrRe.globalMatch(attrs);
	while (it.hasNext()) {
		const QRegularExpressionMatch m = it.next();
		const QString name = m.captured(1).toLower();
		if (out.contains(name))
			continue;
		QString value;
		for (int g = 2; g <= 4; ++g)
			if (m.capturedStart(g) >= 0) {
				value = m.captured(g);
				break;
			}
		out.insert(name, value);
	}
	return out;
}

// index.html -> index-studio.html: keep the markup and the overlay's own
// scripts, leave out twitch-auth.js, add the policy, the generated look,
// the guard and the bridge. Anything unexpected is refused, not guessed.
//
// The page is read the way a browser tokenizes it, so a tag inside a
// comment, or inside the text of <script>, <style>, <title> and the like, is
// neither refused nor taken for a real one. Comments are left out of the
// copy. The policy goes right after the real <head>, before any script.
QString transformIndex(const QString &html, QString *error)
{
	// Elements whose content is text, not markup, up to their end tag.
	static const QStringList kRawText{QStringLiteral("script"),   QStringLiteral("style"),
					  QStringLiteral("textarea"), QStringLiteral("title"),
					  QStringLiteral("xmp"),      QStringLiteral("iframe"),
					  QStringLiteral("noembed"),  QStringLiteral("noframes"),
					  QStringLiteral("noscript")};
	auto fail = [error](const QString &why) {
		*error = why;
		return QString();
	};
	QString out;
	out.reserve(html.size() + 1024);
	qsizetype headEnd = -1, firstScript = -1;
	bool sawConfig = false, sawScript = false;
	const qsizetype n = html.size();
	qsizetype i = 0;
	// Text or an element before the first <head> makes the browser open the
	// head (or the body) on its own; the <head> tag that follows is then
	// ignored and the CSP placed after it could end up outside the head,
	// where Chromium ignores it. Such a page is refused (MUS-5).
	const QString beforeHead =
		QStringLiteral("The overlay page has content before its <head>, which the copy does not support.");
	// Only HTML's own white space (tab, line feed, form feed, carriage
	// return, space) is skipped there; QString::trimmed() would also skip
	// Unicode spaces, which HTML treats as text that opens the body. A byte
	// order mark at the very start is dropped by the browser's decoder.
	auto onlyHtmlSpace = [&html](qsizetype from, qsizetype to) {
		for (qsizetype k = from; k < to; ++k) {
			const char16_t ch = html.at(k).unicode();
			if (ch == u'\t' || ch == u'\n' || ch == u'\f' || ch == u'\r' || ch == u' ')
				continue;
			if (k == 0 && ch == 0xFEFF)
				continue;
			return false;
		}
		return true;
	};
	while (i < n) {
		const qsizetype lt = html.indexOf(QLatin1Char('<'), i);
		if (lt < 0) {
			if (headEnd < 0 && !onlyHtmlSpace(i, n))
				return fail(beforeHead);
			out += QStringView(html).mid(i);
			break;
		}
		if (headEnd < 0 && !onlyHtmlSpace(i, lt))
			return fail(beforeHead);
		out += QStringView(html).mid(i, lt - i);
		const QStringView rest = QStringView(html).mid(lt);
		if (rest.startsWith(u"<!--")) {
			qsizetype end = -1;
			if (rest.mid(4).startsWith(u">")) {
				end = lt + 5; // "<!-->"
			} else if (rest.mid(4).startsWith(u"->")) {
				end = lt + 6; // "<!--->"
			} else {
				const qsizetype a = html.indexOf(QStringLiteral("-->"), lt + 4);
				const qsizetype b = html.indexOf(QStringLiteral("--!>"), lt + 4);
				if (a >= 0 && (b < 0 || a < b))
					end = a + 3;
				else if (b >= 0)
					end = b + 4;
			}
			if (end < 0)
				return fail(QStringLiteral("The overlay page has a comment that is never closed."));
			i = end;
			continue;
		}
		const bool endTag = rest.startsWith(u"</");
		// An end tag before the head (</br>, </body>, </html> and the like)
		// also makes the browser open the head and body on its own.
		if (endTag && headEnd < 0)
			return fail(beforeHead);
		if (rest.startsWith(u"<!") || rest.startsWith(u"<?") ||
		    (endTag && (rest.size() < 3 || !rest.at(2).isLetter()))) {
			// A doctype is kept; any other "<!", "<?" or "</" not followed by
			// a letter is a bogus comment up to the next '>'.
			const qsizetype gt = html.indexOf(QLatin1Char('>'), lt + 1);
			if (gt < 0)
				return fail(QStringLiteral("The overlay page ends inside a tag."));
			if (rest.startsWith(u"<!doctype", Qt::CaseInsensitive))
				out += QStringView(html).mid(lt, gt + 1 - lt);
			i = gt + 1;
			continue;
		}
		if (rest.size() < 2 || !(endTag || rest.at(1).isLetter())) {
			if (headEnd < 0)
				return fail(beforeHead);
			out += QLatin1Char('<'); // a '<' in text
			i = lt + 1;
			continue;
		}
		const qsizetype end = tagEnd(html, lt);
		if (end < 0)
			return fail(QStringLiteral("The overlay page ends inside a tag."));
		const QString tag = html.mid(lt, end - lt);
		const QString name = tagName(tag);
		// Scripts before the head keep their own, clearer message below.
		if (!endTag && headEnd < 0 && name != QLatin1String("html") && name != QLatin1String("head") &&
		    name != QLatin1String("script"))
			return fail(beforeHead);
		if (endTag) {
			out += tag;
			i = end;
			continue;
		}
		if (name == QLatin1String("base"))
			return fail(QStringLiteral("The overlay page sets a <base> address, which the copy does not support."));
		if (name == QLatin1String("plaintext"))
			return fail(QStringLiteral("The overlay page uses <plaintext>, which the copy does not support."));
		if (name == QLatin1String("meta") &&
		    tagAttributes(tag).value(QStringLiteral("http-equiv")).trimmed().compare(QLatin1String("refresh"),
											  Qt::CaseInsensitive) == 0)
			return fail(QStringLiteral("The overlay page sends the browser to another address (a refresh "
						   "tag), which the copy does not support."));
		if (name == QLatin1String("head")) {
			out += tag;
			if (headEnd < 0)
				headEnd = out.size();
			i = end;
			continue;
		}
		if (!kRawText.contains(name)) {
			out += tag;
			i = end;
			continue;
		}
		// Raw text: up to "</name" followed by a space, '/' or '>'.
		const QRegularExpression closeRe(QStringLiteral("</%1(?=[\\s/>])").arg(name),
						 QRegularExpression::CaseInsensitiveOption);
		const QRegularExpressionMatch close = closeRe.match(html, end);
		const qsizetype closeEnd = close.hasMatch() ? tagEnd(html, close.capturedStart()) : -1;
		if (closeEnd < 0)
			return fail(QStringLiteral("The overlay page has a <%1> element that is never closed.").arg(name));
		i = closeEnd;
		if (name != QLatin1String("script")) {
			out += QStringView(html).mid(lt, closeEnd - lt);
			continue;
		}
		const QHash<QString, QString> attrs = tagAttributes(tag);
		if (!attrs.contains(QStringLiteral("src"))) {
			if (html.mid(end, close.capturedStart() - end).trimmed().isEmpty())
				continue;
			return fail(QStringLiteral("The overlay page has an inline script, which the copy cannot run."));
		}
		const QString src = attrs.value(QStringLiteral("src")).trimmed();
		if (src == QLatin1String("twitch-auth.js"))
			continue; // holds a token: never part of the copy
		if (firstScript < 0)
			firstScript = out.size();
		if (src == QLatin1String("badges.js")) {
			out += QStringLiteral("<script src=\"badges.js\"></script>");
		} else if (src == QLatin1String("config.js")) {
			if (sawScript)
				return fail(QStringLiteral("The overlay page loads script.js before config.js."));
			sawConfig = true;
			out += QStringLiteral("<script src=\"config.js\"></script>\n"
					      "  <script src=\"studio-config.js\"></script>\n"
					      "  <script src=\"studio-guard.js\"></script>");
		} else if (src == QLatin1String("script.js")) {
			sawScript = true;
			out += QStringLiteral("<script src=\"script.js\"></script>\n"
					      "  <script src=\"studio-bridge.js\"></script>");
		} else {
			return fail(QStringLiteral("The overlay page loads a script Studio does not copy (%1).")
					    .arg(QFileInfo(src).fileName().left(60)));
		}
	}
	if (!sawConfig || !sawScript)
		return fail(QStringLiteral("The overlay page does not load config.js and script.js."));
	if (headEnd < 0)
		return fail(QStringLiteral("The overlay page has no <head>."));
	if (firstScript >= 0 && firstScript < headEnd)
		return fail(QStringLiteral("The overlay page loads a script before its <head>."));
	out.insert(headEnd, QStringLiteral("\n  <!-- Generated by Spindle Studio from your overlay's index.html. "
					   "Edit your own overlay folder, not this copy. -->\n"
					   "  <meta http-equiv=\"Content-Security-Policy\" content=\"%1\">")
				    .arg(QString::fromLatin1(kCsp)));
	return out;
}

bool writeAtomic(const QString &path, const QByteArray &bytes, QString *error)
{
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit()) {
		*error = QStringLiteral("Could not write %1.").arg(QFileInfo(path).fileName());
		return false;
	}
	return true;
}

QByteArray resource(const QString &path)
{
	QFile f(path);
	return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

QByteArray lookFileBytes(const QJsonObject &look)
{
	return "/* Generated by Spindle Studio: the look chosen in Studio. Replaced on every change. */\n"
	       "window.SPINDLE_LGM_LOOK = " +
	       QJsonDocument(look).toJson(QJsonDocument::Compact) + ";\n";
}

// Names, sizes and times of the files Studio copies: a cheap test of whether
// the folder may have changed since it was last hashed.
QString folderSignature(const QString &folder)
{
	QDir dir(folder);
	if (folder.trimmed().isEmpty() || !dir.exists())
		return {};
	QStringList parts;
	auto add = [&parts](const QFileInfo &fi, const QString &name) {
		parts << (fi.isFile() ? QStringLiteral("%1|%2|%3")
						.arg(name)
						.arg(fi.size())
						.arg(fi.lastModified().toMSecsSinceEpoch())
				      : name + QStringLiteral("|-"));
	};
	for (const CopyRule &rule : kFiles) {
		const QString name = QString::fromLatin1(rule.name);
		add(QFileInfo(dir.filePath(name)), name);
	}
	const QDir fonts(dir.filePath(QStringLiteral("fonts")));
	if (fonts.exists())
		for (const QFileInfo &fi : fonts.entryInfoList(QDir::Files, QDir::Name))
			add(fi, QStringLiteral("fonts/") + fi.fileName());
	return parts.join(QLatin1Char('\n'));
}

// On the worker thread: reads the owner's folder once, then writes the copy
// (the files, the generated page, the guard, the bridge and the look) into
// copyDir and removes files of an earlier copy.
LiquidGlassOverlay::CopyResult writeCopyFiles(const QString &folder, const QString &copyDir, const QJsonObject &look,
					      const std::atomic_bool *cancel)
{
	LiquidGlassOverlay::CopyResult r;
	r.signature = folderSignature(folder);
	const Collected c = collect(folder, cancel);
	r.check = c.check;
	if (!c.check.ok) {
		r.error = c.check.problem;
		return r;
	}
	QDir dir(copyDir);
	if (!dir.mkpath(QStringLiteral(".")) || !dir.mkpath(QStringLiteral("fonts"))) {
		r.error = QStringLiteral("Could not create the overlay copy folder.");
		return r;
	}
	QSet<QString> written;
	for (auto it = c.files.cbegin(); it != c.files.cend(); ++it) {
		if (cancelled(cancel)) {
			r.error = QStringLiteral("Stopped.");
			return r;
		}
		if (it.key() == QLatin1String("index.html"))
			continue;
		if (!writeAtomic(dir.filePath(it.key()), it.value(), &r.error))
			return r;
		written.insert(it.key());
	}
	const QString page = transformIndex(QString::fromUtf8(c.files.value(QStringLiteral("index.html"))), &r.error);
	if (page.isEmpty())
		return r;
	const QByteArray guard = resource(QStringLiteral(":/res/overlay/lgm-studio-guard.js"));
	const QByteArray bridge = resource(QStringLiteral(":/res/overlay/lgm-studio-bridge.js"));
	if (guard.isEmpty() || bridge.isEmpty()) {
		r.error = QStringLiteral("Studio's overlay bridge is missing from this build.");
		return r;
	}
	const QByteArray readme =
		"This folder is generated by Spindle Studio from your Liquid Glass overlay folder.\r\n"
		"Studio replaces it when you choose Update copy. Edit your own overlay folder instead.\r\n"
		"twitch-auth.js, dev/ and tools/ are never copied. The page cannot connect to the network;\r\n"
		"chat comes from Studio's Twitch connection.\r\n";
	if (!writeAtomic(dir.filePath(QStringLiteral("index-studio.html")), page.toUtf8(), &r.error) ||
	    !writeAtomic(dir.filePath(QStringLiteral("studio-guard.js")), guard, &r.error) ||
	    !writeAtomic(dir.filePath(QStringLiteral("studio-bridge.js")), bridge, &r.error) ||
	    !writeAtomic(dir.filePath(QStringLiteral("README.txt")), readme, &r.error) ||
	    !writeAtomic(dir.filePath(QStringLiteral("studio-config.js")), lookFileBytes(look), &r.error))
		return r;
	written << QStringLiteral("index-studio.html") << QStringLiteral("studio-guard.js")
		<< QStringLiteral("studio-bridge.js") << QStringLiteral("README.txt") << QStringLiteral("studio-config.js");
	// Remove files of an earlier copy that are no longer part of it.
	for (const QFileInfo &fi : dir.entryInfoList(QDir::Files))
		if (!written.contains(fi.fileName()))
			QFile::remove(fi.absoluteFilePath());
	for (const QFileInfo &fi : QDir(dir.filePath(QStringLiteral("fonts"))).entryInfoList(QDir::Files))
		if (!written.contains(QStringLiteral("fonts/") + fi.fileName()))
			QFile::remove(fi.absoluteFilePath());
	r.ok = true;
	return r;
}

qint64 nowMs()
{
	return QDateTime::currentMSecsSinceEpoch();
}

quint32 nextGeneration(quint32 gen)
{
	return gen >= 0x7FFFFFF0u ? 1u : gen + 1u;
}

bool sameAuthor(const QString &idA, const QStringList &namesA, const QString &idB, const QStringList &namesB)
{
	if (!idA.isEmpty() && idA == idB)
		return true;
	for (const QString &n : namesA)
		if (!n.isEmpty() && namesB.contains(n))
			return true;
	return false;
}

QStringList lowerNames(const QString &a, const QString &b)
{
	QStringList out;
	for (const QString &n : {a, b})
		if (!n.trimmed().isEmpty() && !out.contains(n.trimmed().toLower()))
			out << n.trimmed().toLower();
	return out;
}

bool samePath(const QString &a, const QString &b)
{
	const QString ca = QFileInfo(a).canonicalFilePath();
	const QString cb = QFileInfo(b).canonicalFilePath();
	if (!ca.isEmpty() && !cb.isEmpty())
		return ca.compare(cb, Qt::CaseInsensitive) == 0;
	return QDir::cleanPath(a).compare(QDir::cleanPath(b), Qt::CaseInsensitive) == 0;
}

QJsonObject parseObject(const QString &json)
{
	return QJsonDocument::fromJson(json.toUtf8()).object();
}

QString compact(const QJsonObject &o)
{
	return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

// Value of `key: <literal>` the first time it appears (config.js, then the
// built-in defaults in script.js). Only literals are read; nothing is run.
QJsonValue readLiteral(const QString &source, const QString &key)
{
	const QRegularExpression re(
		QStringLiteral("(?m)^\\s*%1\\s*:\\s*('(?:[^'\\\\\\n]|\\\\.)*'|\"(?:[^\"\\\\\\n]|\\\\.)*\"|true|false|-?[0-9]+(?:\\.[0-9]+)?)")
			.arg(QRegularExpression::escape(key)));
	const auto m = re.match(source);
	if (!m.hasMatch())
		return {};
	const QString v = m.captured(1);
	if (v == QLatin1String("true"))
		return true;
	if (v == QLatin1String("false"))
		return false;
	if (v.startsWith(QLatin1Char('\'')) || v.startsWith(QLatin1Char('"')))
		return v.mid(1, v.size() - 2);
	bool ok = false;
	const double d = v.toDouble(&ok);
	return ok ? QJsonValue(d) : QJsonValue();
}

QString roleName(twitch::ChatRole role)
{
	switch (role) {
	case twitch::ChatRole::Broadcaster:
		return QStringLiteral("streamer");
	case twitch::ChatRole::Moderator:
		return QStringLiteral("mod");
	case twitch::ChatRole::Vip:
		return QStringLiteral("vip");
	case twitch::ChatRole::Subscriber:
		return QStringLiteral("sub");
	default:
		return QStringLiteral("regular");
	}
}

int codePoints(const QString &s)
{
	int n = 0;
	for (qsizetype i = 0; i < s.size(); ++i) {
		if (s.at(i).isHighSurrogate() && i + 1 < s.size() && s.at(i + 1).isLowSurrogate())
			++i;
		++n;
	}
	return n;
}

} // namespace

// --- lifecycle ----------------------------------------------------------------------

LiquidGlassOverlay::LiquidGlassOverlay(Studio *studio, events::EventBus *bus, chat::ChatService *chat,
				       QObject *parent)
	: QObject(parent), m_studio(studio), m_bus(bus), m_chat(chat)
{
	g_instance = this;
	m_cancel = std::make_shared<std::atomic_bool>(false);
	m_io.setMaxThreadCount(1);
	m_io.setObjectName(QStringLiteral("spindle-overlay-io"));
	// Each stream of pages starts at its own random generation, so a page
	// never mistakes this session's numbers for an earlier one's.
	for (Channel &c : m_channel)
		c.gen = QRandomGenerator::global()->bounded(1u, 0x40000000u);
	loadPrefs();
	m_scanTimer.setSingleShot(true);
	m_scanTimer.setInterval(250);
	connect(&m_scanTimer, &QTimer::timeout, this, &LiquidGlassOverlay::scan);
	m_pumpTimer.setSingleShot(true);
	connect(&m_pumpTimer, &QTimer::timeout, this, &LiquidGlassOverlay::pump);
	m_syncTimer.setSingleShot(true);
	m_syncTimer.setTimerType(Qt::PreciseTimer);
	connect(&m_syncTimer, &QTimer::timeout, this, &LiquidGlassOverlay::onSyncTimer);
	m_heartbeat.setInterval(kSyncHeartbeatMs);
	connect(&m_heartbeat, &QTimer::timeout, this, [this] {
		if (hasTargets())
			syncPages();
	});
	m_heartbeat.start();

	if (m_bus)
		connect(m_bus, &events::EventBus::published, this, &LiquidGlassOverlay::onBus);
	if (m_chat && m_chat->assets())
		connect(m_chat->assets(), &chat::ChatAssets::avatarReady, this, &LiquidGlassOverlay::onAvatarReady);
	if (engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr) {
		connect(e, &engine::BroadcastEngine::collectionLoaded, this, &LiquidGlassOverlay::scheduleScan);
		connect(e, &engine::BroadcastEngine::scenesChanged, this, &LiquidGlassOverlay::scheduleScan);
		connect(e, &engine::BroadcastEngine::sceneItemsChanged, this, &LiquidGlassOverlay::scheduleScan);
		// A source set to reload or unload with its scene loads its page again
		// when the scene changes.
		connect(e, &engine::BroadcastEngine::currentSceneChanged, this, [this] {
			if (!m_instances.isEmpty())
				requestSync();
		});
	}
	scheduleScan();
}

LiquidGlassOverlay::~LiquidGlassOverlay()
{
	// A copy or check in progress stops at its next file; results are dropped.
	m_cancel->store(true);
	m_io.waitForDone();
	if (g_instance == this)
		g_instance = nullptr;
}

LiquidGlassOverlay *LiquidGlassOverlay::instance()
{
	return g_instance;
}

QString LiquidGlassOverlay::copyDir()
{
	return QDir(paths::configDir()).filePath(QStringLiteral("creator/liquid-glass"));
}

QString LiquidGlassOverlay::pagePath()
{
	return QDir(copyDir()).filePath(QStringLiteral("index-studio.html"));
}

void LiquidGlassOverlay::loadPrefs()
{
	const jsonstore::LoadResult r = jsonstore::load(QString::fromLatin1(kStore), kSchema);
	const QJsonObject &d = r.data;
	m_sourceFolder = d.value(QStringLiteral("sourceFolder")).toString();
	m_installedHash = d.value(QStringLiteral("installedHash")).toString();
	m_installedVersion = d.value(QStringLiteral("installedVersion")).toString();
	m_installedAt = QDateTime::fromString(d.value(QStringLiteral("installedAt")).toString(), Qt::ISODate);
	m_showNotices = d.value(QStringLiteral("showNotices")).toBool(true);
	m_look = QJsonObject();
	const QJsonObject look = d.value(QStringLiteral("look")).toObject();
	for (auto it = look.begin(); it != look.end(); ++it)
		if (isValidLookValue(it.key(), it.value()))
			m_look.insert(it.key(), it.value());
	m_legacyRecord = d.value(QStringLiteral("legacyHidden")).toObject();
}

void LiquidGlassOverlay::savePrefs()
{
	QJsonObject d{
		{QStringLiteral("sourceFolder"), m_sourceFolder},
		{QStringLiteral("installedHash"), m_installedHash},
		{QStringLiteral("installedVersion"), m_installedVersion},
		{QStringLiteral("installedAt"),
		 m_installedAt.isValid() ? m_installedAt.toUTC().toString(Qt::ISODate) : QString()},
		{QStringLiteral("showNotices"), m_showNotices},
		{QStringLiteral("look"), m_look},
		{QStringLiteral("legacyHidden"), m_legacyRecord},
	};
	QString error;
	if (!jsonstore::save(QString::fromLatin1(kStore), kSchema, d, &error))
		log::warn("Chat overlay settings were not saved: %s", qUtf8Printable(error));
}

// --- source folder and copy ------------------------------------------------------------

LgSourceCheck LiquidGlassOverlay::checkFolder(const QString &folder)
{
	return collect(folder).check;
}

QStringList LiquidGlassOverlay::suggestedFolders() const
{
	QStringList out;
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	if (!e)
		return out;
	for (const LgLegacy &l : m_legacy) {
		const QJsonObject st = parseObject(e->sourceSettingsJson(l.sourceUuid));
		const QString dir = QFileInfo(st.value(QStringLiteral("local_file")).toString()).absolutePath();
		if (!dir.isEmpty() && !out.contains(dir, Qt::CaseInsensitive))
			out << dir;
	}
	return out;
}

bool LiquidGlassOverlay::writeLookFile(QString *error) const
{
	return writeAtomic(QDir(copyDir()).filePath(QStringLiteral("studio-config.js")), lookFileBytes(m_look), error);
}

void LiquidGlassOverlay::setUp(const QString &folder, QObject *context, Done done)
{
	const QPointer<QObject> guard(context);
	auto finish = [guard, done](bool ok, const QString &error) {
		if (guard && done)
			done(ok, error);
	};
	const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(folder.trimmed()));
	if (samePath(clean, copyDir()))
		return finish(false, QStringLiteral("Choose your own overlay folder, not Studio's copy."));
	if (m_copying)
		return finish(false, QStringLiteral("Studio is already making the copy."));
	m_copying = true;
	++m_checkGeneration; // a folder check that is running no longer applies
	emit changed();
	const QString target = copyDir();
	const QJsonObject look = m_look;
	const std::shared_ptr<std::atomic_bool> cancel = m_cancel;
	const qint64 started = nowMs();
	m_io.start([this, clean, target, look, cancel, guard, done, started]() {
		const CopyResult result = writeCopyFiles(clean, target, look, cancel.get());
		if (cancel->load())
			return;
		// The destructor waits for this job, so `this` is valid here; the
		// queued call is dropped if the overlay is gone by then.
		QMetaObject::invokeMethod(
			this,
			[this, clean, result, guard, done, started]() {
				log::info("Chat overlay copy took %lld ms.", nowMs() - started);
				finishSetUp(clean, result, guard, done);
			},
			Qt::QueuedConnection);
	});
}

void LiquidGlassOverlay::finishSetUp(const QString &folder, const CopyResult &result, const QPointer<QObject> &context,
				     const Done &done)
{
	m_copying = false;
	if (!result.ok) {
		emit changed();
		if (context && done)
			done(false, result.error);
		return;
	}
	m_installedHash = result.check.hash;
	m_installedVersion = result.check.version;
	m_installedAt = QDateTime::currentDateTimeUtc();
	m_sourceFolder = folder;
	// The copy was made from what was just read: the folder is current.
	++m_checkGeneration;
	m_lastCheck = {result.signature, result.check, true};
	m_sourceCheckedAt = m_sourceHashedAt = nowMs();
	m_cachedState = State::Ready;
	m_ownLookRead = false;
	// The look may have changed while the copy was being made.
	QString error;
	if (!writeLookFile(&error))
		log::warn("Chat overlay look not written: %s", qUtf8Printable(error));
	savePrefs();
	log::info("Chat overlay copy made (Liquid Glass %s).", qUtf8Printable(m_installedVersion));
	reloadPages();
	emit changed();
	if (context && done)
		done(true, QString());
}

void LiquidGlassOverlay::updateCopy(QObject *context, Done done)
{
	if (m_sourceFolder.isEmpty()) {
		if (context && done)
			done(false, QStringLiteral("Choose your overlay folder first."));
		return;
	}
	setUp(m_sourceFolder, context, std::move(done));
}

LiquidGlassOverlay::State LiquidGlassOverlay::state() const
{
	if (m_sourceFolder.isEmpty() || m_installedHash.isEmpty() || !QFileInfo::exists(pagePath()))
		return State::NotSetUp;
	if (!m_checkRunning && !m_copying && nowMs() - m_sourceCheckedAt > kSourceCheckMs)
		const_cast<LiquidGlassOverlay *>(this)->startSourceCheck();
	return m_cachedState;
}

void LiquidGlassOverlay::startSourceCheck()
{
	m_checkRunning = true;
	const quint64 generation = m_checkGeneration;
	const QString folder = m_sourceFolder;
	const SourceCheck last = m_lastCheck;
	const bool rehash = nowMs() - m_sourceHashedAt > kSourceRehashMs;
	const std::shared_ptr<std::atomic_bool> cancel = m_cancel;
	m_io.start([this, generation, folder, last, rehash, cancel]() {
		SourceCheck r;
		r.signature = folderSignature(folder);
		if (!rehash && last.hashed && !r.signature.isEmpty() && r.signature == last.signature) {
			r.check = last.check; // sizes and times unchanged: no need to read the files
		} else {
			r.check = collect(folder, cancel.get()).check;
			r.hashed = true;
		}
		if (cancel->load())
			return;
		QMetaObject::invokeMethod(
			this, [this, generation, r]() { finishSourceCheck(generation, r); }, Qt::QueuedConnection);
	});
}

void LiquidGlassOverlay::finishSourceCheck(quint64 generation, const SourceCheck &result)
{
	m_checkRunning = false;
	if (generation != m_checkGeneration)
		return; // a copy was made meanwhile; the next state() looks again
	const qint64 now = nowMs();
	m_sourceCheckedAt = now;
	if (result.hashed) {
		m_lastCheck = result;
		m_sourceHashedAt = now;
	}
	const State st = !result.check.ok ? State::SourceMissing
					  : (result.check.hash == m_installedHash ? State::Ready : State::SourceChanged);
	if (st != m_cachedState) {
		m_cachedState = st;
		emit changed();
	}
}

QString LiquidGlassOverlay::stateText() const
{
	if (m_copying)
		return QStringLiteral("Copying…");
	switch (state()) {
	case State::NotSetUp:
		return QStringLiteral("Not set up");
	case State::Ready:
		return QStringLiteral("Ready");
	case State::SourceChanged:
		return QStringLiteral("Update available");
	case State::SourceMissing:
		return QStringLiteral("Overlay folder not found");
	}
	return QString();
}

void LiquidGlassOverlay::reloadPages()
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	if (e)
		for (const LgInstance &i : m_instances)
			e->reloadBrowserSource(i.sourceUuid);
	for (engine::SourceAudition *p : m_previews)
		p->reloadBrowserPage();
	requestSync();
}

// --- look ------------------------------------------------------------------------------

QStringList LiquidGlassOverlay::lookKeys()
{
	return {QStringLiteral("variant"),     QStringLiteral("alignment"),  QStringLiteral("anchor"),
		QStringLiteral("nameLabels"),  QStringLiteral("avatars"),    QStringLiteral("roleTints"),
		QStringLiteral("showTimestamps"), QStringLiteral("maxVisible"), QStringLiteral("fadeAfter"),
		QStringLiteral("bubbleScale"), QStringLiteral("width"),      QStringLiteral("height")};
}

bool LiquidGlassOverlay::isValidLookValue(const QString &key, const QJsonValue &v)
{
	auto oneOf = [&v](std::initializer_list<const char *> list) {
		if (!v.isString())
			return false;
		for (const char *s : list)
			if (v.toString() == QLatin1String(s))
				return true;
		return false;
	};
	auto range = [&v](double lo, double hi, bool whole) {
		if (!v.isDouble())
			return false;
		const double d = v.toDouble();
		return d >= lo && d <= hi && (!whole || d == double(qint64(d)));
	};
	if (key == QLatin1String("variant"))
		return oneOf({"a", "b", "c"});
	if (key == QLatin1String("alignment"))
		return oneOf({"conversational", "left", "right"});
	if (key == QLatin1String("anchor"))
		return oneOf({"bottom-left", "bottom-center", "bottom-right", "top-left", "top-center", "top-right"});
	if (key == QLatin1String("nameLabels"))
		return oneOf({"outside", "inside"});
	if (key == QLatin1String("avatars"))
		return v.isBool() || oneOf({"auto"});
	if (key == QLatin1String("roleTints") || key == QLatin1String("showTimestamps"))
		return v.isBool();
	if (key == QLatin1String("maxVisible"))
		return range(1, 40, true);
	if (key == QLatin1String("fadeAfter"))
		return range(0, 3600000, true);
	if (key == QLatin1String("bubbleScale"))
		return range(0.4, 3, false);
	if (key == QLatin1String("width"))
		return range(200, 3840, true);
	if (key == QLatin1String("height"))
		return range(200, 2160, true);
	return false;
}

QJsonObject LiquidGlassOverlay::ownLook() const
{
	if (!m_ownLookRead)
		readOwnLook();
	return m_ownLook;
}

// The look in config.js (and the built-in defaults in script.js), read from
// Studio's copy once per copy: look() is asked for every chat message.
void LiquidGlassOverlay::readOwnLook() const
{
	QJsonObject out;
	QString config, script;
	for (const QString &dir : {copyDir(), m_sourceFolder}) {
		if (dir.isEmpty())
			continue;
		QFile c(QDir(dir).filePath(QStringLiteral("config.js")));
		QFile s(QDir(dir).filePath(QStringLiteral("script.js")));
		if (c.open(QIODevice::ReadOnly) && s.open(QIODevice::ReadOnly)) {
			config = QString::fromUtf8(c.read(512 * 1024));
			script = QString::fromUtf8(s.read(4 * 1024 * 1024));
			break;
		}
	}
	for (const QString &key : lookKeys()) {
		QJsonValue v = readLiteral(config, key);
		if (!isValidLookValue(key, v))
			v = readLiteral(script, key);
		if (key == QLatin1String("avatars") && v.isString() && v.toString() != QLatin1String("auto"))
			v = QJsonValue();
		if (isValidLookValue(key, v))
			out.insert(key, v);
	}
	// Liquid Glass sizes are 1080p pixels; a fixed canvas (1440) scales them.
	double scale = 1.0;
	const QJsonValue canvas = readLiteral(config, QStringLiteral("canvas"));
	if (canvas.isDouble() && canvas.toDouble() >= 360 && canvas.toDouble() <= 4320)
		scale = canvas.toDouble() / 1080.0;
	m_ownLook = out;
	m_canvasScale = scale;
	m_ownLookRead = true;
}

QJsonObject LiquidGlassOverlay::look() const
{
	QJsonObject out = ownLook();
	for (auto it = m_look.begin(); it != m_look.end(); ++it)
		out.insert(it.key(), it.value());
	return out;
}

bool LiquidGlassOverlay::setLookValue(const QString &key, const QJsonValue &value)
{
	if (!isValidLookValue(key, value))
		return false;
	if (m_look.value(key) == value)
		return true;
	m_look.insert(key, value);
	savePrefs();
	pushLook();
	emit changed();
	return true;
}

void LiquidGlassOverlay::resetLook()
{
	m_look = QJsonObject();
	savePrefs();
	pushLook();
	emit changed();
}

void LiquidGlassOverlay::pushLook()
{
	if (state() == State::NotSetUp)
		return;
	QString error;
	if (!writeLookFile(&error))
		log::warn("Chat overlay look not written: %s", qUtf8Printable(error));
	// Live pages take the full effective look, so a reset also returns to the
	// owner's own config.js values without reloading.
	QJsonObject payload = look();
	payload.insert(QStringLiteral("type"), QStringLiteral("config"));
	Pending p; // live pages and private previews alike
	p.payload = payload;
	send(p);
}

void LiquidGlassOverlay::setShowNotices(bool on)
{
	if (m_showNotices == on)
		return;
	m_showNotices = on;
	savePrefs();
	emit changed();
}

void LiquidGlassOverlay::setTestOnProgram(bool on)
{
	if (m_testOnProgram == on)
		return;
	m_testOnProgram = on;
	log::info("Chat overlay: test messages on stream %s.", on ? "on" : "off");
	emit changed();
}

// --- scenes --------------------------------------------------------------------------

void LiquidGlassOverlay::scheduleScan()
{
	m_scanTimer.start();
}

void LiquidGlassOverlay::scan()
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	if (!e)
		return;
	QHash<QString, QStringList> inScenes, visibleIn;
	for (const engine::SceneInfo &s : e->scenes())
		for (const engine::SceneItemInfo &it : e->sceneItems(s.uuid)) {
			inScenes[it.sourceUuid] << s.name;
			if (it.visible)
				visibleIn[it.sourceUuid] << s.name;
		}
	const QJsonArray record = m_legacyRecord.value(m_studio->activeCollection()).toArray();
	auto recorded = [&record](const QString &uuid) {
		for (const QJsonValue &v : record)
			if (v.toObject().value(QStringLiteral("source")).toString() == uuid)
				return true;
		return false;
	};
	QVector<LgInstance> instances;
	QVector<LgLegacy> legacy;
	const QString page = pagePath();
	for (const engine::SceneItemInfo &src : e->allSources()) {
		if (src.typeId != QLatin1String(kTypeId))
			continue;
		const QJsonObject st = parseObject(e->sourceSettingsJson(src.sourceUuid));
		if (!st.value(QStringLiteral("is_local_file")).toBool())
			continue;
		const QString file = st.value(QStringLiteral("local_file")).toString();
		if (file.isEmpty())
			continue;
		if (samePath(file, page)) {
			instances.append({src.sourceUuid, src.name, inScenes.value(src.sourceUuid),
					  visibleIn.value(src.sourceUuid)});
			continue;
		}
		const QString script = QDir(QFileInfo(file).absolutePath()).filePath(QStringLiteral("script.js"));
		const QFileInfo fi(script);
		if (!fi.isFile())
			continue;
		const qint64 stamp = fi.lastModified().toMSecsSinceEpoch() ^ fi.size();
		auto cached = m_scriptCache.find(script);
		bool isLg = false;
		if (cached != m_scriptCache.end() && cached->first == stamp) {
			isLg = cached->second;
		} else {
			QFile f(script);
			if (fi.size() <= 4 * 1024 * 1024 && f.open(QIODevice::ReadOnly))
				isLg = f.readAll().contains("window.LiquidGlassChat");
			m_scriptCache.insert(script, {stamp, isLg});
		}
		if (isLg)
			legacy.append({src.sourceUuid, src.name, visibleIn.value(src.sourceUuid), recorded(src.sourceUuid)});
	}
	auto sameInstances = [](const QVector<LgInstance> &a, const QVector<LgInstance> &b) {
		if (a.size() != b.size())
			return false;
		for (int i = 0; i < a.size(); ++i)
			if (a[i].sourceUuid != b[i].sourceUuid || a[i].name != b[i].name || a[i].scenes != b[i].scenes ||
			    a[i].visibleScenes != b[i].visibleScenes)
				return false;
		return true;
	};
	auto sameLegacy = [](const QVector<LgLegacy> &a, const QVector<LgLegacy> &b) {
		if (a.size() != b.size())
			return false;
		for (int i = 0; i < a.size(); ++i)
			if (a[i].sourceUuid != b[i].sourceUuid || a[i].name != b[i].name ||
			    a[i].visibleScenes != b[i].visibleScenes || a[i].hiddenByStudio != b[i].hiddenByStudio)
				return false;
		return true;
	};
	if (sameInstances(instances, m_instances) && sameLegacy(legacy, m_legacy))
		return;
	// A source that is new, or newly shown somewhere, may be loading its page
	// (a source set to unload while hidden loads it again when shown).
	bool loading = false;
	for (const LgInstance &i : instances) {
		const auto old = std::find_if(m_instances.cbegin(), m_instances.cend(),
					      [&i](const LgInstance &o) { return o.sourceUuid == i.sourceUuid; });
		if (old == m_instances.cend() || old->visibleScenes != i.visibleScenes)
			loading = true;
	}
	m_instances = instances;
	m_legacy = legacy;
	if (loading)
		requestSync();
	emit changed();
}

QSize LiquidGlassOverlay::canvasSize() const
{
	if (!m_studio)
		return QSize(1920, 1080);
	const engine::VideoConfig &v = m_studio->settings().profile().video;
	return QSize(int(v.baseWidth), int(v.baseHeight));
}

QJsonObject LiquidGlassOverlay::browserSettings() const
{
	const QSize size = canvasSize();
	return QJsonObject{
		{QStringLiteral("is_local_file"), true},
		{QStringLiteral("local_file"), QDir::toNativeSeparators(pagePath())},
		{QStringLiteral("width"), size.width()},
		{QStringLiteral("height"), size.height()},
		{QStringLiteral("fps_custom"), false},
		{QStringLiteral("reroute_audio"), false},
		{QStringLiteral("shutdown"), false},
		{QStringLiteral("restart_when_active"), false},
		{QStringLiteral("webpage_control_level"), 0}, // no access to Studio from the page
		{QStringLiteral("css"), defaultCss()},
	};
}

QSize LiquidGlassOverlay::previewSize() const
{
	const QJsonObject l = look(); // also reads the canvas scale
	const double scale = m_canvasScale;
	// The area plus the overlay's default safe margins (56 / 48 + 56).
	const int w = int(std::ceil((l.value(QStringLiteral("width")).toInt(620) + 112) * scale));
	const int h = int(std::ceil((l.value(QStringLiteral("height")).toInt(820) + 104) * scale));
	return QSize(qBound(240, w, 3840), qBound(240, h, 2160));
}

QJsonObject LiquidGlassOverlay::previewSettings() const
{
	QJsonObject o = browserSettings();
	const QSize size = previewSize();
	o[QStringLiteral("width")] = size.width();
	o[QStringLiteral("height")] = size.height();
	return o;
}

QString LiquidGlassOverlay::addToScene(const QString &sceneUuid, QString *error)
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	if (!e || state() == State::NotSetUp) {
		*error = QStringLiteral("Set up the chat overlay first.");
		return {};
	}
	const QString name = e->uniqueSourceName(QString::fromLatin1(kSourceName));
	const int64_t item = e->addSource(sceneUuid, QString::fromLatin1(kTypeId), name, compact(browserSettings()), error);
	if (item <= 0)
		return {};
	QString uuid;
	for (const engine::SceneItemInfo &it : e->sceneItems(sceneUuid))
		if (it.id == item)
			uuid = it.sourceUuid;
	log::info("Chat overlay added to a scene.");
	scan();
	return uuid;
}

bool LiquidGlassOverlay::legacyHiddenByStudio() const
{
	return !m_legacyRecord.value(m_studio ? m_studio->activeCollection() : QString()).toArray().isEmpty();
}

bool LiquidGlassOverlay::hideLegacy(QString *error)
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	if (!e) {
		*error = QStringLiteral("The engine is not running.");
		return false;
	}
	const QString collection = m_studio->activeCollection();
	QJsonArray record = m_legacyRecord.value(collection).toArray();
	int changedItems = 0;
	for (const LgLegacy &l : m_legacy) {
		for (const engine::SceneInfo &s : e->scenes())
			for (const engine::SceneItemInfo &it : e->sceneItems(s.uuid)) {
				if (it.sourceUuid != l.sourceUuid || !it.visible)
					continue;
				if (!e->setItemVisible(s.uuid, it.id, false))
					continue;
				record.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("item")},
							  {QStringLiteral("source"), l.sourceUuid},
							  {QStringLiteral("scene"), s.uuid},
							  {QStringLiteral("item"), QString::number(it.id)}});
				++changedItems;
			}
		const QJsonObject st = parseObject(e->sourceSettingsJson(l.sourceUuid));
		if (!st.value(QStringLiteral("shutdown")).toBool(false)) {
			QString why;
			if (e->updateSourceSettings(l.sourceUuid, compact({{QStringLiteral("shutdown"), true}}), &why))
				record.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("shutdown")},
							  {QStringLiteral("source"), l.sourceUuid},
							  {QStringLiteral("was"), false}});
		}
	}
	m_legacyRecord.insert(collection, record);
	savePrefs();
	log::info("Imported chat overlay hidden in %d scene item(s); it unloads while hidden.", changedItems);
	scan();
	emit changed();
	return true;
}

bool LiquidGlassOverlay::restoreLegacy(QString *error)
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	if (!e) {
		*error = QStringLiteral("The engine is not running.");
		return false;
	}
	const QString collection = m_studio->activeCollection();
	const QJsonArray record = m_legacyRecord.value(collection).toArray();
	for (const QJsonValue &v : record) {
		const QJsonObject r = v.toObject();
		const QString source = r.value(QStringLiteral("source")).toString();
		if (r.value(QStringLiteral("kind")).toString() == QLatin1String("shutdown")) {
			QString why;
			e->updateSourceSettings(source,
						compact({{QStringLiteral("shutdown"), r.value(QStringLiteral("was")).toBool()}}),
						&why);
			continue;
		}
		const QString scene = r.value(QStringLiteral("scene")).toString();
		const int64_t item = r.value(QStringLiteral("item")).toString().toLongLong();
		for (const engine::SceneItemInfo &it : e->sceneItems(scene))
			if (it.id == item && it.sourceUuid == source)
				e->setItemVisible(scene, item, true);
	}
	m_legacyRecord.remove(collection);
	savePrefs();
	log::info("Imported chat overlay restored.");
	scan();
	emit changed();
	return true;
}

// --- delivery ----------------------------------------------------------------------------

void LiquidGlassOverlay::attachPreview(engine::SourceAudition *preview)
{
	if (preview && !m_previews.contains(preview)) {
		m_previews.append(preview);
		requestSync(); // its page is loading
	}
}

void LiquidGlassOverlay::detachPreview(engine::SourceAudition *preview)
{
	m_previews.removeAll(preview);
}

bool LiquidGlassOverlay::hasTargets() const
{
	return !m_previews.isEmpty() || !m_instances.isEmpty();
}

bool LiquidGlassOverlay::avatarsShown() const
{
	const QJsonObject l = look();
	const QJsonValue a = l.value(QStringLiteral("avatars"));
	if (a.isBool())
		return a.toBool();
	return l.value(QStringLiteral("variant")).toString() == QLatin1String("c");
}

QJsonObject LiquidGlassOverlay::payloadFor(const BusEvent &ev) const
{
	const twitch::ActivityEvent &e = ev.twitch;
	switch (ev.kind) {
	case Kind::ChatMessage: {
		chat::ChatAssets *assets = m_chat ? m_chat->assets() : nullptr;
		const bool sevenTv = m_chat && m_chat->prefs().sevenTv && assets && assets->sevenTvEnabled();
		QString text;
		QJsonArray emotes;
		int cp = 0;
		auto addRange = [&emotes](int start, int len, const QString &url) {
			if (len <= 0 || url.isEmpty() || emotes.size() >= 200)
				return;
			emotes.append(QJsonObject{{QStringLiteral("start"), start},
						  {QStringLiteral("end"), start + len - 1},
						  {QStringLiteral("url"), url}});
		};
		auto sevenTvWords = [&](const QString &s, int base) {
			if (!sevenTv)
				return;
			int pos = 0, tokenStart = -1;
			QString token;
			auto flush = [&] {
				if (tokenStart >= 0)
					if (const chat::ThirdPartyEmote *em = assets->sevenTvEmote(token))
						addRange(base + tokenStart, codePoints(token), em->url);
				token.clear();
				tokenStart = -1;
			};
			for (qsizetype i = 0; i < s.size(); ++i) {
				QString ch(s.at(i));
				if (s.at(i).isHighSurrogate() && i + 1 < s.size())
					ch += s.at(++i);
				if (ch.size() == 1 && ch.at(0).isSpace()) {
					flush();
				} else {
					if (tokenStart < 0)
						tokenStart = pos;
					token += ch;
				}
				++pos;
			}
			flush();
		};
		if (e.fragments.isEmpty()) {
			text = e.text;
			sevenTvWords(text, 0);
		} else {
			for (const twitch::ChatFragment &f : e.fragments) {
				const int len = codePoints(f.text);
				if (f.kind == twitch::ChatFragment::Kind::Emote && !f.emoteId.isEmpty())
					addRange(cp, len, chat::twitchEmoteUrl(f.emoteId, f.animated));
				else if (f.kind == twitch::ChatFragment::Kind::Text)
					sevenTvWords(f.text, cp);
				text += f.text;
				cp += len;
			}
		}
		// The overlay trims the text; keep the emote positions in step.
		text.replace(QStringLiteral("\r\n"), QStringLiteral(" ")).replace(QLatin1Char('\r'), QLatin1Char(' '));
		int lead = 0;
		while (lead < text.size() && text.at(lead).isSpace())
			++lead;
		if (lead) {
			text.remove(0, lead);
			QJsonArray shifted;
			for (const QJsonValue &v : emotes) {
				QJsonObject o = v.toObject();
				const int s = o.value(QStringLiteral("start")).toInt() - lead;
				if (s < 0)
					continue;
				o[QStringLiteral("start")] = s;
				o[QStringLiteral("end")] = o.value(QStringLiteral("end")).toInt() - lead;
				shifted.append(o);
			}
			emotes = shifted;
		}
		if (codePoints(text) > kMaxTextCodePoints) {
			const QList<uint> ucs = text.toUcs4();
			text = QString::fromUcs4(reinterpret_cast<const char32_t *>(ucs.constData()), kMaxTextCodePoints);
		}
		if (text.trimmed().isEmpty())
			return {};
		QJsonArray keep;
		for (const QJsonValue &v : emotes)
			if (v.toObject().value(QStringLiteral("end")).toInt() < kMaxTextCodePoints)
				keep.append(v);

		twitch::TwitchBroker *broker = m_chat ? m_chat->broker() : nullptr;
		const QString ownerId = broker ? broker->identity().id : QString();
		QString role = roleName(twitch::roleOf(e, ownerId));
		if (broker && !e.userId.isEmpty() && broker->botIdentity().id == e.userId)
			role = QStringLiteral("bot");

		QJsonArray badges;
		if (assets)
			for (const twitch::ChatBadge &b : e.badges) {
				const chat::BadgeInfo info = assets->badge(b.setId, b.id);
				if (!info.url.isEmpty() && badges.size() < 4)
					badges.append(QJsonObject{{QStringLiteral("url"), info.url},
								  {QStringLiteral("title"), info.title.left(60)}});
			}
		const QString name = (e.userName.isEmpty() ? e.userLogin : e.userName).left(60);
		if (name.isEmpty())
			return {};
		QJsonObject o{
			{QStringLiteral("type"), QStringLiteral("message")},
			{QStringLiteral("id"), (e.messageId.isEmpty() ? e.id : e.messageId).left(100)},
			{QStringLiteral("user"), name},
			{QStringLiteral("text"), text},
			{QStringLiteral("role"), role},
			{QStringLiteral("action"), e.action},
			{QStringLiteral("at"), double((e.timestamp.isValid() ? e.timestamp : ev.at).toMSecsSinceEpoch())},
			{QStringLiteral("badges"), badges},
			{QStringLiteral("emotes"), keep},
		};
		static const QRegularExpression colorRe(QStringLiteral("^#[0-9A-Fa-f]{6}$"));
		if (colorRe.match(e.color).hasMatch())
			o.insert(QStringLiteral("color"), e.color);
		return o;
	}
	case Kind::ChatNotice: {
		if (!m_showNotices)
			return {};
		const QString own = chat::plainText(e.fragments, e.text).trimmed();
		QString text = e.detail.trimmed();
		if (!own.isEmpty())
			text = text.isEmpty() ? own : text + QStringLiteral(" · ") + own;
		if (text.isEmpty())
			return {};
		const QString name = e.userName.isEmpty() ? e.userLogin : e.userName;
		return QJsonObject{
			{QStringLiteral("type"), QStringLiteral("message")},
			{QStringLiteral("id"), (e.messageId.isEmpty() ? e.id : e.messageId).left(100)},
			{QStringLiteral("user"), (name.isEmpty() ? QStringLiteral("Twitch") : name).left(60)},
			{QStringLiteral("text"), text.left(kMaxTextCodePoints)},
			{QStringLiteral("role"), QStringLiteral("system")},
			{QStringLiteral("at"), double((e.timestamp.isValid() ? e.timestamp : ev.at).toMSecsSinceEpoch())},
		};
	}
	case Kind::ChatMessageDeleted:
		if (e.messageId.isEmpty())
			return {};
		return QJsonObject{{QStringLiteral("type"), QStringLiteral("delete")},
				   {QStringLiteral("id"), e.messageId.left(100)}};
	case Kind::ChatUserCleared: {
		const QString who = e.targetName.isEmpty() ? e.targetLogin : e.targetName;
		if (who.isEmpty())
			return {};
		return QJsonObject{{QStringLiteral("type"), QStringLiteral("clearuser")},
				   {QStringLiteral("user"), who.left(60)}};
	}
	case Kind::ChatCleared:
		return QJsonObject{{QStringLiteral("type"), QStringLiteral("clear")}};
	default:
		return {};
	}
}

void LiquidGlassOverlay::onBus(const BusEvent &event)
{
	if (!event.isChat() || !hasTargets())
		return;
	const QJsonObject payload = payloadFor(event);
	if (payload.isEmpty())
		return;
	const twitch::ActivityEvent &t = event.twitch;
	QString userId;
	QStringList names;
	if (event.kind == Kind::ChatUserCleared) {
		userId = t.targetUserId;
		names = lowerNames(t.targetLogin, t.targetName);
	} else {
		userId = t.userId;
		names = lowerNames(t.userLogin, t.userName);
	}
	// Test users have no picture to look up.
	enqueue(payload, event.isTest(), false,
		event.kind == Kind::ChatMessage && !event.isTest() ? t.userId : QString(), userId, names);
}

void LiquidGlassOverlay::qaDeliver(const BusEvent &event)
{
	onBus(event);
}

void LiquidGlassOverlay::enqueue(QJsonObject payload, bool test, bool previewOnly, const QString &avatarUser,
				 const QString &userId, const QStringList &userNames)
{
	Pending p;
	p.test = test;
	p.toPreview = true;
	p.toProgram = !previewOnly && (!test || m_testOnProgram);
	p.userId = userId;
	p.userNames = userNames;
	if (payload.value(QStringLiteral("type")).toString() != QLatin1String("message")) {
		// Moderation and look changes never wait behind a message that is
		// waiting for a picture; what they remove is not sent at all.
		p.payload = payload;
		purgePending(p);
		send(p);
		pump();
		return;
	}
	if (!avatarUser.isEmpty() && avatarsShown() && m_chat && m_chat->assets()) {
		const QString url = m_chat->assets()->avatarUrl(avatarUser);
		if (!url.isEmpty()) {
			payload.insert(QStringLiteral("avatar"), url);
		} else {
			p.avatarUser = avatarUser;
			p.waitAvatar = true;
			p.deadline = nowMs() + kAvatarWaitMs;
		}
	}
	p.payload = payload;
	m_queue.push_back(std::move(p));
	if (m_queue.size() > kMaxQueue)
		for (Pending &q : m_queue)
			q.waitAvatar = false; // falling behind: stop waiting for pictures
	pump();
}

// Messages not sent yet that a delete, clear-user or clear removes: they are
// dropped for the pages the moderation event goes to (all of them, for live
// chat), so a removed message can never appear after its removal.
void LiquidGlassOverlay::purgePending(const Pending &c)
{
	const QString type = c.payload.value(QStringLiteral("type")).toString();
	const bool all = type == QLatin1String("clear");
	const bool byId = type == QLatin1String("delete");
	const bool byUser = type == QLatin1String("clearuser");
	if (!all && !byId && !byUser)
		return;
	const QString id = c.payload.value(QStringLiteral("id")).toString();
	for (auto it = m_queue.begin(); it != m_queue.end();) {
		const bool match = all || (byId && it->payload.value(QStringLiteral("id")).toString() == id) ||
				   (byUser && sameAuthor(it->userId, it->userNames, c.userId, c.userNames));
		if (match) {
			if (c.toProgram)
				it->toProgram = false;
			if (c.toPreview)
				it->toPreview = false;
		}
		if (!it->toProgram && !it->toPreview) {
			it = m_queue.erase(it);
			++m_purged;
		} else {
			++it;
		}
	}
	if (m_queue.empty())
		m_pumpTimer.stop();
}

void LiquidGlassOverlay::pump()
{
	while (!m_queue.empty()) {
		Pending &p = m_queue.front();
		if (!p.avatarUser.isEmpty() && !p.payload.contains(QStringLiteral("avatar"))) {
			const QString url = m_chat && m_chat->assets() ? m_chat->assets()->avatarUrl(p.avatarUser) : QString();
			if (!url.isEmpty()) {
				p.payload.insert(QStringLiteral("avatar"), url);
			} else if (p.waitAvatar) {
				const qint64 wait = p.deadline - nowMs();
				if (wait > 0) {
					m_pumpTimer.start(int(qMin<qint64>(wait, kAvatarWaitMs)));
					return;
				}
			}
		}
		const Pending out = std::move(p);
		m_queue.pop_front();
		send(out);
	}
	m_pumpTimer.stop();
}

void LiquidGlassOverlay::send(const Pending &p)
{
	++m_dispatched;
	if (p.toPreview)
		deliver(Preview, p);
	if (p.toProgram)
		deliver(Program, p);
}

// Numbers the event for one stream of pages, keeps that stream's record of
// what is on screen in step (for snapshots) and dispatches it.
void LiquidGlassOverlay::deliver(int target, const Pending &p)
{
	Channel &c = m_channel[target];
	const QString type = p.payload.value(QStringLiteral("type")).toString();
	const QString id = p.payload.value(QStringLiteral("id")).toString();
	auto eraseIf = [&c](auto pred) {
		c.shown.erase(std::remove_if(c.shown.begin(), c.shown.end(), pred), c.shown.end());
	};
	if (type == QLatin1String("clear")) {
		c.shown.clear();
		c.gen = nextGeneration(c.gen);
	} else if (type == QLatin1String("delete")) {
		eraseIf([&id](const Shown &s) { return s.payload.value(QStringLiteral("id")).toString() == id; });
	} else if (type == QLatin1String("clearuser")) {
		eraseIf([&p](const Shown &s) { return sameAuthor(s.userId, s.userNames, p.userId, p.userNames); });
	} else if (type == QLatin1String("avatar")) {
		for (Shown &s : c.shown)
			if (s.payload.value(QStringLiteral("id")).toString() == id) {
				s.payload.insert(QStringLiteral("avatar"), p.payload.value(QStringLiteral("avatar")));
				s.needsAvatar = false;
			}
	}
	QJsonObject out = p.payload;
	out.insert(QStringLiteral("gen"), double(c.gen));
	out.insert(QStringLiteral("seq"), double(++c.seq));
	if (type == QLatin1String("message")) {
		Shown s;
		s.seq = c.seq;
		s.payload = p.payload;
		s.userId = p.userId;
		s.userNames = p.userNames;
		s.sentAt = nowMs();
		s.needsAvatar = !p.avatarUser.isEmpty() && !p.payload.contains(QStringLiteral("avatar"));
		c.shown.push_back(std::move(s));
		while (c.shown.size() > kShownMax)
			c.shown.pop_front();
	}
	dispatchTo(target, compact(out));
	if (m_qaRecord && m_qaDispatches.size() < 20000)
		m_qaDispatches.append({type, id, c.seq, target, qaClockNs()});
}

int LiquidGlassOverlay::dispatchTo(int target, const QString &json)
{
	int accepted = 0;
	const QString name = QString::fromLatin1(kEventName);
	if (target == Preview) {
		for (engine::SourceAudition *preview : m_previews)
			if (preview->dispatchBrowserEvent(name, json))
				++accepted;
	} else if (engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr) {
		for (const LgInstance &i : m_instances)
			if (e->dispatchBrowserEvent(i.sourceUuid, name, json))
				++accepted;
	}
	m_delivered += quint64(accepted);
	return accepted;
}

// A picture that arrives after its message was sent goes to the pages as a
// patch; messages still waiting take it before they are sent.
void LiquidGlassOverlay::onAvatarReady(const QString &userId, const QString &url)
{
	pump();
	if (userId.isEmpty() || url.isEmpty() || !avatarsShown())
		return;
	for (int target : {int(Preview), int(Program)}) {
		QStringList ids;
		for (const Shown &s : m_channel[target].shown)
			if (s.needsAvatar && s.userId == userId)
				ids << s.payload.value(QStringLiteral("id")).toString();
		for (const QString &id : ids) {
			Pending patch;
			patch.payload = QJsonObject{{QStringLiteral("type"), QStringLiteral("avatar")},
						    {QStringLiteral("id"), id},
						    {QStringLiteral("avatar"), url}};
			deliver(target, patch);
		}
	}
}

// --- snapshots ------------------------------------------------------------------------

void LiquidGlassOverlay::requestSync()
{
	if (!hasTargets())
		return;
	const qint64 now = nowMs();
	for (int delay : kSyncDelaysMs) {
		const qint64 at = now + delay;
		const bool near = std::any_of(m_syncDue.cbegin(), m_syncDue.cend(),
					      [at](qint64 t) { return std::llabs(t - at) < 100; });
		if (!near)
			m_syncDue.push_back(at);
	}
	std::sort(m_syncDue.begin(), m_syncDue.end());
	armSyncTimer();
}

void LiquidGlassOverlay::armSyncTimer()
{
	if (m_syncDue.empty()) {
		m_syncTimer.stop();
		return;
	}
	const qint64 wait = qBound(qint64(0), m_syncDue.front() - nowMs(), qint64(60000));
	m_syncTimer.start(int(wait));
}

void LiquidGlassOverlay::onSyncTimer()
{
	const qint64 now = nowMs();
	bool due = false;
	while (!m_syncDue.empty() && m_syncDue.front() <= now + 5) {
		m_syncDue.erase(m_syncDue.begin());
		due = true;
	}
	if (due && hasTargets())
		syncPages();
	armSyncTimer();
}

void LiquidGlassOverlay::syncPages()
{
	if (m_qaHoldSnapshots)
		return;
	for (int target : {int(Preview), int(Program)}) {
		if (target == Preview ? m_previews.isEmpty() : m_instances.isEmpty())
			continue;
		dispatchTo(target, compact(syncFrame(target)));
		++m_syncsSent;
	}
}

// What a page of this stream should show now: the effective look and the
// latest messages that have not faded yet, each with its number and the
// time it has left on screen. Never more than obs-browser carries.
QJsonObject LiquidGlassOverlay::syncFrame(int target) const
{
	const Channel &c = m_channel[target];
	const QJsonObject l = look();
	const int maxVisible = qBound(1, l.value(QStringLiteral("maxVisible")).toInt(8), 40);
	const qint64 fadeAfter = qMax<qint64>(0, l.value(QStringLiteral("fadeAfter")).toInteger(60000));
	const qint64 now = nowMs();
	std::vector<QJsonObject> picked;
	qsizetype bytes = 0;
	for (auto it = c.shown.crbegin(); it != c.shown.crend() && int(picked.size()) < maxVisible; ++it) {
		QJsonObject o = it->payload;
		if (fadeAfter > 0) {
			const qint64 left = fadeAfter - (now - it->sentAt);
			if (left < kMinReplayMs)
				break; // older messages have faded too
			o.insert(QStringLiteral("fadeLeft"), double(left));
		}
		o.insert(QStringLiteral("seq"), double(it->seq));
		bytes += QJsonDocument(o).toJson(QJsonDocument::Compact).size();
		if (bytes > kMaxSyncBytes)
			break;
		picked.push_back(std::move(o));
	}
	QJsonArray items;
	for (auto it = picked.crbegin(); it != picked.crend(); ++it)
		items.append(*it);
	return QJsonObject{{QStringLiteral("type"), QStringLiteral("sync")},
			   {QStringLiteral("gen"), double(c.gen)},
			   {QStringLiteral("seq"), double(c.seq)},
			   {QStringLiteral("look"), l},
			   {QStringLiteral("items"), items}};
}

// --- QA -------------------------------------------------------------------------------

QString LiquidGlassOverlay::transformIndexForTesting(const QString &html, QString *error)
{
	return transformIndex(html, error);
}

qint64 LiquidGlassOverlay::qaClockNs()
{
	return std::chrono::duration_cast<std::chrono::nanoseconds>(
		       std::chrono::steady_clock::now().time_since_epoch())
		.count();
}

void LiquidGlassOverlay::qaRecordDispatches(bool on)
{
	m_qaRecord = on;
	m_qaDispatches.clear();
}

void LiquidGlassOverlay::sendPreviewTest(const QString &kind)
{
	if (m_previews.isEmpty())
		return;
	if (kind == QLatin1String("clear")) {
		enqueue(QJsonObject{{QStringLiteral("type"), QStringLiteral("clear")}}, true, true, QString(), QString(), {});
		return;
	}
	if (kind == QLatin1String("delete-last")) {
		if (!m_lastPreviewMessageId.isEmpty())
			enqueue(QJsonObject{{QStringLiteral("type"), QStringLiteral("delete")},
					    {QStringLiteral("id"), m_lastPreviewMessageId}},
				true, true, QString(), QString(), {});
		m_lastPreviewMessageId.clear();
		return;
	}
	BusEvent ev;
	ev.origin = events::Origin::Test;
	ev.at = QDateTime::currentDateTimeUtc();
	ev.twitch = events::makeTestEvent(kind);
	ev.kind = events::kindOf(ev.twitch);
	const QJsonObject payload = payloadFor(ev);
	if (payload.isEmpty())
		return;
	if (payload.value(QStringLiteral("type")).toString() == QLatin1String("message"))
		m_lastPreviewMessageId = payload.value(QStringLiteral("id")).toString();
	enqueue(payload, true, true, QString(), QString(), {}); // test users have no picture to look up
}

} // namespace spindle::overlay
