// SPDX-License-Identifier: GPL-2.0-or-later
#include "alerts/AlertEngine.hpp"

#include "app/Studio.hpp"
#include "core/JsonStore.hpp"
#include "core/Log.hpp"
#include "engine/BroadcastEngine.hpp"
#include "events/TestEvents.hpp"
#include "migration/ObsImport.hpp"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QPointer>
#include <QUrl>

#include <algorithm>
#include <climits>
#include <cmath>
#include <iterator>

namespace spindle::alerts {

namespace {

AlertEngine *g_instance = nullptr;
constexpr const char *kStore = "alerts";
constexpr int kSchema = 1;
constexpr const char *kSceneName = "Studio alerts";
constexpr int kTickMs = 100;
constexpr int kReadyPollMs = 15;      // while a loaded alert waits for its clips
constexpr int kReadyTimeoutMs = 4000; // then it fails instead of playing late
constexpr int kPrepareTimeoutMs = 30000; // a file check longer than this misses the alert (AUT-2)
constexpr int kRecheckMs = 5000;      // Alerts page: files checked again at most this often
constexpr qint64 kUnknownStamp = LLONG_MIN;
constexpr int kMaxFollowMemory = 5000;
constexpr int kMaxGiftMemory = 512;

QJsonObject parseObject(const QString &json)
{
	return QJsonDocument::fromJson(json.toUtf8()).object();
}

QString compact(const QJsonObject &o)
{
	return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

int bgr(const QColor &c)
{
	return (c.blue() << 16) | (c.green() << 8) | c.red();
}

bool isTwitchAlertsUrl(const QString &url)
{
	const QUrl u(url);
	return u.isValid() && u.host().compare(QLatin1String("dashboard.twitch.tv"), Qt::CaseInsensitive) == 0 &&
	       u.path().startsWith(QLatin1String("/widgets/alert"), Qt::CaseInsensitive);
}

QJsonObject mediaSettings()
{
	return QJsonObject{{QStringLiteral("is_local_file"), true},
			   {QStringLiteral("local_file"), QString()},
			   {QStringLiteral("looping"), false},
			   {QStringLiteral("restart_on_activate"), true},
			   {QStringLiteral("close_when_inactive"), false},
			   {QStringLiteral("clear_on_media_end"), true},
			   {QStringLiteral("hw_decode"), false}};
}

QString plural(int n, const char *one, const char *many)
{
	return n == 1 ? QString::fromLatin1(one) : QStringLiteral("%1 %2").arg(QLocale().toString(n), QString::fromLatin1(many));
}

} // namespace

// --- pure helpers ------------------------------------------------------------------------

QStringList alertKindKeys()
{
	return {QStringLiteral("follow"), QStringLiteral("sub"),  QStringLiteral("resub"),
		QStringLiteral("gift"),   QStringLiteral("bits"), QStringLiteral("raid")};
}

QString alertKindLabel(const QString &key)
{
	if (key == QLatin1String("follow"))
		return QStringLiteral("Follow");
	if (key == QLatin1String("sub"))
		return QStringLiteral("Subscription");
	if (key == QLatin1String("resub"))
		return QStringLiteral("Resubscription");
	if (key == QLatin1String("gift"))
		return QStringLiteral("Gifted subs");
	if (key == QLatin1String("bits"))
		return QStringLiteral("Bits");
	if (key == QLatin1String("raid"))
		return QStringLiteral("Raid");
	return key;
}

QString kindKeyFor(events::Kind kind)
{
	switch (kind) {
	case events::Kind::Follow:
		return QStringLiteral("follow");
	case events::Kind::Subscription:
		return QStringLiteral("sub");
	case events::Kind::Resub:
		return QStringLiteral("resub");
	case events::Kind::GiftBomb:
		return QStringLiteral("gift");
	case events::Kind::Cheer:
		return QStringLiteral("bits");
	case events::Kind::Raid:
		return QStringLiteral("raid");
	default:
		return QString();
	}
}

QString defaultCaption(const QString &key)
{
	if (key == QLatin1String("follow"))
		return QStringLiteral("{name} just followed!");
	if (key == QLatin1String("sub"))
		return QStringLiteral("{name} just subscribed!");
	if (key == QLatin1String("resub"))
		return QStringLiteral("{name} resubscribed for {months}!");
	if (key == QLatin1String("gift"))
		return QStringLiteral("{name} gifted {subs}!");
	if (key == QLatin1String("bits"))
		return QStringLiteral("{name} cheered {bits}!");
	if (key == QLatin1String("raid"))
		return QStringLiteral("{name} is raiding with {viewers}!");
	return QStringLiteral("{name}");
}

QString statusLabel(AlertStatus s)
{
	switch (s) {
	case AlertStatus::Pending:
		return QStringLiteral("Waiting");
	case AlertStatus::Playing:
		return QStringLiteral("Playing");
	case AlertStatus::Played:
		return QStringLiteral("Played");
	case AlertStatus::Skipped:
		return QStringLiteral("Skipped");
	case AlertStatus::Missed:
		return QStringLiteral("Missed");
	case AlertStatus::Failed:
		return QStringLiteral("Failed");
	case AlertStatus::Cleared:
		return QStringLiteral("Cleared");
	}
	return QString();
}

QString cleanName(const QString &name)
{
	QString out;
	out.reserve(name.size());
	for (const QChar c : name) {
		const char16_t u = c.unicode();
		if (c.category() == QChar::Other_Control || c.category() == QChar::Other_Format)
			continue; // control, bidi overrides, zero-width joiners and marks
		if (u == 0x2028 || u == 0x2029)
			continue;
		out.append(c.isSpace() ? QChar(u' ') : c);
	}
	out = out.simplified();
	if (out.size() > 25)
		out = out.left(25);
	return out;
}

QString renderCaption(const QString &tmpl, const AlertItem &item)
{
	QString name = item.name.isEmpty() ? QStringLiteral("Someone") : item.name;
	if (item.others > 0)
		name += item.others == 1 ? QStringLiteral(" and 1 other") : QStringLiteral(" and %1 others").arg(item.others);
	QString out = tmpl.left(160);
	out.replace(QLatin1String("{name}"), name);
	out.replace(QLatin1String("{amount}"), QLocale().toString(item.amount));
	out.replace(QLatin1String("{bits}"), plural(item.amount, "1 bit", "bits"));
	out.replace(QLatin1String("{subs}"), plural(item.amount, "a sub", "subs"));
	out.replace(QLatin1String("{months}"), plural(item.amount, "1 month", "months"));
	out.replace(QLatin1String("{viewers}"), plural(item.amount, "1 viewer", "viewers"));
	out.replace(QLatin1String("{tier}"), item.tier.left(20));
	QString clean;
	for (const QChar c : out)
		if (c.category() != QChar::Other_Control && c.category() != QChar::Other_Format)
			clean.append(c);
	return clean.simplified().left(140);
}

Placement place(const AlertLayout &l, QSize canvas, QSize clip)
{
	Placement p;
	const double W = std::max(16, canvas.width());
	const double H = std::max(16, canvas.height());
	const QSize c = clip.isValid() && clip.width() > 0 ? clip : QSize(768, 576);
	const double unit = H / 1080.0;
	const double s = unit * std::clamp(l.scalePct, 10, 400) / 100.0;
	const double cw = c.width() * s;
	const double ch = c.height() * s;
	const double margin = std::clamp(l.marginPct, 0, 30) / 100.0 * H;
	p.captionPx = int(std::lround(std::clamp(l.fontSize, 12, 160) * unit));

	const double capTop = ch * (1.0 + std::clamp(l.captionOffsetPct, -60, 40) / 100.0);
	const double capBottom = capTop + p.captionPx * 1.45;
	const double blockTop = l.caption ? std::min(0.0, capTop) : 0.0;
	const double blockBottom = l.caption ? std::max(ch, capBottom) : ch;
	const double blockH = blockBottom - blockTop;

	const int anchor = std::clamp(l.anchor, 0, 8);
	const int col = anchor % 3;
	const int row = anchor / 3;
	const double x = col == 0 ? margin : col == 1 ? (W - cw) / 2.0 : W - margin - cw;
	const double blockY = row == 0 ? margin : row == 1 ? (H - blockH) / 2.0 : H - margin - blockH;
	const double y = blockY - blockTop;

	p.video.posX = x;
	p.video.posY = y;
	p.video.scaleX = p.video.scaleY = s;
	p.video.alignment = 5; // left | top
	p.caption.posX = x + cw / 2.0;
	p.caption.posY = y + capTop;
	p.caption.scaleX = p.caption.scaleY = 1.0;
	p.caption.alignment = 4; // top, horizontally centred
	return p;
}

// --- engine ------------------------------------------------------------------------------

AlertEngine::AlertEngine(Studio *studio, events::EventBus *bus, QObject *parent)
	: QObject(parent),
	  m_studio(studio),
	  m_bus(bus)
{
	g_instance = this;
	for (const QString &key : alertKindKeys()) {
		KindRule r;
		r.key = key;
		r.caption = defaultCaption(key);
		r.volume = key == QLatin1String("raid") ? 85 : 80;
		m_rules.insert(key, r);
	}
	m_io.setMaxThreadCount(1);
	m_io.setExpiryTimeout(30000);
	loadPrefs();
	checkInBackground(mappedFiles());

	m_tick.setInterval(kTickMs);
	connect(&m_tick, &QTimer::timeout, this, &AlertEngine::tick);
	m_scanTimer.setSingleShot(true);
	m_scanTimer.setInterval(250);
	connect(&m_scanTimer, &QTimer::timeout, this, &AlertEngine::scan);

	if (m_bus)
		connect(m_bus, &events::EventBus::published, this, &AlertEngine::onBus);
	if (engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr) {
		connect(e, &engine::BroadcastEngine::collectionLoaded, this, [this]() {
			m_stage.reset();
			m_loadedId = 0;
			bindStage();
			scheduleScan();
		});
		connect(e, &engine::BroadcastEngine::scenesChanged, this, &AlertEngine::scheduleScan);
		connect(e, &engine::BroadcastEngine::sceneItemsChanged, this, &AlertEngine::scheduleScan);
		bindStage();
	}
	scheduleScan();
}

AlertEngine::~AlertEngine()
{
	m_tick.stop();
	*m_cancel = true;
	m_io.waitForDone(); // a pending result is dropped with this object
	m_stage.reset();
	if (g_instance == this)
		g_instance = nullptr;
}

AlertEngine *AlertEngine::instance()
{
	return g_instance;
}

// --- prefs -------------------------------------------------------------------------------

void AlertEngine::loadPrefs()
{
	const jsonstore::LoadResult r = jsonstore::load(QString::fromLatin1(kStore), kSchema);
	const QJsonObject &d = r.data;
	m_packFolder = d.value(QStringLiteral("packFolder")).toString();
	m_packName = d.value(QStringLiteral("packName")).toString().left(80);
	m_enabled = d.value(QStringLiteral("enabled")).toBool(false);
	m_masterVolume = std::clamp(d.value(QStringLiteral("masterVolume")).toInt(100), 0, 100);
	m_holdSeconds = std::clamp(d.value(QStringLiteral("holdSeconds")).toInt(120), 0, 900);
	m_monitorProgram = d.value(QStringLiteral("monitorProgram")).toBool(false);
	const QJsonObject kinds = d.value(QStringLiteral("kinds")).toObject();
	for (const QString &key : alertKindKeys()) {
		if (!kinds.contains(key))
			continue;
		const QJsonObject k = kinds.value(key).toObject();
		KindRule r = m_rules.value(key);
		r.enabled = k.value(QStringLiteral("enabled")).toBool(true);
		r.video = k.value(QStringLiteral("video")).toString();
		r.audio = k.value(QStringLiteral("audio")).toString();
		r.volume = std::clamp(k.value(QStringLiteral("volume")).toInt(80), 0, 100);
		r.minAmount = std::clamp(k.value(QStringLiteral("min")).toInt(0), 0, 1000000);
		r.caption = k.value(QStringLiteral("caption")).toString(defaultCaption(key)).left(160);
		r.maxSeconds = std::clamp(k.value(QStringLiteral("maxSeconds")).toInt(0), 0, 120);
		m_rules.insert(key, r);
	}
	const QJsonObject l = d.value(QStringLiteral("layout")).toObject();
	if (!l.isEmpty()) {
		m_layout.anchor = std::clamp(l.value(QStringLiteral("anchor")).toInt(1), 0, 8);
		m_layout.marginPct = std::clamp(l.value(QStringLiteral("margin")).toInt(4), 0, 30);
		m_layout.scalePct = std::clamp(l.value(QStringLiteral("scale")).toInt(100), 10, 400);
		m_layout.caption = l.value(QStringLiteral("caption")).toBool(true);
		const QString font = l.value(QStringLiteral("font")).toString().left(64);
		if (!font.trimmed().isEmpty())
			m_layout.font = font;
		m_layout.fontSize = std::clamp(l.value(QStringLiteral("fontSize")).toInt(44), 12, 160);
		m_layout.bold = l.value(QStringLiteral("bold")).toBool(true);
		const QColor color(l.value(QStringLiteral("color")).toString());
		if (color.isValid())
			m_layout.color = color;
		const QColor outline(l.value(QStringLiteral("outline")).toString());
		if (outline.isValid())
			m_layout.outline = outline;
		m_layout.outlineSize = std::clamp(l.value(QStringLiteral("outlineSize")).toInt(6), 0, 20);
		m_layout.captionOffsetPct = std::clamp(l.value(QStringLiteral("captionOffset")).toInt(-8), -60, 40);
	}
	m_sceneRecords = d.value(QStringLiteral("scenes")).toObject();
	m_twitchRecords = d.value(QStringLiteral("twitchHidden")).toObject();
}

void AlertEngine::savePrefs()
{
	QJsonObject kinds;
	for (const QString &key : alertKindKeys()) {
		const KindRule r = m_rules.value(key);
		kinds.insert(key, QJsonObject{{QStringLiteral("enabled"), r.enabled},
					      {QStringLiteral("video"), r.video},
					      {QStringLiteral("audio"), r.audio},
					      {QStringLiteral("volume"), r.volume},
					      {QStringLiteral("min"), r.minAmount},
					      {QStringLiteral("caption"), r.caption},
					      {QStringLiteral("maxSeconds"), r.maxSeconds}});
	}
	const QJsonObject layout{{QStringLiteral("anchor"), m_layout.anchor},
				 {QStringLiteral("margin"), m_layout.marginPct},
				 {QStringLiteral("scale"), m_layout.scalePct},
				 {QStringLiteral("caption"), m_layout.caption},
				 {QStringLiteral("font"), m_layout.font},
				 {QStringLiteral("fontSize"), m_layout.fontSize},
				 {QStringLiteral("bold"), m_layout.bold},
				 {QStringLiteral("color"), m_layout.color.name()},
				 {QStringLiteral("outline"), m_layout.outline.name()},
				 {QStringLiteral("outlineSize"), m_layout.outlineSize},
				 {QStringLiteral("captionOffset"), m_layout.captionOffsetPct}};
	const QJsonObject d{{QStringLiteral("packFolder"), m_packFolder},
			    {QStringLiteral("packName"), m_packName},
			    {QStringLiteral("enabled"), m_enabled},
			    {QStringLiteral("masterVolume"), m_masterVolume},
			    {QStringLiteral("holdSeconds"), m_holdSeconds},
			    {QStringLiteral("monitorProgram"), m_monitorProgram},
			    {QStringLiteral("kinds"), kinds},
			    {QStringLiteral("layout"), layout},
			    {QStringLiteral("scenes"), m_sceneRecords},
			    {QStringLiteral("twitchHidden"), m_twitchRecords}};
	QString error;
	if (!jsonstore::save(QString::fromLatin1(kStore), kSchema, d, &error))
		log::warn("Alert settings were not saved: %s", qUtf8Printable(error));
}

// --- pack and rules ------------------------------------------------------------------------

AlertEngine::Checked AlertEngine::checkFiles(const QVector<QPair<QString, qint64>> &known,
					      const std::atomic_bool *cancel)
{
	Checked out;
	for (const auto &k : known) {
		if (cancel && *cancel)
			break;
		CheckedFile f;
		f.path = k.first;
		const QFileInfo fi(k.first);
		f.stamp = fi.exists() ? (fi.lastModified().toMSecsSinceEpoch() ^ fi.size()) : -1;
		f.unchanged = k.second != kUnknownStamp && k.second == f.stamp;
		if (!f.unchanged)
			f.info = probeMedia(k.first);
		out.append(f);
	}
	return out;
}

AlertEngine::PackLoad AlertEngine::loadPack(const QString &folder, const std::atomic_bool *cancel)
{
	PackLoad load;
	load.scan = scanPack(folder);
	if (!load.scan.ok)
		return load;
	QVector<QPair<QString, qint64>> files;
	for (const PackFile &f : load.scan.files) {
		files.append({f.video, kUnknownStamp});
		if (!f.audio.isEmpty())
			files.append({f.audio, kUnknownStamp});
	}
	load.checked = checkFiles(files, cancel);
	return load;
}

void AlertEngine::usePack(const QString &folder, QObject *context,
			  std::function<void(bool ok, const QString &error)> done)
{
	QPointer<QObject> ctx(context);
	if (m_packBusy) {
		if (done && ctx)
			done(false, QStringLiteral("Studio is still reading the folder you chose before."));
		return;
	}
	m_packBusy = true;
	emit changed();
	auto cancel = m_cancel;
	m_io.start([this, cancel, folder, ctx, done]() {
		if (*cancel)
			return;
		const PackLoad load = loadPack(folder, cancel.get());
		if (*cancel)
			return;
		QMetaObject::invokeMethod(
			this,
			[this, load, ctx, done]() {
				m_packBusy = false;
				QString why;
				const bool ok = applyPack(load, &why);
				if (!ok)
					emit changed(); // no longer busy
				if (done && ctx)
					done(ok, why);
			},
			Qt::QueuedConnection);
	});
}

bool AlertEngine::qaUsePackNow(const QString &folder, QString *error)
{
	return applyPack(loadPack(folder, nullptr), error);
}

bool AlertEngine::applyPack(const PackLoad &load, QString *error)
{
	const PackScan &scan = load.scan;
	if (!scan.ok) {
		if (error)
			*error = scan.problem;
		return false;
	}
	m_packFolder = scan.folder;
	m_packName = scan.name;
	for (const PackFile &f : scan.files) {
		KindRule r = m_rules.value(f.kindKey);
		r.video = f.video;
		r.audio = f.audio;
		m_rules.insert(f.kindKey, r);
	}
	// Resubscriptions share the subscription clip unless one is mapped later.
	KindRule resub = m_rules.value(QStringLiteral("resub"));
	resub.video.clear();
	resub.audio.clear();
	m_rules.insert(resub.key, resub);
	m_mediaCache.clear();
	m_preparedId = 0;
	m_preparingId = 0; // a check still running was for the old files (AUT-4)
	++m_prepareGeneration;
	applyChecked(load.checked);
	savePrefs();
	log::info("Alert pack chosen: %d clip(s) matched.", int(scan.files.size()));
	emit changed();
	return true;
}

PackSummary AlertEngine::packSummary() const
{
	PackSummary s;
	s.name = m_packName;
	s.folder = m_packFolder;
	for (const QString &key : alertKindKeys()) {
		KindRule r = rule(key);
		if (key == QLatin1String("resub") && r.video.isEmpty())
			continue; // uses the subscription clip
		if (r.video.isEmpty()) {
			s.problems << QStringLiteral("%1: no clip chosen.").arg(alertKindLabel(key));
			continue;
		}
		const MediaInfo v = media(r.video);
		if (v.checking) {
			++s.checking;
			continue;
		}
		if (!v.ok) {
			s.problems << QStringLiteral("%1: %2").arg(alertKindLabel(key), v.problem);
			continue;
		}
		++s.mapped;
		if (v.alpha)
			++s.transparent;
		else
			s.problems << QStringLiteral("%1: the clip has no transparency, so it covers the scene behind it.")
					      .arg(alertKindLabel(key));
		if (!r.audio.isEmpty()) {
			const MediaInfo a = media(r.audio);
			if (a.checking)
				++s.checking;
			else if (!a.ok)
				s.problems << QStringLiteral("%1 sound: %2").arg(alertKindLabel(key), a.problem);
			else if (const QString note = alignmentNote(v, a); !note.isEmpty())
				s.problems << QStringLiteral("%1: %2").arg(alertKindLabel(key), note);
		}
	}
	// The page shows this summary: files changed on disk show up within a few seconds.
	// Not while a check is still running: on a slow drive the single worker
	// would otherwise pile up rechecks ahead of an alert's own check (AUT-2).
	if (m_checking.isEmpty() && (!m_lastRecheck.isValid() || m_lastRecheck.elapsed() > kRecheckMs)) {
		m_lastRecheck.start();
		const_cast<AlertEngine *>(this)->checkInBackground(mappedFiles());
	}
	return s;
}

QVector<KindRule> AlertEngine::rules() const
{
	QVector<KindRule> out;
	for (const QString &key : alertKindKeys())
		out << m_rules.value(key);
	return out;
}

KindRule AlertEngine::rule(const QString &key) const
{
	return m_rules.value(key);
}

void AlertEngine::setRule(const KindRule &in)
{
	if (!alertKindKeys().contains(in.key))
		return;
	KindRule r = in;
	r.volume = std::clamp(r.volume, 0, 100);
	r.minAmount = std::clamp(r.minAmount, 0, 1000000);
	r.caption = r.caption.left(160);
	r.maxSeconds = std::clamp(r.maxSeconds, 0, 120);
	m_rules.insert(r.key, r);
	m_preparedId = 0; // its files may have changed: check them again before loading
	m_preparingId = 0; // and a check already running was for the old ones (AUT-4)
	++m_prepareGeneration;
	savePrefs();
	emit changed();
}

void AlertEngine::setLayout(const AlertLayout &layout)
{
	m_layout = layout;
	m_layout.anchor = std::clamp(m_layout.anchor, 0, 8);
	m_layout.marginPct = std::clamp(m_layout.marginPct, 0, 30);
	m_layout.scalePct = std::clamp(m_layout.scalePct, 10, 400);
	m_layout.fontSize = std::clamp(m_layout.fontSize, 12, 160);
	m_layout.outlineSize = std::clamp(m_layout.outlineSize, 0, 20);
	m_layout.captionOffsetPct = std::clamp(m_layout.captionOffsetPct, -60, 40);
	m_layout.font = m_layout.font.left(64);
	savePrefs();
	emit changed();
}

void AlertEngine::setMasterVolume(int percent)
{
	m_masterVolume = std::clamp(percent, 0, 100);
	savePrefs();
	emit changed();
}

void AlertEngine::setHoldSeconds(int seconds)
{
	m_holdSeconds = std::clamp(seconds, 0, 900);
	savePrefs();
	emit changed();
}

MediaInfo AlertEngine::media(const QString &file) const
{
	MediaInfo info;
	if (file.isEmpty()) {
		info.problem = QStringLiteral("The file is missing.");
		return info;
	}
	auto it = m_mediaCache.constFind(file);
	if (it != m_mediaCache.constEnd())
		return it->second;
	info.checking = true;
	info.problem = QStringLiteral("Checking the file…");
	if (!m_checking.contains(file))
		const_cast<AlertEngine *>(this)->checkInBackground({file});
	return info;
}

void AlertEngine::checkInBackground(const QStringList &files, std::function<void()> done)
{
	QVector<QPair<QString, qint64>> known;
	for (const QString &f : files) {
		if (f.isEmpty())
			continue;
		auto it = m_mediaCache.constFind(f);
		known.append({f, it != m_mediaCache.constEnd() ? it->first : kUnknownStamp});
		m_checking.insert(f);
	}
	auto cancel = m_cancel;
	m_io.start([this, cancel, known, done]() {
		if (*cancel)
			return;
		const Checked checked = checkFiles(known, cancel.get());
		if (*cancel)
			return;
		QMetaObject::invokeMethod(
			this,
			[this, checked, done]() {
				applyChecked(checked);
				if (done)
					done();
			},
			Qt::QueuedConnection);
	});
}

void AlertEngine::applyChecked(const Checked &checked)
{
	bool any = false;
	for (const CheckedFile &f : checked) {
		m_checking.remove(f.path);
		if (f.unchanged)
			continue;
		m_mediaCache.insert(f.path, {f.stamp, f.info});
		any = true;
	}
	if (any)
		emit changed();
}

QStringList AlertEngine::mediaFilesFor(const AlertItem &item) const
{
	KindRule r = rule(item.kind);
	if (item.kind == QLatin1String("resub") && r.video.isEmpty())
		r = rule(QStringLiteral("sub"));
	QStringList files;
	if (!r.video.isEmpty())
		files << r.video;
	if (!r.audio.isEmpty())
		files << r.audio;
	return files;
}

QStringList AlertEngine::mappedFiles() const
{
	QStringList files;
	for (const KindRule &r : m_rules) {
		if (!r.video.isEmpty() && !files.contains(r.video))
			files << r.video;
		if (!r.audio.isEmpty() && !files.contains(r.audio))
			files << r.audio;
	}
	return files;
}

void AlertEngine::prepareMedia(const AlertItem &item, QObject *context, std::function<void()> done)
{
	QPointer<QObject> ctx(context);
	checkInBackground(mediaFilesFor(item), [ctx, done]() {
		if (ctx && done)
			done();
	});
}

QSize AlertEngine::canvasSize() const
{
	if (!m_studio)
		return QSize(1920, 1080);
	const engine::VideoConfig &v = m_studio->settings().profile().video;
	return QSize(int(v.baseWidth), int(v.baseHeight));
}

engine::AlertCue AlertEngine::cueFor(const AlertItem &item, QString *error) const
{
	engine::AlertCue cue;
	KindRule r = rule(item.kind);
	KindRule media = r;
	if (item.kind == QLatin1String("resub") && r.video.isEmpty())
		media = rule(QStringLiteral("sub"));
	if (media.video.isEmpty()) {
		if (error)
			*error = QStringLiteral("No clip is chosen for %1 alerts.").arg(alertKindLabel(item.kind).toLower());
		return cue;
	}
	const MediaInfo v = this->media(media.video);
	if (!v.ok && !v.checking) {
		if (error)
			*error = QStringLiteral("Clip: %1").arg(v.problem);
		return cue;
	}
	if (!media.audio.isEmpty()) {
		const MediaInfo a = this->media(media.audio);
		if (!a.ok && !a.checking) {
			if (error)
				*error = QStringLiteral("Sound: %1").arg(a.problem);
			return cue;
		}
	}
	const QSize canvas = canvasSize();
	const Placement p = place(m_layout, canvas, QSize(v.width, v.height));
	cue.videoFile = media.video;
	cue.audioFile = media.audio;
	cue.volume = (m_masterVolume / 100.0) * (r.volume / 100.0);
	cue.videoTransform = p.video;
	cue.captionTransform = p.caption;
	cue.caption = m_layout.caption && !r.caption.trimmed().isEmpty() ? renderCaption(r.caption, item) : QString();
	const double unit = canvas.height() / 1080.0;
	const double clipW = (v.width > 0 ? v.width : 768) * p.video.scaleX;
	const int extentW = int(std::clamp(std::max(clipW * 1.5, 640.0 * unit), 200.0, canvas.width() * 0.9));
	const QJsonObject text{
		{QStringLiteral("font"),
		 QJsonObject{{QStringLiteral("face"), m_layout.font},
			     {QStringLiteral("size"), p.captionPx},
			     {QStringLiteral("style"), m_layout.bold ? QStringLiteral("Bold") : QStringLiteral("Regular")},
			     {QStringLiteral("flags"), m_layout.bold ? 1 : 0}}},
		{QStringLiteral("color"), bgr(m_layout.color)},
		{QStringLiteral("opacity"), 100},
		{QStringLiteral("gradient"), false},
		{QStringLiteral("bk_opacity"), 0},
		{QStringLiteral("outline"), m_layout.outlineSize > 0},
		{QStringLiteral("outline_size"), int(std::lround(m_layout.outlineSize * unit))},
		{QStringLiteral("outline_color"), bgr(m_layout.outline)},
		{QStringLiteral("outline_opacity"), 100},
		{QStringLiteral("align"), QStringLiteral("center")},
		{QStringLiteral("valign"), QStringLiteral("top")},
		{QStringLiteral("antialiasing"), true},
		{QStringLiteral("extents"), true},
		{QStringLiteral("extents_wrap"), true},
		{QStringLiteral("extents_cx"), extentW},
		{QStringLiteral("extents_cy"), int(p.captionPx * 3)},
	};
	cue.captionSettingsJson = compact(text);
	return cue;
}

AlertItem AlertEngine::testItem(const QString &kindKey) const
{
	const twitch::ActivityEvent e =
		events::makeTestEvent(kindKey == QLatin1String("bits") ? QStringLiteral("cheer") : kindKey);
	AlertItem item;
	item.kind = kindKey;
	item.test = true;
	item.name = cleanName(e.userName);
	item.amount = e.amount;
	item.tier = e.detail.left(20);
	item.received = QDateTime::currentDateTimeUtc();
	return item;
}

// --- on stream: Twitch Alerts and the alert scene -----------------------------------------

bool AlertEngine::twitchAlertsVisible() const
{
	for (const TwitchAlertsSource &t : m_twitch)
		if (!t.visibleScenes.isEmpty())
			return true;
	return false;
}

bool AlertEngine::twitchAlertsHiddenByStudio() const
{
	return !m_twitchRecords.value(m_studio ? m_studio->activeCollection() : QString()).toArray().isEmpty();
}

bool AlertEngine::setEnabled(bool on, QString *error)
{
	if (on && twitchAlertsVisible()) {
		if (error)
			*error = QStringLiteral("Twitch Alerts is still in your scenes. Switch to Studio alerts first, so "
						"alerts do not play twice.");
		return false;
	}
	if (m_enabled == on)
		return true;
	m_enabled = on;
	// Turning alerts off also drops what is waiting; the alert that is playing finishes.
	if (!on && !m_pending.empty()) {
		while (!m_pending.empty()) {
			AlertItem item = m_pending.front();
			m_pending.pop_front();
			item.status = AlertStatus::Cleared;
			item.note = QStringLiteral("Alerts were turned off.");
			toHistory(item);
		}
		m_loadedId = 0;
		emit queueChanged();
	}
	savePrefs();
	log::info("Studio alerts on stream: %s.", on ? "on" : "off");
	emit changed();
	return true;
}

bool AlertEngine::useStudioAlerts(QString *error)
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	if (!e) {
		if (error)
			*error = QStringLiteral("The engine is not running.");
		return false;
	}
	const QString collection = m_studio->activeCollection();
	QJsonArray record = m_twitchRecords.value(collection).toArray();
	int hidden = 0;
	for (const TwitchAlertsSource &t : m_twitch) {
		for (const engine::SceneInfo &s : e->scenes())
			for (const engine::SceneItemInfo &it : e->sceneItems(s.uuid)) {
				if (it.sourceUuid != t.sourceUuid || !it.visible)
					continue;
				if (!e->setItemVisible(s.uuid, it.id, false))
					continue;
				record.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("item")},
							  {QStringLiteral("source"), t.sourceUuid},
							  {QStringLiteral("scene"), s.uuid},
							  {QStringLiteral("item"), QString::number(it.id)}});
				++hidden;
			}
		const QJsonObject st = parseObject(e->sourceSettingsJson(t.sourceUuid));
		if (!st.value(QStringLiteral("shutdown")).toBool(false)) {
			QString why;
			if (e->updateSourceSettings(t.sourceUuid, compact({{QStringLiteral("shutdown"), true}}), &why))
				record.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("shutdown")},
							  {QStringLiteral("source"), t.sourceUuid},
							  {QStringLiteral("was"), false}});
		}
	}
	m_twitchRecords.insert(collection, record);
	m_enabled = true;
	savePrefs();
	log::info("Studio alerts chosen: Twitch Alerts hidden in %d scene item(s); it unloads while hidden.", hidden);
	scan();
	emit changed();
	return true;
}

