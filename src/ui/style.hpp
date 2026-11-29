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
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QString>
#include <QSvgRenderer>
#include <QWidget>

#include "net/hyperdrive-client.hpp"
#include "text.hpp"

namespace style {

// The Companion windows' look: the side menu, the cards, the tags and chips
inline const char *kSheet = R"(
#hdSide { background: palette(base); border-right: 1px solid palette(mid); }
#hdFooter { border-top: 1px solid palette(mid); }
#hdNav, #hdList { background: transparent; border: none; outline: none; }
#hdNav::item { padding: 7px 8px; border-radius: 6px; margin: 1px 0; color: palette(window-text); }
#hdList::item { border-radius: 8px; margin: 1px 0; }
#hdNav::item:hover, #hdList::item:hover { background: rgba(127, 127, 127, 0.12); }
#hdNav::item:selected, #hdList::item:selected { background: rgba(62, 123, 250, 0.25); }
#hdTitle { font-size: 18px; font-weight: 600; }
#hdMuted, QLabel[dim="true"] { color: palette(placeholder-text); }
#hdSection { color: palette(placeholder-text); font-size: 10px; font-weight: 700; letter-spacing: 1px; }
#hdCard { background: palette(base); border: 1px solid palette(mid); border-radius: 10px; }
#hdCardTitle, #hdRuleTitle { font-weight: 600; }
#hdRuleName { font-size: 15px; font-weight: 600; }
#hdBig { min-height: 30px; font-size: 14px; }
#hdTag { font-size: 10px; font-weight: 700; border-radius: 4px; padding: 2px 6px; }
#hdTag[kind="when"] { color: #7aa7ff; background: rgba(62, 123, 250, 0.18); }
#hdTag[kind="if"] { color: #ffb27a; background: rgba(255, 138, 61, 0.18); }
#hdTag[kind="then"] { color: #6fe3a8; background: rgba(61, 214, 140, 0.18); }
#hdTag[kind="off"] { color: palette(placeholder-text); background: rgba(127, 127, 127, 0.2); }
#hdTag[kind="default"] { color: #9fbcff; background: rgba(62, 123, 250, 0.18); }
#hdStep { background: rgba(127, 127, 127, 0.25); border-radius: 11px; font-weight: 600; }
#hdChip { border: 1px solid palette(mid); border-radius: 12px; padding: 4px 12px; background: transparent; }
#hdChip:checked { border-color: #3e7bfa; background: rgba(62, 123, 250, 0.25); }
#hdChip[off="true"] { color: palette(placeholder-text); }
#hdPrimary { background: #3e7bfa; color: white; border: 1px solid #3e7bfa; border-radius: 6px; padding: 5px 12px; font-weight: 600; }
#hdPrimary:hover { background: #5a8ffb; }
#hdLink { border: none; background: transparent; color: palette(link); padding: 4px 0; }
#hdSwatch { border: 2px solid transparent; border-radius: 8px; padding: 1px; }
#hdSwatch:checked { border-color: palette(window-text); }
#hdRow[first="false"] { border-top: 1px solid palette(mid); }
#hdPreview { border-radius: 8px; }
)";

/** Gives a window the Companion's look; muted text is the text color, 60% of the way from the background */
inline void apply(QWidget *window)
{
	QColor text = window->palette().color(QPalette::WindowText), back = window->palette().color(QPalette::Window);
	QColor muted((back.red() * 2 + text.red() * 3) / 5, (back.green() * 2 + text.green() * 3) / 5,
		     (back.blue() * 2 + text.blue() * 3) / 5);
	window->setStyleSheet(
		QString::fromLatin1(kSheet).replace(QStringLiteral("palette(placeholder-text)"), muted.name()));
}

/** A word-wrapped label, styled by its object name (hdTitle, hdMuted...) */
inline QLabel *label(const QString &text, const char *name, QWidget *parent)
{
	QLabel *l = new QLabel(text, parent);
	l->setObjectName(QString::fromLatin1(name));
	l->setWordWrap(true);
	return l;
}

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
