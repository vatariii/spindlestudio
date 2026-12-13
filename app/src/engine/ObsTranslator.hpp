// SPDX-License-Identifier: GPL-2.0-or-later
//
// The upstream properties view and Qt wrappers call tr() with OBS locale
// keys ("Basic.PropertiesWindow.SelectColor", "Browse", ...). This
// translator resolves those keys from the OBS locale file staged with the
// build (data/obs-studio/locale/en-US.ini). Spindle's own UI does not use
// tr(); its strings are plain English in Stage 1.
#pragma once

#include <QTranslator>

struct text_lookup;

namespace spindle::engine {

class ObsTranslator final : public QTranslator {
public:
	explicit ObsTranslator(const QString &localeIni, QObject *parent = nullptr);
	~ObsTranslator() override;

	bool isEmpty() const override { return m_lookup == nullptr; }
	QString translate(const char *context, const char *sourceText, const char *disambiguation,
			  int n) const override;

private:
	struct text_lookup *m_lookup = nullptr;
};

} // namespace spindle::engine