bool AlertEngine::restoreTwitchAlerts(QString *error)
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	if (!e) {
		if (error)
			*error = QStringLiteral("The engine is not running.");
		return false;
	}
	const QString collection = m_studio->activeCollection();
	const QJsonArray record = m_twitchRecords.value(collection).toArray();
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
	m_twitchRecords.remove(collection);
	// One alert system at a time.
	m_enabled = false;
	clearPending();
	if (m_current.id)
		finish(AlertStatus::Skipped, QStringLiteral("Twitch Alerts was restored."));
	savePrefs();
	log::info("Twitch Alerts restored; Studio alerts are off.");
	scan();
	emit changed();
	return true;
}

QJsonObject AlertEngine::sceneRecord() const
{
	return m_sceneRecords.value(m_studio ? m_studio->activeCollection() : QString()).toObject();
}

void AlertEngine::setSceneRecord(const QJsonObject &record)
{
	if (!m_studio)
		return;
	m_sceneRecords.insert(m_studio->activeCollection(), record);
	savePrefs();
}

QString AlertEngine::alertSceneUuid() const
{
	const QString uuid = sceneRecord().value(QStringLiteral("scene")).toString();
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	if (!e || uuid.isEmpty())
		return QString();
	for (const engine::SceneInfo &s : e->scenes())
		if (s.uuid == uuid)
			return uuid;
	return QString();
}

