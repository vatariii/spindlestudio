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
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>

#include <cmath>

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

Collected collect(const QString &folder)
{
	Collected c;
	QDir dir(folder);
	if (folder.trimmed().isEmpty() || !dir.exists()) {
		c.check.problem = QStringLiteral("The overlay folder was not found.");
		return c;
	}
	for (const CopyRule &rule : kFiles) {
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

// index.html -> index-studio.html: keep the markup and the overlay's own
// scripts, leave out twitch-auth.js, add the policy, the generated look,
// the guard and the bridge. Anything unexpected is refused, not guessed.
QString transformIndex(const QString &html, QString *error)
{
	static const QRegularExpression scriptRe(QStringLiteral("<script\\b([^>]*)>([\\s\\S]*?)</script\\s*>"),
						 QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression srcRe(QStringLiteral("\\bsrc\\s*=\\s*([\"'])([^\"']*)\\1"),
					      QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression headRe(QStringLiteral("<head\\b[^>]*>"), QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression baseRe(QStringLiteral("<base\\b"), QRegularExpression::CaseInsensitiveOption);
	if (baseRe.match(html).hasMatch()) {
		*error = QStringLiteral("The overlay page sets a <base> address, which the copy does not support.");
		return {};
	}
	QString out;
	qsizetype last = 0;
	bool sawConfig = false, sawScript = false;
	auto it = scriptRe.globalMatch(html);
	while (it.hasNext()) {
		const auto m = it.next();
		out += html.mid(last, m.capturedStart() - last);
		last = m.capturedEnd();
		const auto sm = srcRe.match(m.captured(1));
		if (!sm.hasMatch()) {
			if (m.captured(2).trimmed().isEmpty())
				continue;
			*error = QStringLiteral("The overlay page has an inline script, which the copy cannot run.");
			return {};
		}
		const QString src = sm.captured(2).trimmed();
		if (src == QLatin1String("twitch-auth.js"))
			continue; // holds a token: never part of the copy
		if (src == QLatin1String("badges.js")) {
			out += QStringLiteral("<script src=\"badges.js\"></script>");
		} else if (src == QLatin1String("config.js")) {
			if (sawScript) {
				*error = QStringLiteral("The overlay page loads script.js before config.js.");
				return {};
			}
			sawConfig = true;
			out += QStringLiteral("<script src=\"config.js\"></script>\n"
					      "  <script src=\"studio-config.js\"></script>\n"
					      "  <script src=\"studio-guard.js\"></script>");
		} else if (src == QLatin1String("script.js")) {
			sawScript = true;
			out += QStringLiteral("<script src=\"script.js\"></script>\n"
					      "  <script src=\"studio-bridge.js\"></script>");
		} else {
			*error = QStringLiteral("The overlay page loads a script Studio does not copy (%1).")
					 .arg(QFileInfo(src).fileName().left(60));
			return {};
		}
	}
	out += html.mid(last);
	if (!sawConfig || !sawScript) {
		*error = QStringLiteral("The overlay page does not load config.js and script.js.");
		return {};
	}
	const auto hm = headRe.match(out);
	if (!hm.hasMatch()) {
		*error = QStringLiteral("The overlay page has no <head>.");
		return {};
	}
	out.insert(hm.capturedEnd(),
		   QStringLiteral("\n  <!-- Generated by Spindle Studio from your overlay's index.html. "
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
	loadPrefs();
	m_scanTimer.setSingleShot(true);
	m_scanTimer.setInterval(250);
	connect(&m_scanTimer, &QTimer::timeout, this, &LiquidGlassOverlay::scan);
	m_pumpTimer.setSingleShot(true);
	connect(&m_pumpTimer, &QTimer::timeout, this, &LiquidGlassOverlay::pump);

	if (m_bus)
		connect(m_bus, &events::EventBus::published, this, &LiquidGlassOverlay::onBus);
	if (m_chat && m_chat->assets())
		connect(m_chat->assets(), &chat::ChatAssets::avatarReady, this, [this] { pump(); });
	if (engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr) {
		connect(e, &engine::BroadcastEngine::collectionLoaded, this, &LiquidGlassOverlay::scheduleScan);
		connect(e, &engine::BroadcastEngine::scenesChanged, this, &LiquidGlassOverlay::scheduleScan);
		connect(e, &engine::BroadcastEngine::sceneItemsChanged, this, &LiquidGlassOverlay::scheduleScan);
	}
	scheduleScan();
}

LiquidGlassOverlay::~LiquidGlassOverlay()
{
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

bool LiquidGlassOverlay::writeCopy(const QString &folder, QString *error)
{
	const Collected c = collect(folder);
	if (!c.check.ok) {
		*error = c.check.problem;
		return false;
	}
	QDir dir(copyDir());
	if (!dir.mkpath(QStringLiteral(".")) || !dir.mkpath(QStringLiteral("fonts"))) {
		*error = QStringLiteral("Could not create the overlay copy folder.");
		return false;
	}
	QSet<QString> written;
	for (auto it = c.files.cbegin(); it != c.files.cend(); ++it) {
		if (it.key() == QLatin1String("index.html"))
			continue;
		if (!writeAtomic(dir.filePath(it.key()), it.value(), error))
			return false;
		written.insert(it.key());
	}
	const QString page = transformIndex(QString::fromUtf8(c.files.value(QStringLiteral("index.html"))), error);
	if (page.isEmpty())
		return false;
	const QByteArray guard = resource(QStringLiteral(":/res/overlay/lgm-studio-guard.js"));
	const QByteArray bridge = resource(QStringLiteral(":/res/overlay/lgm-studio-bridge.js"));
	if (guard.isEmpty() || bridge.isEmpty()) {
		*error = QStringLiteral("Studio's overlay bridge is missing from this build.");
		return false;
	}
	const QByteArray readme =
		"This folder is generated by Spindle Studio from your Liquid Glass overlay folder.\r\n"
		"Studio replaces it when you choose Update copy. Edit your own overlay folder instead.\r\n"
		"twitch-auth.js, dev/ and tools/ are never copied. The page cannot connect to the network;\r\n"
		"chat comes from Studio's Twitch connection.\r\n";
	if (!writeAtomic(dir.filePath(QStringLiteral("index-studio.html")), page.toUtf8(), error) ||
	    !writeAtomic(dir.filePath(QStringLiteral("studio-guard.js")), guard, error) ||
	    !writeAtomic(dir.filePath(QStringLiteral("studio-bridge.js")), bridge, error) ||
	    !writeAtomic(dir.filePath(QStringLiteral("README.txt")), readme, error))
		return false;
	written << QStringLiteral("index-studio.html") << QStringLiteral("studio-guard.js")
		<< QStringLiteral("studio-bridge.js") << QStringLiteral("README.txt") << QStringLiteral("studio-config.js");
	if (!writeLookFile(error))
		return false;
	// Remove files of an earlier copy that are no longer part of it.
	for (const QFileInfo &fi : dir.entryInfoList(QDir::Files))
		if (!written.contains(fi.fileName()))
			QFile::remove(fi.absoluteFilePath());
	for (const QFileInfo &fi : QDir(dir.filePath(QStringLiteral("fonts"))).entryInfoList(QDir::Files))
		if (!written.contains(QStringLiteral("fonts/") + fi.fileName()))
			QFile::remove(fi.absoluteFilePath());

	m_installedHash = c.check.hash;
	m_installedVersion = c.check.version;
	m_installedAt = QDateTime::currentDateTimeUtc();
	return true;
}

bool LiquidGlassOverlay::writeLookFile(QString *error) const
{
	const QByteArray js = "/* Generated by Spindle Studio: the look chosen in Studio. Replaced on every change. */\n"
			      "window.SPINDLE_LGM_LOOK = " +
			      QJsonDocument(m_look).toJson(QJsonDocument::Compact) + ";\n";
	return writeAtomic(QDir(copyDir()).filePath(QStringLiteral("studio-config.js")), js, error);
}

bool LiquidGlassOverlay::setUp(const QString &folder, QString *error)
{
	const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(folder.trimmed()));
	if (samePath(clean, copyDir())) {
		*error = QStringLiteral("Choose your own overlay folder, not Studio's copy.");
		return false;
	}
	if (!writeCopy(clean, error))
		return false;
	m_sourceFolder = clean;
	m_sourceCheckedAt = 0;
	savePrefs();
	log::info("Chat overlay copy made (Liquid Glass %s).", qUtf8Printable(m_installedVersion));
	reloadPages();
	emit changed();
	return true;
}

bool LiquidGlassOverlay::updateCopy(QString *error)
{
	if (m_sourceFolder.isEmpty()) {
		*error = QStringLiteral("Choose your overlay folder first.");
		return false;
	}
	return setUp(m_sourceFolder, error);
}

LiquidGlassOverlay::State LiquidGlassOverlay::state() const
{
	if (m_sourceFolder.isEmpty() || m_installedHash.isEmpty() || !QFileInfo::exists(pagePath()))
		return State::NotSetUp;
	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	if (now - m_sourceCheckedAt > 5000) {
		const LgSourceCheck c = checkFolder(m_sourceFolder);
		m_cachedState = !c.ok ? State::SourceMissing
				      : (c.hash == m_installedHash ? State::Ready : State::SourceChanged);
		m_sourceCheckedAt = now;
	}
	return m_cachedState;
}

QString LiquidGlassOverlay::stateText() const
{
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
	return out;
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
	m_instances = instances;
	m_legacy = legacy;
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
	const QJsonObject l = look();
	// Liquid Glass sizes are 1080p pixels; a fixed canvas (1440) scales them.
	double scale = 1.0;
	QFile config(QDir(copyDir()).filePath(QStringLiteral("config.js")));
	if (config.open(QIODevice::ReadOnly)) {
		const QJsonValue canvas = readLiteral(QString::fromUtf8(config.read(512 * 1024)), QStringLiteral("canvas"));
		if (canvas.isDouble() && canvas.toDouble() >= 360 && canvas.toDouble() <= 4320)
			scale = canvas.toDouble() / 1080.0;
	}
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
	if (preview && !m_previews.contains(preview))
		m_previews.append(preview);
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
	// Test users have no picture to look up.
	enqueue(payload, event.isTest(), false,
		event.kind == Kind::ChatMessage && !event.isTest() ? event.twitch.userId : QString());
}

void LiquidGlassOverlay::enqueue(QJsonObject payload, bool test, bool previewOnly, const QString &userId)
{
	Pending p;
	p.test = test;
	p.previewOnly = previewOnly;
	if (!userId.isEmpty() && avatarsShown() && m_chat && m_chat->assets()) {
		const QString url = m_chat->assets()->avatarUrl(userId);
		if (!url.isEmpty()) {
			payload.insert(QStringLiteral("avatar"), url);
		} else {
			p.avatarUser = userId;
			p.deadline = QDateTime::currentMSecsSinceEpoch() + kAvatarWaitMs;
		}
	}
	p.payload = payload;
	m_queue.push_back(std::move(p));
	if (m_queue.size() > kMaxQueue)
		for (Pending &q : m_queue)
			q.avatarUser.clear(); // falling behind: stop waiting for pictures
	pump();
}

void LiquidGlassOverlay::pump()
{
	while (!m_queue.empty()) {
		Pending &p = m_queue.front();
		if (!p.avatarUser.isEmpty()) {
			const QString url = m_chat && m_chat->assets() ? m_chat->assets()->avatarUrl(p.avatarUser) : QString();
			if (!url.isEmpty()) {
				p.payload.insert(QStringLiteral("avatar"), url);
			} else {
				const qint64 wait = p.deadline - QDateTime::currentMSecsSinceEpoch();
				if (wait > 0) {
					m_pumpTimer.start(int(qMin<qint64>(wait, kAvatarWaitMs)));
					return;
				}
			}
		}
		send(p);
		m_queue.pop_front();
	}
}

void LiquidGlassOverlay::send(const Pending &p)
{
	const QString json = compact(p.payload);
	++m_dispatched;
	for (engine::SourceAudition *preview : m_previews)
		if (preview->dispatchBrowserEvent(QString::fromLatin1(kEventName), json))
			++m_delivered;
	if (p.previewOnly || (p.test && !m_testOnProgram))
		return;
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	if (!e)
		return;
	for (const LgInstance &i : m_instances)
		if (e->dispatchBrowserEvent(i.sourceUuid, QString::fromLatin1(kEventName), json))
			++m_delivered;
}

void LiquidGlassOverlay::sendPreviewTest(const QString &kind)
{
	if (m_previews.isEmpty())
		return;
	if (kind == QLatin1String("clear")) {
		enqueue(QJsonObject{{QStringLiteral("type"), QStringLiteral("clear")}}, true, true, QString());
		return;
	}
	if (kind == QLatin1String("delete-last")) {
		if (!m_lastPreviewMessageId.isEmpty())
			enqueue(QJsonObject{{QStringLiteral("type"), QStringLiteral("delete")},
					    {QStringLiteral("id"), m_lastPreviewMessageId}},
				true, true, QString());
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
	enqueue(payload, true, true, QString()); // test users have no picture to look up
}

} // namespace spindle::overlay
