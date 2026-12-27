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
#include "paint.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>

#include <QBuffer>
#include <QFontDatabase>
#include <QImageReader>
#include <QFontMetricsF>
#include <QLinearGradient>
#include <QMetaObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPainter>
#include <QPainterPath>
#include <QSvgRenderer>

#include "core/address.hpp"
#include "core/state.hpp"

namespace hd::bracket {

using json = nlohmann::json;

namespace {

Assets *assets = nullptr;
// Set while painting when an image or the fonts are still loading
thread_local bool missing = false;
// The web server of the HyperDrive the painting thread's source shows
thread_local std::string assetBase;

/** A path on HyperDrive's server as a URL (a URL stays as it is) */
std::string assetUrl(const std::string &path)
{
	if (path.rfind("http://", 0) == 0 || path.rfind("https://", 0) == 0)
		return path;
	std::string encoded;
	size_t start = 0;
	for (size_t slash; (slash = path.find('/', start)) != std::string::npos; start = slash + 1)
		encoded += hd::urlEncode(path.substr(start, slash - start)) + "/";
	return assetBase + "/" + encoded + hd::urlEncode(path.substr(start));
}

// main.css's fonts: Saira Condensed, then Noto Sans for other scripts
const char *kFonts[] = {"layout/fonts/Saira/Saira_Condensed-Bold.ttf",
			"layout/fonts/Saira/Saira_Condensed-SemiBold.ttf",
			"layout/fonts/Saira/Saira_Condensed-Regular.ttf", "layout/fonts/NotoSans/NotoSans.ttf"};

// Sizes in world pixels, as index.css's
// The largest image kept, in pixels
constexpr int kMaxImage = 1024;
constexpr double kRowH = 40, kRowGap = 2, kFlagW = 26, kFlagH = 26 * 0.7, kIdentifierW = 24;

QColor qcolor(uint32_t c)
{
	return QColor::fromRgba(c);
}

QString qs(const std::string &s)
{
	return QString::fromStdString(s);
}

QRectF rectOf(const Box &b)
{
	return {b.x, b.y, b.w, b.h};
}

Box grow(const Box &b, double by)
{
	return {b.x - by, b.y - by, b.w + by * 2, b.h + by * 2};
}

const json &at(const json &value, const char *key)
{
	static const json none;
	return value.is_object() && value.contains(key) ? value[key] : none;
}

const json &at(const json &value, const std::string &key)
{
	return at(value, key.c_str());
}

std::string str(const json &value, const std::string &key)
{
	return text(get(value, key));
}

/** A picture of `area` at a scale, drawn in world pixels */
Sprite paint(const Box &area, double scale, const std::function<void(QPainter &)> &draw)
{
	Sprite sprite;
	sprite.at = area;
	int w = std::max(1, static_cast<int>(std::ceil(area.w * scale)));
	int h = std::max(1, static_cast<int>(std::ceil(area.h * scale)));
	sprite.image = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
	sprite.image.fill(Qt::transparent);
	missing = false;
	{
		QPainter p(&sprite.image);
		p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
		p.scale(w / area.w, h / area.h);
		p.translate(-area.x, -area.y);
		draw(p);
	}
	sprite.incomplete = missing;
	return sprite;
}

/**
 * Draws into a layer of its own, then onto p: what a CSS filter, mask or
 * opacity applies to as a whole. post changes the layer's pixels.
 */
void layer(QPainter &p, double opacity, const std::function<void(QPainter &)> &draw,
	   const std::function<void(QImage &)> &post = {})
{
	QImage *device = static_cast<QImage *>(p.device());
	QImage image(device->size(), QImage::Format_ARGB32_Premultiplied);
	image.fill(Qt::transparent);
	{
		QPainter q(&image);
		q.setRenderHints(p.renderHints());
		q.setTransform(p.transform());
		if (p.hasClipping())
			q.setClipPath(p.clipPath());
		draw(q);
	}
	if (post)
		post(image);
	p.save();
	p.resetTransform();
	p.setClipping(false);
	p.setOpacity(p.opacity() * opacity);
	p.drawImage(0, 0, image);
	p.restore();
}

/** CSS filter: brightness() */
void brightness(QImage &image, double factor)
{
	for (int y = 0; y < image.height(); y++) {
		QRgb *line = reinterpret_cast<QRgb *>(image.scanLine(y));
		for (int x = 0; x < image.width(); x++)
			line[x] = qRgba(static_cast<int>(qRed(line[x]) * factor),
					static_cast<int>(qGreen(line[x]) * factor),
					static_cast<int>(qBlue(line[x]) * factor), qAlpha(line[x]));
	}
}

QBrush brush(const QPainter &p, const Fill &fill, const QRectF &r)
{
	if (!fill.gradient)
		return qcolor(fill.color);
	// CSS's "to right", "to bottom left"... or "<n>deg" (0 is up, clockwise), down by default
	double dx = 0, dy = 1;
	const std::string &d = fill.direction;
	if (d.find("deg") != std::string::npos) {
		double a = std::atof(d.c_str()) * 3.14159265358979 / 180;
		dx = std::sin(a);
		dy = -std::cos(a);
	} else if (d.rfind("to ", 0) == 0) {
		bool top = d.find("top") != std::string::npos, bottom = d.find("bottom") != std::string::npos;
		bool left = d.find("left") != std::string::npos, right = d.find("right") != std::string::npos;
		double x = right - left, y = bottom - top;
		// To a corner: across the box's other diagonal, so that one is half and half
		if (x != 0 && y != 0) {
			x *= r.height();
			y *= r.width();
		}
		double length = std::hypot(x, y);
		if (length > 0) {
			dx = x / length;
			dy = y / length;
		}
	}
	double half = (std::abs(r.width() * dx) + std::abs(r.height() * dy)) / 2;
	// Its pixels one by one, each rounded up or down by a noise: no bands where 8 bits lack the shades between
	// two colors. A texture of the painter's own pixels, so the noise isn't smoothed out.
	QTransform world = p.transform(), back = world.inverted();
	QRect area =
		world.mapRect(r).toAlignedRect().intersected(QRect(0, 0, p.device()->width(), p.device()->height()));
	if (half <= 0 || area.isEmpty())
		return qcolor(fill.color);
	QColor from = qcolor(fill.color), to = qcolor(fill.color2);
	// Premultiplied, as CSS mixes them
	double a[4] = {from.redF() * from.alphaF(), from.greenF() * from.alphaF(), from.blueF() * from.alphaF(),
		       from.alphaF()};
	double b[4] = {to.redF() * to.alphaF(), to.greenF() * to.alphaF(), to.blueF() * to.alphaF(), to.alphaF()};
	QImage image(area.size(), QImage::Format_ARGB32_Premultiplied);
	QPointF c = r.center();
	for (int y = 0; y < area.height(); y++) {
		QRgb *line = reinterpret_cast<QRgb *>(image.scanLine(y));
		for (int x = 0; x < area.width(); x++) {
			QPointF at = back.map(QPointF(area.x() + x + 0.5, area.y() + y + 0.5)) - c;
			// Where the two colors meet half and half: CSS's curve for it
			double m = fillMix(fill, ((at.x() * dx + at.y() * dy) / half + 1) / 2);
			double seed =
				52.9829189 * std::fmod(0.06711056 * (area.x() + x) + 0.00583715 * (area.y() + y), 1.0);
			double noise = seed - std::floor(seed);
			int v[4];
			for (int i = 0; i < 4; i++)
				v[i] = std::clamp(static_cast<int>((a[i] + (b[i] - a[i]) * m) * 255 + noise), 0, 255);
			line[x] = qRgba(std::min(v[0], v[3]), std::min(v[1], v[3]), std::min(v[2], v[3]), v[3]);
		}
	}
	QBrush brush(image);
	brush.setTransform(QTransform::fromTranslate(area.x(), area.y()) * back);
	return brush;
}

/** The theme's font, or a family of its own ("": the theme's) */
QFont font(const Theme &theme, double px, bool bold = true, bool italic = false, const std::string &family = {})
{
	QFont f;
	const std::string &name = family.empty() ? theme.font : family;
	f.setFamilies(assets ? assets->families(name) : QStringList{qs(name)});
	f.setPixelSize(std::max(1, static_cast<int>(std::lround(px * theme.textScale))));
	f.setWeight(bold ? QFont::Bold : QFont::Normal);
	f.setItalic(italic);
	// body's letter-spacing
	f.setLetterSpacing(QFont::AbsoluteSpacing, theme.style.letterSpacing);
	f.setHintingPreference(QFont::PreferNoHinting);
	if (theme.upper)
		f.setCapitalization(QFont::AllUppercase);
	return f;
}

/** A piece of text in its own color and font */
struct Run {
	QString text;
	QFont font;
	QColor color;
	/** Without the faint outline, whatever the theme's */
	bool plain = false;
	/** A gradient in place of the color, across the whole line */
	Fill fill = {};
};

double widthOf(const std::vector<Run> &runs)
{
	double w = 0;
	for (const Run &run : runs)
		w += QFontMetricsF(run.font).horizontalAdvance(run.text);
	return w;
}

/**
 * Text in a box, centered vertically, squeezed to fit its width as HD.set()
 * does, with main.css's faint outline in the opposite color under it.
 */
void drawRuns(QPainter &p, const Theme &theme, const QRectF &r, const std::vector<Run> &runs,
	      Qt::Alignment align = Qt::AlignLeft)
{
	double w = widthOf(runs);
	if (w <= 0)
		return;
	double squeeze = std::min(1.0, r.width() / w);
	double x = align & Qt::AlignHCenter ? r.center().x() - w * squeeze / 2
					    : (align & Qt::AlignRight ? r.right() - w * squeeze : r.left());
	p.save();
	p.translate(x, 0);
	p.scale(squeeze, 1);
	double pen = 0;
	for (const Run &run : runs) {
		QFontMetricsF m(run.font);
		// Centered as a CSS line box is
		double baseline = r.center().y() + (m.ascent() - m.descent()) / 2;
		QString shown = run.font.capitalization() == QFont::AllUppercase ? run.text.toUpper() : run.text;
		QFont f = run.font;
		f.setCapitalization(QFont::MixedCase);
		QPainterPath path;
		// A letter's overlapping strokes (a Q's tail) are filled, not cut out
		path.setFillRule(Qt::WindingFill);
		path.addText(pen, baseline, f, shown);
		if (theme.textOutline && !run.plain) {
			QColor outline(255 - run.color.red(), 255 - run.color.green(), 255 - run.color.blue(),
				       static_cast<int>(0.15 * run.color.alpha()));
			p.strokePath(path, QPen(outline, 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		}
		p.fillPath(path, run.fill.gradient ? brush(p, run.fill, QRectF(0, r.y(), w, r.height())) : run.color);
		pen += m.horizontalAdvance(run.text);
	}
	p.restore();
}

void drawText(QPainter &p, const Theme &theme, const QRectF &r, const QString &text, const QFont &f,
	      const QColor &color, Qt::Alignment align = Qt::AlignLeft, const Fill &fill = {})
{
	drawRuns(p, theme, r, {{text, f, color, false, fill}}, align);
}

/** Text's own color or gradient, or the theme's color */
QColor textColor(const Fill &own, uint32_t fallback)
{
	return qcolor(own.color ? own.color : fallback);
}

/** index.css's --bf-shadow, under a rounded box */
void shadow(QPainter &p, const QRectF &r, double radius, double strength)
{
	struct {
		double dy, blur, alpha;
	} layers[] = {{2, 2, 0.12}, {3, 1, 0.14}, {1, 5, 0.12}};
	p.save();
	p.setPen(Qt::NoPen);
	for (const auto &l : layers) {
		int steps = std::max(1, static_cast<int>(std::ceil(l.blur)));
		for (int i = 0; i < steps; i++) {
			double by = l.blur * ((i + 0.5) / steps - 0.5);
			p.setBrush(QColor(0, 0, 0, std::min(255, static_cast<int>(255 * l.alpha * strength / steps))));
			p.drawRoundedRect(r.adjusted(-by, -by + l.dy, by, by + l.dy), radius + by, radius + by);
		}
	}
	p.restore();
}

/** An image filling a box (object-fit: cover), or within it (contain) */
void drawImage(QPainter &p, const QRectF &r, const QImage &image, bool cover, double radius = 0)
{
	if (image.isNull())
		return;
	double s = cover ? std::max(r.width() / image.width(), r.height() / image.height())
			 : std::min(r.width() / image.width(), r.height() / image.height());
	QSizeF size(image.width() * s, image.height() * s);
	QRectF target(r.center().x() - size.width() / 2, r.center().y() - size.height() / 2, size.width(),
		      size.height());
	p.save();
	QPainterPath clip;
	clip.addRoundedRect(r, radius, radius);
	p.setClipPath(clip, Qt::IntersectClip);
	p.drawImage(target, image);
	p.restore();
}

QImage image(const std::string &path)
{
	return assets && !path.empty() ? assets->image(path) : QImage();
}

// characters.js: a character's biggest asset, the zoom for uncropped art,
// and HD.centerImage()'s placement on the character's eyesight
const json *biggestAsset(const json &character)
{
	const json *best = nullptr;
	double bestSize = -1;
	for (const json &asset : at(character, "assets")) {
		double size = number(get(asset, "average_size.x")) + number(get(asset, "average_size.y"));
		if (!best || size > bestSize) {
			best = &asset;
			bestSize = size;
		}
	}
	return best;
}

void drawCharacter(QPainter &p, const QRectF &slot, const QRectF &container, const json &asset)
{
	QSize natural;
	QImage img = assets ? assets->image(str(asset, "asset"), &natural) : QImage();
	if (img.isNull())
		return;
	std::string edge = str(asset, "uncropped_edge");
	if (edge == "undefined")
		edge.clear();
	auto has = [&edge](char c) {
		return edge.find(c) != std::string::npos;
	};
	double w = slot.width(), h = slot.height(), nw = natural.width(), nh = natural.height();
	double rescale = number(get(asset, "rescaling_factor"), 1);
	// recommendedZoom(), on the whole container
	double custom = 1;
	if (has('u') && has('d') && has('l') && has('r'))
		custom = 1.2;
	else if (has('l') != has('r') && container.width() > container.height())
		custom = container.width() / container.height();
	else if (has('u') != has('d') && container.height() > container.width())
		custom = container.height() / container.width();
	double avgX = number(get(asset, "average_size.x")), avgY = number(get(asset, "average_size.y"));
	double proportional = avgX > 0 && avgY > 0 ? std::max(w / avgX * 1.2, h / avgY * 1.2) : 1;
	double zoomX = w / nw, zoomY = h / nh, minZoom;
	if (edge.empty())
		minZoom = std::max(zoomX, zoomY) * rescale;
	else if (has('u') && has('d') && has('l') && has('r'))
		minZoom = custom * proportional * rescale;
	else if (!has('l') && !has('r'))
		minZoom = zoomX * rescale;
	else if (!has('u') && !has('d'))
		minZoom = zoomY * rescale;
	else
		minZoom = custom * proportional * rescale;
	double zoom = std::max(minZoom, custom * minZoom);
	auto place = [&](double eye, double size, double full, char low, char high) {
		double pos = std::min(-eye * zoom + size * 0.5, has(low) ? size * 0.1 : 0.0);
		double most = size - full * zoom;
		return std::max(pos, has(high) ? most - size * 0.1 : most);
	};
	const json *eyesight = get(asset, "eyesight");
	double ex = eyesight ? number(get(*eyesight, "x"), nw / 2) : nw / 2;
	double ey = eyesight ? number(get(*eyesight, "y"), nh / 2) : nh / 2;
	p.save();
	p.setClipRect(slot, Qt::IntersectClip);
	p.setOpacity(0.5);
	p.drawImage(QRectF(slot.x() + place(ex, w, nw, 'l', 'r'), slot.y() + place(ey, h, nh, 'u', 'd'), nw * zoom,
			   nh * zoom),
		    img);
	p.restore();
}

/** A team's characters (each player's first, for teams), side by side, faded to the left */
void drawCharacters(QPainter &p, const QRectF &container, const json &team, bool singles)
{
	std::vector<const json *> shown;
	for (const json &player : at(team, "player")) {
		size_t taken = 0;
		for (const json &character : at(player, "character")) {
			if (!singles && taken >= 1)
				break;
			if (!at(character, "assets").empty() && !str(character, "codename").empty()) {
				const json *asset = biggestAsset(character);
				if (asset && str(*asset, "asset").find(".webm") == std::string::npos)
					shown.push_back(asset);
				taken++;
			}
		}
	}
	if (shown.empty())
		return;
	layer(p, 1, [&](QPainter &q) {
		double w = container.width() / shown.size();
		for (size_t i = 0; i < shown.size(); i++)
			drawCharacter(q, QRectF(container.x() + w * i, container.y(), w, container.height()), container,
				      *shown[i]);
		QLinearGradient mask(container.topRight(), container.topLeft());
		mask.setColorAt(0, Qt::white);
		mask.setColorAt(0.7, Qt::white);
		mask.setColorAt(1, Qt::transparent);
		q.setCompositionMode(QPainter::CompositionMode_DestinationIn);
		q.fillRect(container, mask);
	});
}

/** HDBracket.ScoreText() */
QString scoreText(const json &set, int slot)
{
	const json &score = at(set, "score");
	if (!score.is_array() || score.size() <= static_cast<size_t>(slot) || score[slot].is_null())
		return {};
	double value = number(&score[slot]);
	if (value == -1)
		return QStringLiteral("DQ");
	bool started = truthy(get(set, "completed"));
	for (const json &s : score)
		started = started || number(&s) > 0;
	return started ? qs(text(&score[slot])) : QString();
}

/** A set's or round name's background: its side's tint, or the theme's */
Fill sideBackground(const Theme &t, const std::string &side)
{
	uint32_t tint = side.rfind("winners", 0) == 0  ? t.style.winnersTint
			: side.rfind("losers", 0) == 0 ? t.style.losersTint
						       : 0;
	return tint ? Fill(tint) : t.backgroundFill;
}

/** An avatar's, flag's or sponsor's shape: the theme's corners (radius), square, rounded or a circle */
QPainterPath iconPath(const Theme &t, const QRectF &r, double radius)
{
	QPainterPath path;
	const std::string &shape = t.style.iconShape;
	if (shape == "circle")
		path.addEllipse(r);
	else
		path.addRoundedRect(r,
				    shape == "square"    ? 0
				    : shape == "rounded" ? r.width() / 4
							 : radius,
				    shape == "square"    ? 0
				    : shape == "rounded" ? r.height() / 4
							 : radius);
	return path;
}

void drawIcon(QPainter &p, const Theme &t, const QRectF &r, const QImage &image, bool cover, double radius,
	      const QBrush &back = Qt::NoBrush)
{
	QPainterPath path = iconPath(t, r, radius);
	p.save();
	if (back.style() != Qt::NoBrush)
		p.fillPath(path, back);
	p.setClipPath(path, Qt::IntersectClip);
	drawImage(p, r, image, cover);
	p.restore();
}

/** One of a set's two rows: HDBracket.UpdateSet() and index.css */
void drawPlayer(QPainter &p, const Scene &scene, const json &set, int n, const QRectF &row, double left,
		const Fill &background)
{
	const Theme &t = scene.theme;
	const Style &st = t.style;
	static const json none;
	const json &seats = at(set, "players");
	const json &slot = seats.is_array() && seats.size() > static_cast<size_t>(n) ? seats[n] : none;
	std::string id = str(slot, "id");
	const json &team = id.empty() || id == "0" ? none : at(scene.players, id);
	const json &winner = at(set, "winner");
	bool won = winner.is_number() && winner.get<int>() == n;
	const json &projected = at(set, "projectedWinner");
	bool lost = (winner.is_number() && winner.get<int>() == 1 - n) ||
		    (projected.is_number() && projected.get<int>() == 1 - n);
	// Projected winner: a check, like start.gg, until the set has a score
	QString scoreLabel = scoreText(set, n);
	if (scoreLabel.isEmpty() && projected.is_number() && projected.get<int>() == n)
		scoreLabel = QStringLiteral("✓");
	bool singles = team.is_object() && at(team, "player").is_object() && at(team, "player").size() == 1;
	const json &player = singles ? at(team, "player").front() : none;
	double radius = t.radius / 2, icon = kRowH * std::min(1.0, st.iconScale);
	double flagW = kFlagW * st.iconScale, flagH = kFlagH * st.iconScale, scoreW = st.scoreWidth;

	// .player.projected: not decided yet, projected by seed
	layer(
		p, truthy(get(slot, "projected")) ? 0.55 : 1,
		[&](QPainter &q) {
			// The row is a .container too
			q.setPen(Qt::NoPen);
			q.setBrush(brush(q, background, row));
			q.drawRoundedRect(row, radius, radius);
			QPainterPath clip;
			clip.addRoundedRect(row, radius, radius);
			q.setClipPath(clip, Qt::IntersectClip);
			// The characters played in the set (singles), or the player's own
			const json played = singles && !at(slot, "character").empty() ? json{{"player", {{"1", slot}}}}
										      : json();
			if (t.character && !team.is_null())
				drawCharacters(q,
					       QRectF(row.x() + row.width() * 0.45, row.y(), row.width() * 0.55, kRowH),
					       played.is_null() ? team : played, singles);

			// The score on its side, then the avatars from the left and the flags and sponsor from the right
			double x = row.x() + left, right = row.right();
			QRectF score(st.scoreLeft ? x : right - scoreW, row.y(), scoreW, kRowH);
			(st.scoreLeft ? x : right) += st.scoreLeft ? scoreW : -scoreW;
			q.fillRect(score, won ? QBrush(qcolor(t.winner)) : brush(q, t.score, score));
			drawText(q, t, score, scoreLabel, font(t, 28 * st.scoreScale, true, false, st.scoreFont),
				 won ? qcolor(t.onWinner) : textColor(st.scoreText, t.scoreText), Qt::AlignHCenter,
				 won ? Fill() : st.scoreText);
			for (const char *key : {"avatar", "online_avatar"}) {
				std::string path = str(player, key);
				if (!t.avatar || path.empty())
					continue;
				QRectF r(x, row.center().y() - icon / 2, icon, icon);
				drawIcon(q, t, r, image(path), true, 0, QColor(0x3f, 0x3f, 0x46));
				x += icon;
			}
			std::vector<std::string> flags;
			if (t.countryFlag)
				flags.push_back(str(player, "country.asset"));
			if (t.stateFlag)
				flags.push_back(str(player, "state.asset"));
			double fx = right - 4;
			for (size_t i = flags.size(); i-- > 0;) {
				if (flags[i].empty()) {
					fx -= i ? 3 : 0;
					continue;
				}
				fx -= flagW;
				drawIcon(q, t, QRectF(fx, row.center().y() - flagH / 2, flagW, flagH), image(flags[i]),
					 true, 3);
				fx -= i ? 3 : 0;
			}
			fx -= 4 + flagW;
			if (std::string sponsor = str(player, "sponsor_logo"); !sponsor.empty()) {
				QRectF r(fx, row.center().y() - flagW / 2, flagW, flagW);
				drawIcon(q, t, r, image(sponsor), false, t.radius, brush(q, t.sponsor, r));
			}

			// The seed: plain, #1 or in a badge, before the name or after it
			std::string seed = str(slot, "seed");
			if (t.seed && !team.is_null() && !seed.empty() && seed != "0") {
				QString text = (st.seedStyle == "hash" ? QStringLiteral("#") : QString()) + qs(seed);
				QFont f = font(t, 18);
				double w = std::max(kRowH * 0.9, QFontMetricsF(f).horizontalAdvance(text) +
									 (st.seedStyle == "plain" ? 0 : 12));
				QRectF r(st.seedRight ? fx - w : x, row.y(), w, kRowH);
				QColor c = qcolor(t.text);
				if (st.seedStyle == "badge") {
					QRectF badge = r.adjusted(4, 9, -4, -9);
					q.setBrush(brush(q, t.score, badge));
					q.drawRoundedRect(badge, badge.height() / 2, badge.height() / 2);
					c = qcolor(t.scoreText);
				} else {
					c.setAlphaF(c.alphaF() * 0.7f);
				}
				drawText(q, t, r, text, f, c, Qt::AlignHCenter);
				(st.seedRight ? fx : x) += st.seedRight ? -w : w;
			}

			// The name: the player with their sponsor, the team, or where they come from
			QRectF name(x, row.y(), std::max(0.0, fx - x), kRowH);
			std::vector<Run> runs;
			QFont f = font(t, 24, st.nameBold, lost && st.loserMark == "italic", st.nameFont);
			bool winnerColor = won && st.winnerMark == "color";
			QColor nameColor = winnerColor ? qcolor(t.winner) : textColor(st.nameText, t.text);
			Fill nameFill = winnerColor ? Fill() : st.nameText;
			if (singles && !str(player, "name").empty()) {
				if (!str(player, "team").empty() && st.sponsorTag != "hidden")
					runs.push_back({qs(str(player, "team") + st.separator), f,
							qcolor(st.sponsorTag == "text" ? t.text : t.accent), true});
				runs.push_back({qs(str(player, "name")), f, nameColor, false, nameFill});
			} else if (!team.is_null()) {
				std::string teamName = str(team, "name");
				if (teamName.empty())
					for (const json &member : at(team, "player"))
						if (!str(member, "name").empty())
							teamName +=
								(teamName.empty() ? "" : " / ") + str(member, "name");
				runs.push_back({qs(teamName), f, nameColor, false, nameFill});
			} else if (t.pending && truthy(get(slot, "pending")) && !str(slot, "source").empty()) {
				QColor c = qcolor(t.text);
				c.setAlphaF(c.alphaF() * 0.6f);
				runs.push_back({qs(str(slot, "source")), font(t, 24, false, true, st.nameFont), c});
			}
			if (won && st.winnerMark == "check" && !runs.empty())
				runs.push_back({QStringLiteral(" ✓"), f, qcolor(t.winner)});
			QRectF text = name.adjusted(10, 0, -10, 0);
			// Too long: cut, not squeezed
			if (st.ellipsis && !runs.empty() && widthOf(runs) > text.width()) {
				Run &last = runs.back();
				double others = widthOf(runs) - widthOf({last});
				last.text = QFontMetricsF(last.font).elidedText(last.text, Qt::ElideRight,
										std::max(0.0, text.width() - others));
			}
			drawRuns(q, t, text, runs);
			if (lost && st.loserMark == "strike" && !runs.empty()) {
				QColor c = qcolor(t.text);
				c.setAlphaF(c.alphaF() * 0.8f);
				q.setPen(QPen(c, 2));
				double w = std::min(widthOf(runs), text.width());
				q.drawLine(QPointF(text.x(), row.center().y() + 1),
					   QPointF(text.x() + w, row.center().y() + 1));
				q.setPen(Qt::NoPen);
			}
			if (won && st.winnerMark == "bar")
				q.fillRect(QRectF(row.x() + left, row.y(), 5, kRowH), qcolor(t.winner));
			// The player whose run is in focus
			if (!scene.focusPlayer.empty() && id == scene.focusPlayer)
				q.fillRect(QRectF(name.x(), row.y(), 6, kRowH), qcolor(scene.focusColor));
		},
		[&](QImage &image) {
			if (lost && t.dimLosers)
				brightness(image, 1 - st.loserFade);
		});
}

/** A box's accent, inside it (clipped to it): filling it is the caller's */
void drawAccent(QPainter &p, const QRectF &r, double radius, Accent accent, double size, const QColor &color)
{
	if (accent == Accent::Under || accent == Accent::Over)
		p.fillRect(QRectF(r.x(), accent == Accent::Under ? r.bottom() - size : r.y(), r.width(), size), color);
	else if (accent == Accent::Left)
		p.fillRect(QRectF(r.x(), r.y(), size, r.height()), color);
	else if (accent == Accent::Outline) {
		p.setPen(QPen(color, size));
		p.setBrush(Qt::NoBrush);
		double in = size / 2, rr = std::max(0.0, radius - in);
		p.drawRoundedRect(r.adjusted(in, in, -in, -in), rr, rr);
	}
}

} // namespace

// ---------------------------------------------------------------------
// Assets

Assets::Assets() : network_(new QNetworkAccessManager(this)) {}

Assets *Assets::instance()
{
	return assets;
}

void Assets::create()
{
	if (!assets)
		assets = new Assets();
}

void Assets::destroy()
{
	delete assets;
	assets = nullptr;
}

void setAssetBase(const std::string &base)
{
	assetBase = base;
}

QImage Assets::image(const std::string &relative, QSize *natural)
{
	std::string path = assetUrl(relative);
	std::lock_guard<std::mutex> lock(mutex_);
	auto [it, added] = images_.try_emplace(path);
	Entry &entry = it->second;
	if (added)
		QMetaObject::invokeMethod(this, [this, path]() { fetch(path, false); }, Qt::QueuedConnection);
	// Loading, or HyperDrive couldn't be reached (fetched again once it can)
	if (!entry.done || entry.failed) {
		missing = true;
		return {};
	}
	if (!entry.decoded) {
		// No bigger than any zoom needs: character art can be huge
		QBuffer buffer(&entry.data);
		QImageReader reader(&buffer);
		entry.natural = reader.size();
		if (entry.natural.width() > kMaxImage || entry.natural.height() > kMaxImage)
			reader.setScaledSize(entry.natural.scaled(kMaxImage, kMaxImage, Qt::KeepAspectRatio));
		entry.image = reader.read();
		// Flags are SVGs
		if (QSvgRenderer svg(entry.data); entry.image.isNull() && svg.isValid()) {
			entry.natural = svg.defaultSize();
			entry.image = QImage(entry.natural.scaled(256, 256, Qt::KeepAspectRatio),
					     QImage::Format_ARGB32_Premultiplied);
			entry.image.fill(Qt::transparent);
			QPainter p(&entry.image);
			svg.render(&p);
		}
		entry.image = entry.image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
		if (!entry.natural.isValid())
			entry.natural = entry.image.size();
		entry.data.clear();
		entry.decoded = true;
	}
	if (natural)
		*natural = entry.natural;
	return entry.image;
}

QStringList Assets::families(const std::string &themeFont)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (fontsPending_ < 0) {
		fontsPending_ = static_cast<int>(std::size(kFonts));
		for (const char *font : kFonts)
			QMetaObject::invokeMethod(
				this, [this, path = assetUrl(font)]() { fetch(path, true); }, Qt::QueuedConnection);
	}
	if (fontsPending_ > 0 || fontsFailed_)
		missing = true;
	QStringList list = fontFamilies_;
	if (!themeFont.empty())
		list.prepend(qs(themeFont));
	return list << QStringLiteral("Saira Condensed") << QStringLiteral("Noto Sans");
}

void Assets::clear()
{
	std::lock_guard<std::mutex> lock(mutex_);
	images_.clear();
	version_++;
}

void Assets::retry()
{
	std::lock_guard<std::mutex> lock(mutex_);
	for (auto it = images_.begin(); it != images_.end();)
		it = it->second.failed ? images_.erase(it) : std::next(it);
	if (fontsFailed_) {
		fontsFailed_ = false;
		fontsPending_ = -1;
	}
	version_++;
}

void Assets::fetch(const std::string &path, bool isFont)
{
	QString url = qs(path);
	QNetworkReply *reply = network_->get(QNetworkRequest(QUrl(url)));
	connect(reply, &QNetworkReply::finished, this, [this, reply, path, isFont]() {
		reply->deleteLater();
		QByteArray data = reply->error() == QNetworkReply::NoError ? reply->readAll() : QByteArray();
		// No answer at all (not a 404): asked again when HyperDrive is back
		bool failed = !reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).isValid();
		std::lock_guard<std::mutex> lock(mutex_);
		if (isFont) {
			int id = data.isEmpty() ? -1 : QFontDatabase::addApplicationFontFromData(data);
			for (const QString &family : QFontDatabase::applicationFontFamilies(id))
				if (!fontFamilies_.contains(family))
					fontFamilies_ << family;
			fontsPending_ = std::max(0, fontsPending_ - 1);
			fontsFailed_ = fontsFailed_ || failed;
		} else if (auto it = images_.find(path); it != images_.end()) {
			it->second.done = true;
			it->second.failed = failed;
			it->second.data = data;
		}
		version_++;
	});
}

// ---------------------------------------------------------------------
// Pieces

Sprite paintSet(const Scene &scene, const std::string &id, const Box &box, double scale)
{
	const json &set = at(at(scene.bracket, "sets"), id);
	const Theme &t = scene.theme;
	Fill background = sideBackground(t, str(set, "side"));
	// Being played: started, not decided
	bool started = false;
	for (const json &score : at(set, "score"))
		started = started || number(&score) > 0;
	bool live = t.style.live != "none" && started && !truthy(get(set, "completed")) &&
		    !at(set, "winner").is_number();
	return paint(grow(box, 8), scale, [&](QPainter &p) {
		QRectF r = rectOf(box);
		p.setPen(Qt::NoPen);
		p.setBrush(brush(p, background, r));
		p.drawRoundedRect(r, t.radius / 2, t.radius / 2);
		QPainterPath clip;
		clip.addRoundedRect(r, t.radius / 2, t.radius / 2);
		p.setClipPath(clip);
		double left = t.identifier ? kIdentifierW : 0;
		for (int n = 0; n < 2; n++)
			drawPlayer(p, scene, set, n, QRectF(r.x(), r.y() + n * (kRowH + kRowGap), r.width(), kRowH),
				   left, background);
		if (t.identifier) {
			QRectF identifier(r.x(), r.y(), kIdentifierW, r.height());
			p.fillRect(identifier, brush(p, t.score, identifier));
			drawText(p, t, identifier, qs(str(set, "identifier")), font(t, 16), qcolor(t.scoreText),
				 Qt::AlignHCenter);
		}
		const QColor red(0xe5, 0x48, 0x4d);
		if (live && t.style.live == "edge")
			p.fillRect(QRectF(r.x(), r.y(), 5, r.height()), red);
		// Inside the set's corner: a focus outline goes around the set, never over it
		if (live && t.style.live == "dot") {
			p.setPen(QPen(Qt::white, 1.5));
			p.setBrush(red);
			double in = std::max(9.0, t.radius / 2 * (1 - std::sqrt(0.5)) + 8);
			p.drawEllipse(QPointF(r.right() - in, r.y() + in), 5, 5);
		}
	});
}

Sprite paintHeader(const Scene &scene, const std::string &key, const Box &box, double scale)
{
	const Theme &t = scene.theme;
	const Style &st = t.style;
	QString name;
	for (const json &columns : at(scene.bracket, "sides"))
		for (const json &column : columns)
			if (str(column, "key") == key)
				name = qs(str(column, "name"));
	return paint(grow(box, 8), scale, [&](QPainter &p) {
		if (!t.roundNames)
			return;
		QRectF r = rectOf(box);
		double radius = st.roundRadius >= 0 ? st.roundRadius : t.radius / 2;
		p.setPen(Qt::NoPen);
		p.setBrush(brush(p, st.roundBackground ? Fill(st.roundBackground) : sideBackground(t, key), r));
		p.drawRoundedRect(r, radius, radius);
		drawText(p, t, r.adjusted(12, 2, -12, -2), name, font(t, 26 * st.roundScale, true, false, st.roundFont),
			 textColor(st.roundText, t.text), Qt::AlignHCenter, st.roundText);
	});
}

Sprite paintByes(const Scene &scene, const std::string &key, const Box &box, double scale)
{
	QString names;
	for (const json &p : at(at(scene.bracket, "byes"), key))
		if (!str(p, "name").empty())
			names += (names.isEmpty() ? "" : ", ") + qs(str(p, "name"));
	Box area{box.x, box.y, box.w, 30};
	return paint(grow(area, 6), scale, [&](QPainter &p) {
		if (names.isEmpty())
			return;
		QRectF r = rectOf(area);
		QFont f = font(scene.theme, 20);
		QString text = QStringLiteral("Bye: ") + names;
		drawText(p, scene.theme, r.translated(0, 2), text, f, QColor(0, 0, 0, 40));
		drawText(p, scene.theme, r, text, f, qcolor(scene.theme.text));
	});
}

Sprite paintStandings(const Scene &scene, const Box &box, double scale)
{
	const Theme &t = scene.theme;
	const json &rows = at(scene.bracket, "standings");
	if (!rows.is_array() || rows.empty())
		return paint({box.x, box.y, 1, 1}, scale, [](QPainter &) {});
	bool swiss = str(scene.bracket, "type") == "SWISS", draws = false;
	for (const json &row : rows)
		draws = draws || number(get(row, "draws")) > 0;

	// The columns, in the order asked for: rank, name, the record, points, game difference and Buchholz
	QFont cell = font(t, 34), head = font(t, 34 * 0.8);
	head.setCapitalization(QFont::AllUppercase);
	struct Column {
		std::string key;
		QString title;
		std::function<QString(const json &)> value;
	};
	std::vector<Column> all = {{"rank", QStringLiteral("#"),
				    [](const json &r) {
					    return qs(str(r, "rank"));
				    }},
				   {"name", QStringLiteral("Player"), {}},
				   {"record", draws ? QStringLiteral("W-L-D") : QStringLiteral("W-L"),
				    [](const json &r) {
					    QString s = qs(str(r, "wins")) + "-" + qs(str(r, "losses"));
					    return number(get(r, "draws")) > 0 ? s + "-" + qs(str(r, "draws")) : s;
				    }},
				   {"points", QStringLiteral("Pts"),
				    [](const json &r) {
					    return qs(str(r, "points"));
				    }},
				   {"diff", QStringLiteral("+/-"),
				    [](const json &r) {
					    double d = number(get(r, "gameDiff"));
					    return (d > 0 ? "+" : "") + qs(str(r, "gameDiff"));
				    }},
				   {"buchholz", QStringLiteral("Bh"), [](const json &r) {
					    return qs(str(r, "buchholz"));
				    }}};
	std::vector<Column> columns;
	for (const QString &part : qs(t.style.columns).split(',')) {
		std::string key = part.trimmed().toStdString();
		bool shown = (key != "points" || t.points) && (key != "diff" || t.gameDiff) &&
			     (key != "buchholz" || (swiss && t.buchholz));
		for (const Column &c : all)
			if (c.key == key && shown &&
			    std::none_of(columns.begin(), columns.end(), [&](const Column &o) { return o.key == key; }))
				columns.push_back(c);
	}
	if (std::none_of(columns.begin(), columns.end(), [](const Column &c) { return c.key == "name"; }))
		columns.insert(columns.begin(), all[1]);
	uint32_t topColor = t.style.topColor ? t.style.topColor : t.winner;
	uint32_t onTop = t.style.topColor ? textOn(topColor) : t.onWinner;

	// Table cells have the font's own line height
	double rowH = QFontMetricsF(cell).height() + 12, headH = QFontMetricsF(head).height() + 4;
	std::vector<double> widths;
	double fixed = 0;
	size_t nameAt = 0;
	for (size_t c = 0; c < columns.size(); c++)
		if (columns[c].key == "name")
			nameAt = c;
	for (const auto &[key, title, value] : columns) {
		double w = QFontMetricsF(head).horizontalAdvance(title) + 16;
		if (value) {
			for (const json &row : rows)
				w = std::max(w, QFontMetricsF(cell).horizontalAdvance(value(row)) + 20);
			w = std::max(w, 34 * 1.5 + 20);
		}
		widths.push_back(value ? w : 0);
		fixed += value ? w : 0;
	}
	widths[nameAt] = std::max(120.0, box.w - fixed);
	double height = 4 + headH + rows.size() * (rowH + 4);
	Box area{box.x, box.y, box.w, height};

	Sprite sprite = paint(grow(area, 8), scale, [&](QPainter &p) {
		double x = box.x, y = box.y + 4;
		QColor faded = qcolor(t.text);
		faded.setAlphaF(faded.alphaF() * 0.8);
		for (size_t c = 0; c < columns.size(); c++) {
			drawText(p, t, QRectF(x + 8, y, widths[c] - 16, headH), columns[c].title, head, faded,
				 c == nameAt ? Qt::AlignLeft : Qt::AlignHCenter);
			x += widths[c];
		}
		y += headH + 4;
		double r = t.radius / 2;
		size_t index = 0;
		for (const json &row : rows) {
			bool top = t.highlightTop > 0 && number(get(row, "rank")) <= t.highlightTop;
			QPainterPath shape;
			shape.addRoundedRect(QRectF(box.x, y, box.w, rowH), r, r);
			shadow(p, QRectF(box.x, y, box.w, rowH), r, t.shadow);
			p.fillPath(shape, brush(p, t.chipFill, QRectF(box.x, y, box.w, rowH)));
			// Every other row a little lighter
			if (t.style.zebra && index++ % 2 == 1)
				p.fillPath(shape, QColor(255, 255, 255, 14));
			x = box.x;
			for (size_t c = 0; c < columns.size(); c++) {
				QRectF cellRect(x, y, widths[c], rowH);
				if (columns[c].key == "rank") {
					p.save();
					p.setClipPath(shape);
					p.fillRect(cellRect,
						   top ? QBrush(qcolor(topColor)) : brush(p, t.score, cellRect));
					p.restore();
					drawText(p, t, cellRect, columns[c].value(row), cell,
						 qcolor(top ? onTop : t.scoreText), Qt::AlignHCenter);
				} else if (c == nameAt) {
					if (top)
						p.fillRect(QRectF(x, y, 4, rowH), qcolor(topColor));
					double nx = x + 10;
					std::string playerId = str(row, "playerId");
					const json &team = at(scene.players, playerId);
					const json &players = at(team, "player");
					std::string name = str(row, "name");
					if (players.is_object() && players.size() == 1) {
						const json &player = players.front();
						for (const char *flag : {"country.asset", "state.asset"}) {
							QImage img = image(str(player, flag));
							if (img.isNull())
								continue;
							double fh = 34 * 0.8, fw = fh * img.width() / img.height();
							drawImage(p, QRectF(nx, y + (rowH - fh) / 2, fw, fh), img,
								  true);
							nx += fw + 6;
						}
						if (!str(player, "name").empty())
							name = str(player, "team").empty()
								       ? str(player, "name")
								       : str(player, "team") + " " +
										 str(player, "name");
					} else if (!str(team, "name").empty()) {
						name = str(team, "name");
					}
					drawText(p, t, QRectF(nx, y, x + widths[c] - nx - 10, rowH), qs(name), cell,
						 qcolor(t.chipText));
				} else {
					drawText(p, t, cellRect, columns[c].value(row), cell, qcolor(t.chipText),
						 Qt::AlignHCenter);
				}
				x += widths[c];
			}
			y += rowH + 4;
		}
	});
	sprite.at = grow(area, 8);
	return sprite;
}

/** A line's path: square elbows, rounded ones, or straight from its start to its end */
QPainterPath linePath(const Line &line, const std::string &shape)
{
	const auto &points = line.points;
	auto at = [&points](size_t i) {
		return QPointF(points[i][0], points[i][1]);
	};
	QPainterPath path(at(0));
	if (shape == "diagonal" && points.size() > 2) {
		path.lineTo(at(points.size() - 1));
		return path;
	}
	for (size_t i = 1; i < points.size(); i++) {
		if (shape != "rounded" || i + 1 == points.size()) {
			path.lineTo(at(i));
			continue;
		}
		QPointF in = at(i - 1) - at(i), out = at(i + 1) - at(i);
		double a = std::hypot(in.x(), in.y()), b = std::hypot(out.x(), out.y());
		double r = std::min({12.0, a / 2, b / 2});
		if (a <= 0 || b <= 0) {
			path.lineTo(at(i));
			continue;
		}
		path.lineTo(at(i) + in * (r / a));
		path.quadTo(at(i), at(i) + out * (r / b));
	}
	return path;
}

Sprite paintLine(const Line &line, const Theme &theme, double scale, uint32_t outline, uint32_t color, bool dashed)
{
	const Style &st = theme.style;
	// Its label: a chip as wide as its text (bounds() guesses), as a round name's
	QFont f = font(theme, 20);
	double labelW = outline || line.label.empty() ? 0 : widthOf({{qs(line.label), f, {}}}) + 24;
	auto [lx, ly] = line.labelAt();
	QRectF chip(lx, ly - 15, labelW, 30);
	double width = theme.lineWidth;
	Box area = grow(line.bounds(), std::max(12.0, width + 6));
	if (labelW > 0)
		area = unite(area, {lx - 6, ly - 21, labelW + 12, 44});
	return paint(area, scale, [&](QPainter &p) {
		// The arrow's head, as big as the line is thick: whole even when the line is dashed
		QPainterPath path = linePath(line, st.lineShape), head;
		if (line.arrow) {
			const auto &[x, y] = line.points.back();
			double k = std::max(1.0, width / 5);
			head.moveTo(x - 10 * k, y - 8 * k);
			head.lineTo(x, y);
			head.lineTo(x - 10 * k, y + 8 * k);
		}
		QPainterPath whole = path;
		whole.addPath(head);
		p.setBrush(Qt::NoBrush);
		if (outline) {
			p.setPen(QPen(qcolor(outline), width + 1, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
			p.drawPath(whole);
			return;
		}
		p.setPen(QPen(QColor(0, 0, 0, std::min(255, static_cast<int>(38 * theme.shadow))), width + 4,
			      Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
		p.drawPath(whole.translated(0, 2));
		QPen pen(qcolor(color ? color : theme.lines), width, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin);
		p.setPen(pen);
		p.drawPath(head);
		if (dashed)
			pen.setDashPattern({2, 1.5});
		p.setPen(pen);
		p.drawPath(path);
		if (labelW <= 0)
			return;
		double radius = st.labelShape == "pill" ? 15 : st.labelShape == "square" ? 0 : theme.radius / 2;
		shadow(p, chip, radius, theme.shadow);
		p.setPen(Qt::NoPen);
		p.setBrush(brush(p, st.labelBackground ? Fill(st.labelBackground) : theme.backgroundFill, chip));
		p.drawRoundedRect(chip, radius, radius);
		drawText(p, theme, chip.adjusted(12, 0, -12, 0), qs(line.label), f,
			 qcolor(st.labelText ? st.labelText : theme.text));
	});
}

Accent parseAccent(const std::string &value)
{
	return value == "over"      ? Accent::Over
	       : value == "left"    ? Accent::Left
	       : value == "outline" ? Accent::Outline
	       : value == "fill"    ? Accent::Fill
	       : value == "none"    ? Accent::None
				    : Accent::Under;
}

Sprite paintBar(const Box &box, const Theme &theme, uint32_t color, double scale)
{
	double radius = theme.style.roundRadius >= 0 ? theme.style.roundRadius : theme.radius / 2;
	return paint(grow(box, 2), scale, [&](QPainter &p) {
		if (!theme.roundNames)
			return;
		QRectF r = rectOf(box);
		QPainterPath clip;
		clip.addRoundedRect(r, radius, radius);
		p.setClipPath(clip);
		Accent accent = parseAccent(theme.roundAccent);
		// Over the name: filled, it's tinted
		if (accent == Accent::Fill) {
			QColor tint = qcolor(color);
			tint.setAlphaF(0.35f);
			p.fillRect(r, tint);
		}
		drawAccent(p, r, radius, accent, theme.roundAccentSize, qcolor(color));
	});
}

Sprite paintTitle(const json &zones, const Theme &t, double width, double scale, const TitleStyle &style)
{
	static const char *kZones[] = {"left", "center", "right"};
	auto line = [&](const char *zone, bool top) {
		return qs(str(zones, std::string(zone) + (top ? "_top" : "_bottom")));
	};
	auto textWidth = [&](const QString &text, double size) {
		return text.isEmpty() ? 0.0 : widthOf({{text, font(t, size), {}}});
	};
	double logoW = style.logo ? 120 * style.logoScale : 0, w = width - 48, cols[3];
	for (int i = 0; i < 3; i++)
		cols[i] = std::max(textWidth(line(kZones[i], true), style.topSize),
				   textWidth(line(kZones[i], false), style.bottomSize));
	if (style.fit) {
		for (double &c : cols)
			c = c > 0 ? c + 32 : 0;
		w = std::min(w, 16 + logoW + cols[0] + cols[1] + cols[2] + 16);
	} else {
		// The logo shrinks as a flex item beside two columns as wide as the bar
		logoW -= logoW * (w + 80 + logoW) / (logoW + 2 * w);
	}
	double x = !style.fit || style.align == 0 ? 24 : style.align == 2 ? width - 24 - w : (width - w) / 2;
	QRectF bar(x, 16, w, kTitleHeight - 32);
	return paint({x, 0, w, kTitleHeight}, scale, [&](QPainter &p) {
		double radius = t.radius / 2;
		p.setPen(Qt::NoPen);
		p.setBrush(brush(p, t.backgroundFill, bar));
		p.setOpacity(style.opacity);
		p.drawRoundedRect(bar, radius, radius);
		p.setOpacity(1);
		QPainterPath clip;
		clip.addRoundedRect(bar, radius, radius);
		p.setClipPath(clip);
		QColor accent = qcolor(style.accentColor), text = qcolor(style.text ? style.text : t.text);
		if (style.accent == Accent::Fill) {
			p.fillRect(bar, accent);
			if (!style.text)
				text = qcolor(textOn(style.accentColor));
		}
		drawAccent(p, bar, radius, style.accent, style.accentSize, accent);
		double h = std::min(120 * style.logoScale, bar.height());
		QRectF logo(style.logoRight ? bar.right() - 16 - logoW : bar.x() + 16, bar.center().y() - h / 2, logoW,
			    h);
		if (style.logo)
			drawImage(p, logo, style.logoImage.isNull() ? image("layout/logo.png") : style.logoImage, false,
				  t.radius);
		// The text beside the logo: the zones side by side as wide as their text when it fits,
		// else each across all of it (left, centered, right)
		QRectF area = bar.adjusted(style.logoRight ? 0 : 16 + logoW, 0, style.logoRight ? -16 - logoW : 0, 0);
		double left = area.x();
		for (int i = 0; i < 3; i++) {
			QString top = line(kZones[i], true), bottom = line(kZones[i], false);
			double ha = top.isEmpty() ? 0 : style.topSize, hb = bottom.isEmpty() ? 0 : style.bottomSize;
			QRectF r = style.fit ? QRectF(left + 16, 0, cols[i] - 32, 0) : area.adjusted(16, 0, -16, 0);
			r.setTop(bar.center().y() - (ha + hb) / 2);
			r.setHeight(ha);
			Qt::Alignment align = style.fit || i == 0 ? Qt::AlignLeft
					      : i == 1            ? Qt::AlignHCenter
								  : Qt::AlignRight;
			drawText(p, t, r, top, font(t, style.topSize), text, align);
			drawText(p, t, QRectF(r.x(), r.bottom(), r.width(), hb), bottom, font(t, style.bottomSize),
				 text, align);
			left += cols[i];
		}
	});
}

Sprite paintLabel(const std::string &label, const Theme &t, uint32_t color, double scale, const CaptionStyle &style)
{
	QFont f = font(t, 30 * style.textScale), small = font(t, 20 * style.textScale, false);
	QString sub = qs(style.subtitle);
	double lineH = 30 * style.textScale, subH = sub.isEmpty() ? 0 : 22 * style.textScale + 2;
	double textW = std::max(QFontMetricsF(f).horizontalAdvance(qs(label)),
				sub.isEmpty() ? 0.0 : QFontMetricsF(small).horizontalAdvance(sub));
	double left = style.accent == Accent::Left ? style.accentSize : 0;
	double w = style.width > 0 ? style.width : std::max(200.0, std::min(textW, 1600.0) + 2 * style.padding + left);
	double h = lineH + subH + 20, radius = style.radius < 0 ? t.radius / 2 : std::min(style.radius, h / 2);
	return paint({-w / 2, -h, w, h}, scale, [&](QPainter &p) {
		QRectF r(-w / 2, -h, w, h);
		QPainterPath shape;
		shape.addRoundedRect(r, radius, radius);
		bool fill = style.accent == Accent::Fill;
		p.setOpacity(style.opacity);
		p.fillPath(shape, brush(p,
					fill               ? Fill(color)
					: style.background ? Fill(style.background)
							   : t.backgroundFill,
					r));
		p.setOpacity(1);
		p.setClipPath(shape);
		drawAccent(p, r, radius, style.accent, style.accentSize, qcolor(color));
		QColor text = textColor(style.text, fill ? textOn(color) : t.text);
		QRectF body = r.adjusted(style.padding + left, 8, -style.padding, -12);
		drawText(p, t, QRectF(body.x(), body.y(), body.width(), lineH), qs(label), f, text, Qt::AlignHCenter,
			 style.text);
		if (!sub.isEmpty())
			drawText(p, t, QRectF(body.x(), body.y() + lineH + 2, body.width(), subH - 2), sub, small, text,
				 Qt::AlignHCenter, style.text);
	});
}

} // namespace hd::bracket