bool AlertEngine::alertSceneReady() const
{
	return m_stage && m_stage->valid();
}

bool AlertEngine::createAlertScene(QString *error)
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	if (!e || m_studio->activeCollection().isEmpty()) {
		if (error)
			*error = QStringLiteral("Open a scene collection first.");
		return false;
	}
	QJsonObject rec = sceneRecord();
	QString scene = alertSceneUuid();
	if (scene.isEmpty()) {
		scene = e->createScene(e->uniqueSourceName(QString::fromLatin1(kSceneName)), error);
		if (scene.isEmpty())
			return false;
		rec = QJsonObject{{QStringLiteral("scene"), scene}};
	}
	auto itemExists = [&](const char *key) {
		const qint64 id = rec.value(QLatin1String(key)).toString().toLongLong();
		for (const engine::SceneItemInfo &it : e->sceneItems(scene))
			if (it.id == id)
				return true;
		return false;
	};
	const QString media = compact(mediaSettings());
	struct Layer {
		const char *key;
		const char *type;
		const char *name;
		QString settings;
	};
	// Bottom to top: sound, picture, caption.
	const Layer layers[] = {{"audio", "ffmpeg_source", "Alert sound", media},
				{"video", "ffmpeg_source", "Alert picture", media},
				{"caption", "text_gdiplus", "Alert caption", compact({{QStringLiteral("text"), QString()}})}};
	for (const Layer &l : layers) {
		if (itemExists(l.key))
			continue;
		QString why;
		const int64_t id = e->addSource(scene, QString::fromLatin1(l.type), QString::fromLatin1(l.name), l.settings, &why);
		if (id <= 0) {
			if (error)
				*error = QStringLiteral("The %1 layer could not be added: %2").arg(QString::fromLatin1(l.name), why);
			return false;
		}
		e->setItemVisible(scene, id, false);
		e->setItemLocked(scene, id, true);
		rec.insert(QLatin1String(l.key), QString::number(id));
	}
	setSceneRecord(rec);
	bindStage();
	applyProgramMonitoring();
	log::info("Studio alerts scene ready.");
	scan();
	emit changed();
	return alertSceneReady();
}

