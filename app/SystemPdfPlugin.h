// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

namespace lm
{

/** Linux: where the Qt LibreMerge runs on reads no PDF (the AppImage's,
    which carries no Qt PDF module), the PDF files open through the
    distribution's own Qt PDF image plugin, when it is installed (Debian
    and Ubuntu's qt6-image-formats-plugin-pdf) and loads on this Qt. Called
    once, at startup. */
void useSystemPdfImagePlugin();

/** The distribution's plugin taken; empty when none is. */
QString systemPdfImagePlugin();

} // namespace lm
