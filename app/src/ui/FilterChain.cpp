// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/FilterChain.hpp"

#include "app/Studio.hpp"
#include "ui/Icons.hpp"
#include "ui/Widgets.hpp"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

namespace spindle::ui {

using namespace engine;

namespace {

// What each audio filter is for, in one line.
QString purpose(const QString &typeId)
{
	if (typeId.startsWith(QLatin1String("noise_suppress_filter")))
		return QStringLiteral("Removes steady background noise (RNNoise or Speex)");
	if (typeId.startsWith(QLatin1String("nvidia_audiofx_filter")))
		return QStringLiteral("NVIDIA Broadcast noise and room-echo removal (RTX GPUs)");
	if (typeId.startsWith(QLatin1String("noise_gate_filter")))
		return QStringLiteral("Closes the channel below a threshold");
	if (typeId.startsWith(QLatin1String("expander_filter")))
		return QStringLiteral("Softly lowers quiet parts (gentler than a gate)");
	if (typeId.startsWith(QLatin1String("upward_compressor_filter")))
		return QStringLiteral("Raises quiet parts");
	if (typeId.startsWith(QLatin1String("basic_eq_filter")))
		return QStringLiteral("Three-band EQ (low, mid, high)");
	if (typeId.startsWith(QLatin1String("compressor_filter")))
		return QStringLiteral("Evens out loud and quiet parts");
	if (typeId.startsWith(QLatin1String("limiter_filter")))
		return QStringLiteral("Hard ceiling that prevents clipping");
	if (typeId.startsWith(QLatin1String("gain_filter")))
		return QStringLiteral("Fixed level change in dB");
	return QString();
}

// The chain a voice usually needs, in processing order.
struct ChainStep {
	const char *prefix;
	const char *name;
	const char *settings;
};
const ChainStep kVoiceChain[] = {
	{"noise_suppress_filter", "Noise suppression", R"({"method":"rnnoise"})"},
	{"expander_filter", "Expander", nullptr},
	{"basic_eq_filter", "EQ", nullptr},
	{"compressor_filter", "Compressor", nullptr},
	{"limiter_filter", "Limiter", R"({"threshold":-3.0})"},
};

} // namespace

FilterChainWidget::FilterChainWidget(Studio *studio, bool audio, QWidget *parent)
	: QWidget(parent),
	  m_studio(studio),
	  m_audio(audio)
{
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(0, 0, 0, 0);
	lay->setSpacing(8);
	m_title = label(QString(), "PanelTitle", this);
	m_title->setTextFormat(Qt::PlainText);
	lay->addWidget(m_title);
	m_hint = label(QString(), "Hint", this);
	m_hint->setWordWrap(true);
	lay->addWidget(m_hint);

	m_list = new QListWidget(this);
	m_list->setAccessibleName(QStringLiteral("Filter chain, first filter processes first"));
	m_list->setMinimumHeight(150);
	m_list->setSelectionMode(QAbstractItemView::SingleSelection);
	lay->addWidget(m_list, 1);

	auto *bar = new QHBoxLayout;
	bar->setSpacing(6);
	m_add = new QToolButton(this);
	m_add->setText(QStringLiteral("Add filter"));
	m_add->setIcon(icon(QStringLiteral("plus")));
	m_add->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
	m_add->setPopupMode(QToolButton::InstantPopup);
	m_add->setProperty("menuButton", true);
	m_add->setAccessibleName(QStringLiteral("Add filter"));
	auto *menu = new QMenu(m_add);
	m_add->setMenu(menu);
	connect(menu, &QMenu::aboutToShow, this, [this, menu]() {
		menu->clear();
		for (const FilterTypeInfo &t : m_studio->engine()->filterTypes(m_audio)) {
			QAction *a = menu->addAction(t.displayName);
			a->setToolTip(purpose(t.id));
			const QString id = t.id;
			const QString name = t.displayName;
			connect(a, &QAction::triggered, this, [this, id, name]() { addFilter(id, name); });
		}
		menu->setToolTipsVisible(true);
	});
	bar->addWidget(m_add);
	m_voice = button(QStringLiteral("Voice chain…"), QStringLiteral("ghost"), this);
	m_voice->setToolTip(QStringLiteral("Adds noise suppression (RNNoise), expander, EQ, compressor and limiter in "
					   "that order; filters already present are kept"));
	m_voice->setVisible(audio);
	bar->addWidget(m_voice);
	bar->addStretch(1);
	m_up = toolButton(QStringLiteral("up"), QStringLiteral("Move earlier in the chain"), this);
	m_down = toolButton(QStringLiteral("down"), QStringLiteral("Move later in the chain"), this);
	m_edit = toolButton(QStringLiteral("settings"), QStringLiteral("Edit filter settings"), this);
	m_remove = toolButton(QStringLiteral("trash"), QStringLiteral("Remove filter"), this);
	for (QToolButton *b : {m_up, m_down, m_edit, m_remove})
		bar->addWidget(b);
	lay->addLayout(bar);

	connect(m_voice, &QPushButton::clicked, this, &FilterChainWidget::addVoiceChain);
	connect(m_up, &QToolButton::clicked, this, [this]() {
		const QString n = selectedName();
		if (!n.isEmpty() && m_studio->engine()->moveFilter(m_uuid, n, -1))
			m_studio->markDirty();
	});
	connect(m_down, &QToolButton::clicked, this, [this]() {
		const QString n = selectedName();
		if (!n.isEmpty() && m_studio->engine()->moveFilter(m_uuid, n, 1))
			m_studio->markDirty();
	});
	connect(m_edit, &QToolButton::clicked, this, [this]() {
		const QString n = selectedName();
		if (!n.isEmpty())
			m_studio->engine()->openFilterProperties(window(), m_uuid, n);
		m_studio->markDirty();
	});
	connect(m_list, &QListWidget::itemDoubleClicked, m_edit, &QToolButton::click);
	connect(m_remove, &QToolButton::clicked, this, [this]() {
		const QString n = selectedName();
		if (n.isEmpty())
			return;
		if (!confirm(this, QStringLiteral("Remove filter?"),
			     QStringLiteral("“%1” is removed from %2. Its settings are not kept.").arg(n, m_sourceName),
			     QStringLiteral("Remove filter")))
			return;
		if (m_studio->engine()->removeFilter(m_uuid, n))
			m_studio->markDirty();
	});
	connect(m_list, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
		if (m_updating)
			return;
		const QString n = item->data(Qt::UserRole).toString();
		if (m_studio->engine()->setFilterEnabled(m_uuid, n, item->checkState() == Qt::Checked))
			m_studio->markDirty();
	});
	connect(m_list, &QListWidget::currentRowChanged, this, [this]() {
		const int row = m_list->currentRow();
		const bool sel = row >= 0;
		const bool configurable = sel && m_list->item(row)->data(Qt::UserRole + 1).toBool();
		m_up->setEnabled(sel && row > 0);
		m_down->setEnabled(sel && row < m_list->count() - 1);
		m_edit->setEnabled(configurable);
		m_remove->setEnabled(sel);
	});
	connect(m_studio->engine(), &BroadcastEngine::filtersChanged, this, [this](const QString &uuid) {
		if (uuid == m_uuid)
			refresh();
	});
	setSource(QString(), QString());
}