bool AlertEngine::addAlertsToScene(const QString &sceneUuid, QString *error)
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	const QString alerts = alertSceneUuid();
	if (!e || alerts.isEmpty()) {
		if (error)
			*error = QStringLiteral("Create the Studio alerts scene first.");
		return false;
	}
	for (const engine::SceneItemInfo &it : e->sceneItems(sceneUuid))
		if (it.sourceUuid == alerts) {
			if (!it.visible)
				e->setItemVisible(sceneUuid, it.id, true);
			return true;
		}
	if (e->addExistingScene(sceneUuid, alerts, error) <= 0)
		return false;
	scan();
	emit changed();
	return true;
}

QStringList AlertEngine::scenesWithAlerts() const
{
	QStringList out;
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	const QString alerts = alertSceneUuid();
	if (!e || alerts.isEmpty())
		return out;
	for (const engine::SceneInfo &s : e->scenes())
		for (const engine::SceneItemInfo &it : e->sceneItems(s.uuid))
			if (it.sourceUuid == alerts && it.visible) {
				out << s.name;
				break;
			}
	return out;
}

bool AlertEngine::alertsOnProgram() const
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	const QString alerts = alertSceneUuid();
	return e && !alerts.isEmpty() && e->sourceOnProgram(alerts);
}

void AlertEngine::setMonitorProgramSound(bool on)
{
	m_monitorProgram = on;
	savePrefs();
	applyProgramMonitoring();
	emit changed();
}

