// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QStringList>
#include <QTranslator>
#include <memory>

namespace lm
{

QStringList uiLanguagePreferences();

/** Load the first supported language. English uses the source strings
    and needs no translator. */
bool loadUiTranslation(QTranslator &translator, const QStringList &languages);

/** Keep the two catalogs alive for as long as they are installed. */
class UiTranslations : public QObject
{
	Q_OBJECT
public:
	static UiTranslations *instance();
	void apply(const QStringList &languages);
	QString language() const;

signals:
	/** Both catalogs and the engine's interface language are ready. */
	void languageChanged();

private:
	std::unique_ptr<QTranslator> m_app;
	QTranslator m_qt;
};

/** Set persistent UI text at creation and again when the language changes.
    The connection goes away with the widget or action. */
template<typename F>
void translateUi(QObject *context, F update)
{
	update();
	QObject::connect(UiTranslations::instance(), &UiTranslations::languageChanged, context, update);
}

} // namespace lm