void FilterChainWidget::setSource(const QString &sourceUuid, const QString &displayName)
{
	m_uuid = sourceUuid;
	m_sourceName = displayName;
	m_title->setText(sourceUuid.isEmpty() ? QStringLiteral("No source selected")
					      : QStringLiteral("Filters · %1").arg(displayName));
	refresh();
}

QString FilterChainWidget::selectedName() const
{
	const QListWidgetItem *item = m_list->currentItem();
	return item ? item->data(Qt::UserRole).toString() : QString();
}

void FilterChainWidget::refresh()
{
	const QString keep = selectedName();
	m_updating = true;
	m_list->clear();
	const QVector<FilterInfo> filters = m_uuid.isEmpty() ? QVector<FilterInfo>() : m_studio->engine()->filters(m_uuid);
	int keepRow = -1;
	for (const FilterInfo &f : filters) {
		QString text = f.name;
		if (!f.typeName.isEmpty() && f.typeName != f.name)
			text += QStringLiteral("  ·  ") + f.typeName;
		if (f.typeName.isEmpty())
			text += QStringLiteral("  ·  unavailable in this build (kept unchanged)");
		auto *item = new QListWidgetItem(text, m_list);
		item->setData(Qt::UserRole, f.name);
		item->setData(Qt::UserRole + 1, f.configurable);
		item->setToolTip(purpose(f.typeId));
		Qt::ItemFlags flags = Qt::ItemIsSelectable | Qt::ItemIsEnabled;
		// Any filter of a type this build provides can be bypassed, with or
		// without properties (Invert Polarity has none); a filter of an
		// unavailable type is kept exactly as it was (UIC-2).
		if (!f.typeName.isEmpty())
			flags |= Qt::ItemIsUserCheckable;
		item->setFlags(flags);
		item->setCheckState(f.enabled ? Qt::Checked : Qt::Unchecked);
		if (f.name == keep)
			keepRow = m_list->count() - 1;
	}
	m_updating = false;
	m_hint->setText(m_uuid.isEmpty()
				? QStringLiteral("Choose a source to see its filters.")
				: filters.isEmpty()
					  ? QStringLiteral("No filters. Filters process top to bottom; untick one to bypass it.")
					  : QStringLiteral("%1 filter(s), processed top to bottom. Untick to bypass; double-click "
							   "to edit.")
						    .arg(filters.size()));
	m_add->setEnabled(!m_uuid.isEmpty());
	m_voice->setEnabled(!m_uuid.isEmpty());
	m_list->setCurrentRow(keepRow);
	if (keepRow < 0) {
		for (QToolButton *b : {m_up, m_down, m_edit, m_remove})
			b->setEnabled(false);
	}
}