void AlertEngine::applyProgramMonitoring()
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	const QString scene = alertSceneUuid();
	if (!e || scene.isEmpty())
		return;
	const QJsonObject rec = sceneRecord();
	const qint64 audio = rec.value(QStringLiteral("audio")).toString().toLongLong();
	const qint64 video = rec.value(QStringLiteral("video")).toString().toLongLong();
	for (const engine::SceneItemInfo &it : e->sceneItems(scene))
		if (it.id == audio || it.id == video) {
			QString why;
			e->setMonitoring(it.sourceUuid, m_monitorProgram, &why);
		}
}

void AlertEngine::bindStage()
{
	m_stage.reset();
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	const QString scene = alertSceneUuid();
	if (!e || scene.isEmpty())
		return;
	const QJsonObject rec = sceneRecord();
	QString why;
	engine::AlertStage *stage = e->bindAlertStage(scene, rec.value(QStringLiteral("video")).toString().toLongLong(),
						      rec.value(QStringLiteral("audio")).toString().toLongLong(),
						      rec.value(QStringLiteral("caption")).toString().toLongLong(), &why);
	if (!stage) {
		log::warn("Studio alerts scene needs repair: %s", qUtf8Printable(why));
		return;
	}
	m_stage.reset(stage);
}

void AlertEngine::scheduleScan()
{
	m_scanTimer.start();
}

