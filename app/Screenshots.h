// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QImage>
#include <QString>

class QPalette;

/*
 * The pictures of packaging/appstore/make_screenshots.sh: the App Store's,
 * the tips' review picture and the README's. A grab holds a window's
 * inside only; these draw what macOS draws around it.
 */
namespace lm
{

/** A window as macOS draws it, from its inside: under a title bar with its
    title and the three buttons, rounded and outlined, with a soft shadow
    in a transparent margin; in inside's device pixel ratio. */
QImage framedWindow(const QImage &inside, const QString &title, const QPalette &palette);

/** The README's top picture: two framed windows (framedWindow) on a card
    in the icon's colors, back up on the left and front down on the right
    over it. */
QImage heroPicture(const QImage &back, const QImage &front);

/** GitHub's social preview, 1280x640 pixels: icon, LibreMerge's name and
    what it does on the left, window (framedWindow) on the right, running
    off the edge, on the card of heroPicture. */
QImage socialPreview(const QImage &window, const QImage &icon);

/** dialog (framedWindow) in the middle of window, the picture window's
    size: the tips' window as their review picture shows it. */
QImage dialogOverWindow(const QImage &window, const QImage &dialog);

} // namespace lm
