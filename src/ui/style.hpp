/*
HyperDrive Companion
Copyright (C) 2026 Voidscape Development

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/
#pragma once

/*
 * What the dock and the settings dialog share: swatches, the line icons,
 * the status dot and an on/off switch. Colors come from OBS's theme (palette) where they can.
 */

#include <QAbstractButton>
#include <QByteArray>
#include <QColor>
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QString>
#include <QSvgRenderer>

#include "net/hyperdrive-client.hpp"
#include "text.hpp"

namespace style {

/** A rounded color swatch ("" for none) */
inline QIcon swatch(const QString &color, int size = 16)
{
	QPixmap pixmap(size, size);
	pixmap.fill(Qt::transparent);
	QPainter painter(&pixmap);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.setPen(QPen(QColor(128, 128, 128), 1));
	painter.setBrush(color.isEmpty() ? QBrush(Qt::NoBrush) : QBrush(QColor(color)));
	painter.drawRoundedRect(QRectF(1.5, 1.5, size - 3, size - 3), size / 4.0, size / 4.0);
	return QIcon(pixmap);
}

/** A 24x24 line icon from SVG path data, in a color */
inline QIcon icon(const char *paths, const QColor &color)
{
	QByteArray svg = "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' fill='none' stroke='" +
			 color.name().toUtf8() + "' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>" +
			 paths + "</svg>";
	QSvgRenderer renderer(svg);
	QPixmap pixmap(48, 48);
	pixmap.fill(Qt::transparent);
	QPainter painter(&pixmap);
	renderer.render(&painter);
	return QIcon(pixmap);
}

/** Green, orange or red */
inline QString statusColor(hd::ConnectionStatus status)
{
	return QString::fromLatin1(status == hd::ConnectionStatus::Connected    ? "#3dd68c"
				   : status == hd::ConnectionStatus::Connecting ? "#ff8a3d"
										: "#f2555a");
}

/** "Connected to %1", "Connecting to %1"... */
inline QString statusText(hd::ConnectionStatus status)
{
	return T(status == hd::ConnectionStatus::Connected    ? "HyperDrive.Status.Connected"
		 : status == hd::ConnectionStatus::Connecting ? "HyperDrive.Status.Connecting"
							      : "HyperDrive.Status.Disconnected");
}

/** "● Connected to localhost:5500", rich text */
inline QString status(hd::ConnectionStatus status, const QString &address)
{
	return QStringLiteral("<span style=\"color:%1\">●</span> ").arg(statusColor(status)) +
	       statusText(status).arg(address.toHtmlEscaped());
}

/** An on/off switch, in the theme's highlight color */
class Switch : public QAbstractButton {
public:
	explicit Switch(QWidget *parent = nullptr) : QAbstractButton(parent)
	{
		setCheckable(true);
		setCursor(Qt::PointingHandCursor);
		setFixedSize(sizeHint());
	}
	QSize sizeHint() const override { return {34, 20}; }

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter painter(this);
		painter.setRenderHint(QPainter::Antialiasing);
		painter.setPen(Qt::NoPen);
		painter.setOpacity(isEnabled() ? 1 : 0.5);
		painter.setBrush(isChecked() ? palette().color(QPalette::Highlight) : QColor(128, 128, 128, 150));
		painter.drawRoundedRect(rect(), 10, 10);
		painter.setBrush(Qt::white);
		painter.drawEllipse(QRectF(isChecked() ? 17 : 3, 3, 14, 14));
	}
};

} // namespace style