void AlertEngine::scan()
{
	engine::BroadcastEngine *e = m_studio ? m_studio->engine() : nullptr;
	if (!e)
		return;
	QHash<QString, QStringList> visibleIn;
	for (const engine::SceneInfo &s : e->scenes())
		for (const engine::SceneItemInfo &it : e->sceneItems(s.uuid))
			if (it.visible)
				visibleIn[it.sourceUuid] << s.name;
	QVector<TwitchAlertsSource> found;
	for (const engine::SceneItemInfo &src : e->allSources()) {
		if (!src.typeId.startsWith(QLatin1String("browser_source")))
			continue;
		const QJsonObject st = parseObject(e->sourceSettingsJson(src.sourceUuid));
		const bool held = isTwitchAlertsUrl(st.value(QLatin1String(migration::kReviewUrlKey)).toString());
		if (!held && !isTwitchAlertsUrl(st.value(QStringLiteral("url")).toString()))
			continue;
		found.append({src.sourceUuid, src.name, visibleIn.value(src.sourceUuid), held});
	}
	bool same = found.size() == m_twitch.size();
	for (int i = 0; same && i < found.size(); ++i)
		same = found[i].sourceUuid == m_twitch[i].sourceUuid && found[i].name == m_twitch[i].name &&
		       found[i].visibleScenes == m_twitch[i].visibleScenes && found[i].heldForReview == m_twitch[i].heldForReview;
	if (!m_stage || !m_stage->valid()) {
		if (!alertSceneUuid().isEmpty())
			bindStage();
	}
	if (same)
		return;
	m_twitch = found;
	emit changed();
}

// --- queue -------------------------------------------------------------------------------

void AlertEngine::onBus(const events::BusEvent &event)
{
	// Test events from the bus (Activity "Send test event", chat tests) never
	// play on the program; test alerts come only from playTestOnProgram().
	if (event.isTest())
		return;
	intake(event, false);
}

void AlertEngine::qaIntake(const events::BusEvent &event)
{
	intake(event, true);
}

void AlertEngine::intake(const events::BusEvent &event, bool test)
{
	const QString key = kindKeyFor(event.kind);
	if (key.isEmpty())
		return;
	if (!m_enabled || twitchAlertsVisible()) {
		++m_ignored;
		return;
	}
	const KindRule r = rule(key);
	const bool hasClip = !r.video.isEmpty() || (key == QLatin1String("resub") && !rule(QStringLiteral("sub")).video.isEmpty());
	if (!r.enabled || !hasClip) {
		++m_ignored;
		return;
	}
	const twitch::ActivityEvent &t = event.twitch;
	const bool thresholded = key == QLatin1String("bits") || key == QLatin1String("gift") || key == QLatin1String("raid");
	if (thresholded && r.minAmount > 0 && t.amount < r.minAmount) {
		++m_ignored;
		return;
	}
	if (key == QLatin1String("follow")) {
		const QString who = !t.userId.isEmpty() ? t.userId : t.userLogin.toLower();
		if (!who.isEmpty()) {
			if (m_followed.contains(who)) {
				++m_ignored;
				return;
			}
			m_followed.insert(who);
			m_followedOrder.push_back(who);
			while (int(m_followedOrder.size()) > kMaxFollowMemory) {
				m_followed.remove(m_followedOrder.front());
				m_followedOrder.pop_front();
			}
		}
	}
	if (key == QLatin1String("gift") && !t.groupId.isEmpty()) {
		if (m_gifts.contains(t.groupId)) {
			++m_ignored;
			return;
		}
		m_gifts.insert(t.groupId);
		m_giftsOrder.push_back(t.groupId);
		while (int(m_giftsOrder.size()) > kMaxGiftMemory) {
			m_gifts.remove(m_giftsOrder.front());
			m_giftsOrder.pop_front();
		}
	}
	AlertItem item;
	item.kind = key;
	item.test = test;
	item.name = cleanName(t.userName.isEmpty() ? t.userLogin : t.userName);
	if (item.name.isEmpty())
		item.name = QStringLiteral("Anonymous");
	item.amount = std::max(0, t.amount);
	item.tier = cleanName(t.detail).left(20);
	enqueue(item, false);
}

