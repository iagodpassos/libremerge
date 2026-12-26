// SPDX-License-Identifier: GPL-3.0-or-later
#include "Translations.h"
#include "EngineOptions.h"

#include <QCoreApplication>
#include <QLibraryInfo>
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
		QLocale candidate(tag);
		if (candidate.language() == QLocale::English)
			break;
		// macOS can pair the Simplified Chinese script with any region.
		if (candidate.language() == QLocale::Chinese
			&& candidate.script() == QLocale::SimplifiedHanScript)
			candidate = QLocale(QStringLiteral("zh_CN"));
		if (translator.load(candidate, QStringLiteral("libremerge"),
				QStringLiteral("_"), QStringLiteral(":/i18n")))
			return true;
	}
	return false;
}

UiTranslations *UiTranslations::instance()
{
	static UiTranslations translations;
	return &translations;
}

QString UiTranslations::language() const
{
	return m_app ? m_app->language() : QStringLiteral("en");
}

void UiTranslations::apply(const QStringList &languages)
{
	auto catalog = std::make_unique<QTranslator>();
	if (!loadUiTranslation(*catalog, languages))
		catalog.reset();
	if (m_app)
		QCoreApplication::removeTranslator(m_app.get());
	QCoreApplication::removeTranslator(&m_qt);
	m_app = std::move(catalog);
	if (m_app)
	{
		if (m_qt.load(QLocale(m_app->language()), QStringLiteral("qtbase"),
				QStringLiteral("_"), QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
			QCoreApplication::installTranslator(&m_qt);
		QCoreApplication::installTranslator(m_app.get());
	}
	lm::setInterfaceLanguage(language());
	emit languageChanged();
}

} // namespace lm