void FilterChainWidget::addFilter(const QString &typeId, const QString &displayName, const QString &settingsJson)
{
	QString error;
	if (!m_studio->engine()->addFilter(m_uuid, typeId, displayName, settingsJson, &error)) {
		showError(this, QStringLiteral("Filter not added"), error);
		return;
	}
	m_studio->markDirty();
	m_list->setCurrentRow(m_list->count() - 1);
}

void FilterChainWidget::addVoiceChain()
{
	const QVector<FilterTypeInfo> types = m_studio->engine()->filterTypes(true);
	QStringList present;
	for (const FilterInfo &f : m_studio->engine()->filters(m_uuid))
		present << f.typeId;
	QStringList planned;
	QVector<QPair<QString, const ChainStep *>> add;
	for (const ChainStep &step : kVoiceChain) {
		const QString prefix = QLatin1String(step.prefix);
		if (std::any_of(present.begin(), present.end(), [&](const QString &p) { return p.startsWith(prefix); }))
			continue;
		for (const FilterTypeInfo &t : types)
			if (t.id.startsWith(prefix)) {
				add.append({t.id, &step});
				planned << QLatin1String(step.name);
				break;
			}
	}
	if (add.isEmpty()) {
		emit m_studio->notify(QStringLiteral("info"), QStringLiteral("%1 already has every voice-chain filter.").arg(m_sourceName));
		return;
	}
	if (!confirm(this, QStringLiteral("Add a voice chain?"),
		     QStringLiteral("Adds %1 to %2, after its existing filters. Each starts from its defaults; adjust the "
				    "thresholds to your microphone.")
			     .arg(planned.join(QStringLiteral(", ")), m_sourceName),
		     QStringLiteral("Add filters"), false))
		return;
	for (const auto &a : add)
		addFilter(a.first, QLatin1String(a.second->name),
			  a.second->settings ? QString::fromUtf8(a.second->settings) : QString());
}

FilterChainDialog::FilterChainDialog(Studio *studio, const QString &sourceUuid, const QString &sourceName, bool audio,
				     QWidget *parent)
	: QDialog(parent)
{
	setWindowTitle(QStringLiteral("Filters — %1").arg(sourceName));
	resize(560, 460);
	auto *lay = new QVBoxLayout(this);
	lay->setContentsMargins(16, 14, 16, 12);
	auto *chain = new FilterChainWidget(studio, audio, this);
	chain->setSource(sourceUuid, sourceName);
	lay->addWidget(chain, 1);
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
	lay->addWidget(buttons);
	applyDarkTitleBar(this);
}

} // namespace spindle::ui