void AlertEngine::enqueue(AlertItem item, bool front)
{
	item.id = m_nextId++;
	item.status = AlertStatus::Pending;
	if (!item.received.isValid())
		item.received = QDateTime::currentDateTimeUtc();
	if (!front && item.kind == QLatin1String("follow") && !item.replay) {
		// A burst of follows becomes one alert.
		int pendingFollows = 0;
		AlertItem *last = nullptr;
		for (AlertItem &p : m_pending)
			if (p.kind == QLatin1String("follow") && !p.replay && p.test == item.test) {
				++pendingFollows;
				last = &p;
			}
		if (pendingFollows >= 3 && last) {
			last->others += 1 + item.others;
			++m_merged;
			emit queueChanged();
			return;
		}
	}
	if (front)
		m_pending.push_front(item);
	else
		m_pending.push_back(item);
	while (int(m_pending.size()) > kMaxPending) {
		// Drop the oldest waiting alert (never the one asked for at the front).
		auto victim = front ? std::next(m_pending.begin()) : m_pending.begin();
		AlertItem dropped = *victim;
		m_pending.erase(victim);
		if (dropped.id == m_loadedId)
			m_loadedId = 0;
		dropped.status = AlertStatus::Missed;
		dropped.note = QStringLiteral("Dropped: too many alerts at once.");
		++m_dropped;
		toHistory(dropped);
	}
	if (!m_tick.isActive())
		m_tick.start();
	emit queueChanged();
}

QVector<AlertItem> AlertEngine::pending() const
{
	return QVector<AlertItem>(m_pending.begin(), m_pending.end());
}

QVector<AlertItem> AlertEngine::history() const
{
	return QVector<AlertItem>(m_history.begin(), m_history.end());
}

engine::AlertPlayback AlertEngine::stagePlayback() const
{
	return m_stage ? m_stage->playback() : engine::AlertPlayback{};
}

qint64 AlertEngine::currentElapsedMs() const
{
	return m_current.id && m_playClock.isValid() ? m_playClock.elapsed() : 0;
}

void AlertEngine::toHistory(AlertItem item)
{
	m_history.push_front(item);
	while (int(m_history.size()) > kMaxHistory)
		m_history.pop_back();
}

void AlertEngine::setPaused(bool paused)
{
	if (m_paused == paused)
		return;
	m_paused = paused;
	if (!paused && !m_tick.isActive())
		m_tick.start();
	emit queueChanged();
}

void AlertEngine::skip()
{
	if (m_current.id)
		finish(AlertStatus::Skipped, QStringLiteral("Skipped by you."));
}

void AlertEngine::clearPending()
{
	while (!m_pending.empty()) {
		AlertItem item = m_pending.front();
		m_pending.pop_front();
		item.status = AlertStatus::Cleared;
		item.note = QStringLiteral("Cleared by you.");
		toHistory(item);
	}
	m_loadedId = 0;
	emit queueChanged();
}

bool AlertEngine::replay(quint64 historyId, QString *error)
{
	for (const AlertItem &h : m_history) {
		if (h.id != historyId)
			continue;
		if (!alertSceneReady()) {
			if (error)
				*error = QStringLiteral("Create the Studio alerts scene first.");
			return false;
		}
		AlertItem again = h;
		again.replay = true;
		again.note.clear();
		again.started = QDateTime();
		again.received = QDateTime::currentDateTimeUtc();
		enqueue(again, false);
		return true;
	}
	if (error)
		*error = QStringLiteral("That alert is no longer in the list.");
	return false;
}

bool AlertEngine::playTestOnProgram(const QString &kindKey, QString *error)
{
	if (!alertKindKeys().contains(kindKey))
		return false;
	if (!alertSceneReady()) {
		if (error)
			*error = QStringLiteral("Create the Studio alerts scene first.");
		return false;
	}
	if (!alertsOnProgram()) {
		if (error)
			*error = QStringLiteral("Studio alerts are not in the program scene. Add them to the scene you are "
						"showing first.");
		return false;
	}
	QString why;
	cueFor(testItem(kindKey), &why);
	if (!why.isEmpty()) {
		if (error)
			*error = why;
		return false;
	}
	enqueue(testItem(kindKey), true);
	log::info("Test alert queued for the program (%s).", qUtf8Printable(kindKey));
	return true;
}

bool AlertEngine::playFromRule(const QString &kindKey, const QString &name, int amount, bool test, QString *error)
{
	auto fail = [error](const QString &why) {
		if (error)
			*error = why;
		return false;
	};
	if (!alertKindKeys().contains(kindKey))
		return fail(QStringLiteral("Unknown alert."));
	if (!m_enabled)
		return fail(QStringLiteral("Studio alerts are turned off."));
	if (twitchAlertsVisible())
		return fail(QStringLiteral("Twitch Alerts is in charge of alerts."));
	AlertItem item = testItem(kindKey);
	item.test = test;
	item.name = cleanName(name);
	if (item.name.isEmpty())
		item.name = QStringLiteral("Someone");
	item.amount = std::max(0, amount);
	QString why;
	cueFor(item, &why);
	if (!why.isEmpty())
		return fail(why);
	enqueue(item, false);
	return true;
}

QString AlertEngine::replayBlocker(const QString &kindKey) const
{
	if (!alertKindKeys().contains(kindKey))
		return QStringLiteral("This kind of event has no alert.");
	if (!m_enabled)
		return QStringLiteral("Studio alerts are turned off.");
	if (twitchAlertsVisible())
		return QStringLiteral("Twitch Alerts is in charge of alerts.");
	if (!alertSceneReady())
		return QStringLiteral("Create the Studio alerts scene first.");
	QString why;
	cueFor(testItem(kindKey), &why);
	return why;
}

bool AlertEngine::replayActivity(const QString &kindKey, const QString &name, int amount, const QString &tier, bool test,
				 QString *error)
{
	const QString blocker = replayBlocker(kindKey);
	if (!blocker.isEmpty()) {
		if (error)
			*error = blocker;
		return false;
	}
	AlertItem item = testItem(kindKey);
	item.test = test;
	item.replay = true;
	item.name = cleanName(name);
	if (item.name.isEmpty())
		item.name = QStringLiteral("Someone");
	item.amount = std::max(0, amount);
	item.tier = cleanName(tier).left(20);
	enqueue(item, false);
	return true;
}

