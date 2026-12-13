// SPDX-License-Identifier: GPL-3.0-or-later
#include "Screenshots.h"

#include <QApplication>
#include <QFontMetricsF>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QtMath>

#include <algorithm>

namespace
{

constexpr qreal titleBar = 28;
constexpr qreal corner = 10;
// the transparent room around a framed window, for its shadow
constexpr qreal margin = 40;

QImage canvas(const QSizeF &size, qreal ratio)
{
	QImage image(QSize(qCeil(size.width() * ratio), qCeil(size.height() * ratio)),
		QImage::Format_ARGB32_Premultiplied);
	image.setDevicePixelRatio(ratio);
	image.fill(Qt::transparent);
	return image;
}

// a soft shadow under shape: the shape painted at 1/blur of the size and
// drawn back stretched, which smooths its edges over about blur points
void drawShadow(QPainter &painter, const QSizeF &area, const QRectF &shape, qreal blur, int alpha)
{
	QImage small(QSize(qCeil(area.width() / blur) + 2, qCeil(area.height() / blur) + 2),
		QImage::Format_ARGB32_Premultiplied);
	small.fill(Qt::transparent);
	{
		QPainter shadow(&small);
		shadow.setRenderHint(QPainter::Antialiasing);
		shadow.setPen(Qt::NoPen);
		shadow.setBrush(QColor(0, 0, 0, alpha));
		shadow.scale(1 / blur, 1 / blur);
		shadow.drawRoundedRect(shape, corner, corner);
	}
	painter.save();
	painter.setRenderHint(QPainter::SmoothPixmapTransform);
	painter.drawImage(QRectF(QPointF(0, 0), QSizeF(small.size()) * blur), small);
	painter.restore();
}

} // namespace

namespace lm
{

QImage framedWindow(const QImage &inside, const QString &title, const QPalette &palette)
{
	const qreal ratio = inside.devicePixelRatio();
	const QSizeF body = inside.deviceIndependentSize();
	const QRectF frame(margin, margin, body.width(), body.height() + titleBar);
	const QSizeF area(frame.width() + 2 * margin, frame.height() + 2 * margin);
	const bool dark = palette.window().color().lightness() < 128;

	QImage picture = canvas(area, ratio);
	QPainter painter(&picture);
	painter.setRenderHint(QPainter::Antialiasing);
	drawShadow(painter, area, frame.translated(0, 12), 16, dark ? 150 : 90);
	drawShadow(painter, area, frame.translated(0, 2), 4, dark ? 110 : 60);

	// the window: the title bar in its color, its inside under it
	QPainterPath shape;
	shape.addRoundedRect(frame, corner, corner);
	painter.save();
	painter.setClipPath(shape);
	painter.fillRect(frame, palette.window());
	painter.drawImage(QPointF(frame.left(), frame.top() + titleBar), inside);
	painter.setPen(QPen(dark ? QColor(0, 0, 0, 160) : QColor(0, 0, 0, 30), 1));
	painter.drawLine(QPointF(frame.left(), frame.top() + titleBar - 0.5),
		QPointF(frame.right(), frame.top() + titleBar - 0.5));
	painter.restore();

	// close, minimize and zoom
	const QColor buttons[] = { QColor(0xff, 0x5f, 0x57), QColor(0xfe, 0xbc, 0x2e),
		QColor(0x28, 0xc8, 0x40) };
	for (int i = 0; i < 3; ++i)
	{
		painter.setPen(QPen(buttons[i].darker(120), 0.5));
		painter.setBrush(buttons[i]);
		painter.drawEllipse(QPointF(frame.left() + 20 + 20 * i, frame.top() + titleBar / 2), 6, 6);
	}

	QFont font = QApplication::font();
	font.setWeight(QFont::DemiBold);
	painter.setFont(font);
	QColor text = palette.windowText().color();
	text.setAlphaF(0.85f);
	painter.setPen(text);
	// centered, unless that runs into the buttons: then right after them
	const QFontMetricsF metrics(font);
	const qreal left = std::max(frame.left() + (frame.width() - metrics.horizontalAdvance(title)) / 2,
		frame.left() + 76);
	const qreal width = frame.right() - 12 - left;
	painter.drawText(QRectF(left, frame.top(), width, titleBar), Qt::AlignLeft | Qt::AlignVCenter,
		metrics.elidedText(title, Qt::ElideMiddle, width));

	painter.setBrush(Qt::NoBrush);
	painter.setPen(QPen(dark ? QColor(255, 255, 255, 45) : QColor(0, 0, 0, 55), 1));
	painter.drawPath(shape);
	return picture;
}

QImage heroPicture(const QImage &back, const QImage &front)
{
	const qreal ratio = front.devicePixelRatio();
	// the windows' frames, without the margins of their shadows
	const QSizeF backSize = back.deviceIndependentSize() - QSizeF(2 * margin, 2 * margin);
	const QSizeF frontSize = front.deviceIndependentSize() - QSizeF(2 * margin, 2 * margin);
	const qreal padding = 64;
	const QPointF backAt(padding, padding);
	const QPointF frontAt(backAt.x() + backSize.width() + 0.12 * backSize.width() - frontSize.width(),
		backAt.y() + backSize.height() + 0.14 * backSize.height() - frontSize.height());
	const QSizeF area(std::max(backAt.x() + backSize.width(), frontAt.x() + frontSize.width()) + padding,
		std::max(backAt.y() + backSize.height(), frontAt.y() + frontSize.height()) + padding);

	QImage picture = canvas(area, ratio);
	QPainter painter(&picture);
	painter.setRenderHint(QPainter::Antialiasing);
	QLinearGradient sky(QPointF(0, 0), QPointF(area.width(), area.height()));
	sky.setColorAt(0, QColor(0x6c, 0xc4, 0xd2));
	sky.setColorAt(0.5, QColor(0x35, 0x86, 0xa6));
	sky.setColorAt(1, QColor(0x22, 0x45, 0x6c));
	painter.setPen(Qt::NoPen);
	painter.setBrush(sky);
	painter.drawRoundedRect(QRectF(QPointF(0, 0), area), 24, 24);
	painter.drawImage(backAt - QPointF(margin, margin), back);
	painter.drawImage(frontAt - QPointF(margin, margin), front);
	return picture;
}

QImage dialogOverWindow(const QImage &window, const QImage &dialog)
{
	QImage picture = window.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	picture.setDevicePixelRatio(window.devicePixelRatio());
	const QSizeF area = picture.deviceIndependentSize();
	const QSizeF size = dialog.deviceIndependentSize();
	QPainter painter(&picture);
	painter.drawImage(QPointF((area.width() - size.width()) / 2, (area.height() - size.height()) / 2),
		dialog);
	return picture;
}

} // namespace lm
