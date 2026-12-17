// SPDX-License-Identifier: GPL-3.0-or-later
#include "Translations.h"

#include <QLocale>
#include <QSettings>
#include <QTranslator>

namespace lm
{

QStringList uiLanguagePreferences()
{
	const QString forced = qEnvironmentVariable("LIBREMERGE_LANGUAGE");
	const QString language = forced.isEmpty()
		? QSettings().value(QStringLiteral("Appearance/Language")).toString() : forced;
	return language.isEmpty() ? QLocale::system().uiLanguages() : QStringList{ language };
}

bool loadUiTranslation(QTranslator &translator, const QStringList &languages)
{
	// Passing the system locale straight to QTranslator would skip English
	// (no .qm file) and accept a later preference, e.g. German after English.
	for (const QString &tag : languages)
	{
		const QLocale candidate(tag);
		if (candidate.language() == QLocale::English)
			break;
		if (translator.load(candidate, QStringLiteral("libremerge"),
				QStringLiteral("_"), QStringLiteral(":/i18n")))
			return true;
	}
	return false;
}

} // namespace lm