void AlertEngine::tick()
{
	if (m_current.id) {
		const engine::AlertPlayback pb = m_stage ? m_stage->playback() : engine::AlertPlayback{};
		const qint64 elapsed = m_playClock.elapsed();
		if (!m_stage || !m_stage->valid()) {
			finish(AlertStatus::Failed, QStringLiteral("The alerts scene was removed while playing."));
			return;
		}
		auto running = [](engine::MediaState s) {
			return s == engine::MediaState::Playing || s == engine::MediaState::Opening ||
			       s == engine::MediaState::Buffering;
		};
		if (pb.video == engine::MediaState::Playing || pb.audio == engine::MediaState::Playing)
			m_sawPlaying = true;
		if (pb.video == engine::MediaState::Error || pb.audio == engine::MediaState::Error) {
			finish(AlertStatus::Failed, QStringLiteral("The clip could not be played."));
			return;
		}
		if (!pb.onProgram && elapsed > 250) {
			finish(AlertStatus::Skipped, QStringLiteral("Cut short: the alerts left the program scene."));
			return;
		}
		if (!m_sawPlaying && elapsed > 3000) {
			finish(AlertStatus::Failed, QStringLiteral("The clip did not start."));
			return;
		}
		const bool done = m_sawPlaying && elapsed > 400 && !running(pb.video) &&
				  (pb.audio == engine::MediaState::None || !running(pb.audio));
		if (done) {
			finish(AlertStatus::Played, QString());
			return;
		}
		if (elapsed >= m_limitMs) {
			const bool cut = rule(m_current.kind).maxSeconds > 0;
			finish(AlertStatus::Played, cut ? QString() : QStringLiteral("Stopped at the time limit."));
		}
		return;
	}
	startNext();
}

void AlertEngine::startNext()
{
	if (m_pending.empty()) {
		m_tick.stop();
		m_tick.setInterval(kTickMs);
		return;
	}
	if (m_paused || (m_gapClock.isValid() && m_gapClock.elapsed() < m_gapMs)) {
		m_tick.setInterval(kTickMs);
		// A loaded alert held here gets its full readiness time once it may
		// play: the clock counts from when play can resume (AUT-3).
		if (m_loadedId == m_pending.front().id)
			m_loadedAt.start();
		return;
	}
	AlertItem &next = m_pending.front();
	const qint64 age = next.received.msecsTo(QDateTime::currentDateTimeUtc());
	const bool ready = m_stage && m_stage->valid();
	if (!ready || !alertsOnProgram()) {
		m_tick.setInterval(kTickMs);
		if (m_loadedId == next.id)
			m_loadedAt.start(); // AUT-3, as above
		if (age > qint64(m_holdSeconds) * 1000) {
			AlertItem item = next;
			m_pending.pop_front();
			m_loadedId = 0;
			item.status = AlertStatus::Missed;
			item.note = ready ? QStringLiteral("Studio alerts were not in the program scene.")
					  : QStringLiteral("The Studio alerts scene is not set up.");
			toHistory(item);
			emit queueChanged();
		}
		return;
	}
	if (m_loadedId != next.id) {
		// Files are read on the worker thread first (they may have changed).
		if (m_preparedId != next.id) {
			// A file check that hangs (a sleeping network share) must not make
			// the alert play minutes late (AUT-2). Counted from the start of its
			// own check, not from when it arrived, so a long queue is not
			// mistaken for a slow drive.
			if (m_preparingId == next.id && m_prepareClock.isValid() && m_prepareClock.elapsed() > kPrepareTimeoutMs) {
				AlertItem item = next;
				m_pending.pop_front();
				item.status = AlertStatus::Missed;
				item.note = QStringLiteral("Its files could not be checked in time.");
				toHistory(item);
				log::warn("Alert not played (%s): file check took longer than %d s.", qUtf8Printable(item.kind),
					  kPrepareTimeoutMs / 1000);
				emit queueChanged();
				return;
			}
			if (m_preparingId != next.id) {
				m_preparingId = next.id;
				m_prepareClock.start();
				const quint64 id = next.id;
				const quint64 generation = ++m_prepareGeneration;
				prepareMedia(next, this, [this, id, generation]() {
					// A newer check (files remapped meanwhile) owns the result (AUT-4).
					if (m_preparingId == id && generation == m_prepareGeneration) {
						m_preparingId = 0;
						m_preparedId = id;
					}
				});
			}
			return;
		}
		QString why;
		const engine::AlertCue cue = cueFor(next, &why);
		if (why.isEmpty())
			m_stage->load(cue, &why);
		if (!why.isEmpty()) {
			AlertItem item = next;
			m_pending.pop_front();
			m_preparedId = 0;
			item.status = AlertStatus::Failed;
			item.note = why;
			toHistory(item);
			log::warn("Alert not played (%s): %s", qUtf8Printable(item.kind), qUtf8Printable(why));
			emit queueChanged();
			return;
		}
		next.caption = cue.caption;
		m_loadedId = next.id;
		m_loadedAt.start();
		m_tick.setInterval(kReadyPollMs);
		return;
	}
	if (!m_stage->ready()) {
		if (m_loadedAt.elapsed() < kReadyTimeoutMs)
			return;
		m_stage->stop();
		AlertItem item = next;
		m_pending.pop_front();
		m_loadedId = 0;
		m_preparedId = 0;
		m_tick.setInterval(kTickMs);
		item.status = AlertStatus::Failed;
		item.note = QStringLiteral("The clip was not ready to play within %1 seconds.").arg(kReadyTimeoutMs / 1000);
		toHistory(item);
		log::warn("Alert not played (%s): not ready after %d ms.", qUtf8Printable(item.kind), kReadyTimeoutMs);
		emit queueChanged();
		return;
	}
	const qint64 readyMs = m_loadedAt.elapsed();
	QString why;
	if (!m_stage->play(&why)) {
		m_loadedId = 0; // load again on the next tick
		m_tick.setInterval(kTickMs);
		log::warn("Alert stage: %s", qUtf8Printable(why));
		return;
	}
	m_tick.setInterval(kTickMs);
	m_lastReadyMs = readyMs;
	m_current = next;
	m_pending.pop_front();
	m_current.status = AlertStatus::Playing;
	m_current.started = QDateTime::currentDateTimeUtc();
	m_playClock.start();
	m_sawPlaying = false;
	const KindRule r = rule(m_current.kind);
	KindRule mediaRule = r;
	if (m_current.kind == QLatin1String("resub") && r.video.isEmpty())
		mediaRule = rule(QStringLiteral("sub"));
	const double seconds = std::max(media(mediaRule.video).seconds,
					mediaRule.audio.isEmpty() ? -1.0 : media(mediaRule.audio).seconds);
	const qint64 clipMs = seconds > 0 ? qint64(seconds * 1000.0) : 15000;
	m_limitMs = r.maxSeconds > 0 ? std::min<qint64>(clipMs, qint64(r.maxSeconds) * 1000) : clipMs + 2500;
	log::info("Alert playing: %s%s, ready %lld ms after loading.", qUtf8Printable(m_current.kind),
		  m_current.test ? " (test)" : "", static_cast<long long>(readyMs));
	emit queueChanged();
}

void AlertEngine::finish(AlertStatus status, const QString &note)
{
	if (m_stage)
		m_stage->stop();
	AlertItem item = m_current;
	item.status = status;
	item.note = note;
	m_current = AlertItem();
	m_loadedId = 0;
	toHistory(item);
	m_gapClock.start();
	if (!m_pending.empty() && !m_tick.isActive())
		m_tick.start();
	emit queueChanged();
}

} // namespace spindle::alerts
