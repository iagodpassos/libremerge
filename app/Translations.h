// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QStringList>

class QTranslator;

namespace lm
{

QStringList uiLanguagePreferences();

/** Load the first supported language. English uses the source strings
    and needs no translator. */
bool loadUiTranslation(QTranslator &translator, const QStringList &languages);

} // namespace lm
