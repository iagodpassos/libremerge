// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

namespace lm
{

/**
 * The files of options of the Options dialog's Import and Export buttons,
 * WinMerge's: an INI file with every option by its name under
 * "[WinMerge]" and its type under "[WinMerge.TypeInfo]". The options
 * LibreMerge keeps itself rather than in the engine's options go by
 * WinMerge's names as well, so that either application reads the other's
 * file; the ones only LibreMerge has are left alone by WinMerge, which
 * takes only the options it knows.
 */

/** COptionsMgr::ExportOptions, with those options too. As upstream's, it
    keeps what else a file already there has. */
bool exportOptions(const QString &path);

/** COptionsMgr::ImportOptions, with those options too: they are saved at
    once, and the filters, the colors and the light or dark mode take them
    (the language waits for the next start). False, and nothing changed,
    when the file cannot be read or has no options. */
bool importOptions(const QString &path);

} // namespace lm
