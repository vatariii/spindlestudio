// SPDX-License-Identifier: GPL-2.0-or-later
#include "engine/ObsTranslator.hpp"

#include <util/text-lookup.h>

#include <QFile>

namespace spindle::engine {

ObsTranslator::ObsTranslator(const QString &localeIni, QObject *parent) : QTranslator(parent)
{
	if (QFile::exists(localeIni))
		m_lookup = text_lookup_create(localeIni.toUtf8().constData());
}

ObsTranslator::~ObsTranslator()
{
	if (m_lookup)
		text_lookup_destroy(m_lookup);
}

QString ObsTranslator::translate(const char *, const char *sourceText, const char *, int) const
{
	if (!m_lookup || !sourceText || !*sourceText)
		return QString();
	const char *out = nullptr;
	if (text_lookup_getstr(m_lookup, sourceText, &out) && out)
		return QString::fromUtf8(out);
	return QString();
}

} // namespace spindle::engine
