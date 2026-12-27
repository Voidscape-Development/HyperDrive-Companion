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
 * What the native bracket focus source shows, as HyperDrive's
 * layout/bracket_focus does: the bracket placed by HyperDrive
 * (bracket.channels.<channel>.placement), the layout theme's bracket options,
 * what's in focus on the channel (bracket.focus.<channel>) and the camera's
 * moves. No OBS or Qt here.
 */

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace hd::bracket {

using json = nlohmann::json;

// Sizes in world pixels, as the layout's
constexpr double kPadding = 60;     // around what's in focus, on screen
constexpr double kLabelRoom = 90;   // above or under it, for the caption
constexpr double kLabelMargin = 32; // between the caption and the edge
constexpr double kTitleHeight = 100;
constexpr double kHeaderRoom = 56; // a round name's above its sets (BracketPlacement.py's HEADER_H)
constexpr double kFadeTime = 0.6;

struct Box {
	double x = 0, y = 0, w = 0, h = 0;
	bool operator==(const Box &o) const { return x == o.x && y == o.y && w == o.w && h == o.h; }
};
Box unite(const Box &a, const Box &b);
bool overlaps(const Box &a, const Box &b);

struct Line {
	std::string from;
	/** "" for an arrow out of the phase */
	std::string to;
	std::vector<std::array<double, 2>> points;
	bool arrow = false;
	/** An arrow's: where the players going on go, after its tip */
	std::string label;
	/** Its points, and its label (20px text, about 12px a letter, in a chip) */
	Box bounds() const;
	/** Where its label goes: (x, middle) */
	std::array<double, 2> labelAt() const;
};

struct Placement {
	std::map<std::string, Box> sets, headers, byes;
	std::optional<Box> standings;
	std::vector<Line> lines;
	double width = 0, height = 0;
};

/** bracket.channels.<channel>.placement, or nothing (none, or an older HyperDrive) */
std::optional<Placement> parsePlacement(const json *placement);

/** A color as 0xAARRGGBB: "#rrggbb", Qt's "#aarrggbb" or "rgb[a](r, g, b[, a])" */
uint32_t parseColor(const std::string &color, uint32_t fallback);
/** Dark or white text, whichever reads better on a color */
uint32_t textOn(uint32_t color);

struct Fill {
	Fill(uint32_t c = 0) : color(c), color2(c) {}
	uint32_t color;
	uint32_t color2;
	bool gradient = false;
	/** CSS: "to right", "135deg"... */
	std::string direction;
	double position = 50;
};

/** How a fill is at a point t (0 to 1) along its gradient: 0 its color, 1 its second (CSS's color hint at position) */
double fillMix(const Fill &fill, double t);

/** The design choices of the layout theme's Bracket Focus section, which the source can override (colors 0: the theme's) */
struct Style {
	// Sets: how much a loser fades, and its mark (none, strike, italic); a winner's (none, bar, check, color)
	double loserFade = 0.4;
	std::string loserMark = "none", winnerMark = "none";
	bool scoreLeft = false;
	double scoreWidth = 52, scoreScale = 1;
	/** A set being played: none, dot or edge */
	std::string live = "none";
	/** The sponsor tag: accent, text or hidden; before the name with a separator */
	std::string sponsorTag = "accent", separator = " ";
	/** Names too long: cut with an ellipsis, not squeezed */
	bool ellipsis = false;
	/** plain, hash (#1) or badge; on the left or right */
	std::string seedStyle = "plain";
	bool seedRight = false;
	/** Avatars, flags and sponsor icons: the theme's corners, square, rounded or circle, and their size */
	std::string iconShape = "theme";
	double iconScale = 1;
	/** Fonts ("": the theme's), names' weight, and letter spacing */
	std::string nameFont, scoreFont, roundFont;
	bool nameBold = true;
	double letterSpacing = 1;
	// Lines: square, rounded or diagonal; decided and pending ones' colors; pending ones dashed
	std::string lineShape = "square";
	uint32_t decided = 0, pending = 0;
	bool dashPending = false;
	// The winners' and losers' sides' sets and round names
	uint32_t winnersTint = 0, losersTint = 0;
	// Round names: colors, text size, corners (-1: the theme's)
	uint32_t roundBackground = 0;
	/** Text in a color or gradient of its own (color 0: the theme's): round names, names, scores off the winner highlight */
	Fill roundText, nameText, scoreText;
	double roundScale = 1, roundRadius = -1;
	// Arrows' labels: colors, and shape (theme, pill or square)
	uint32_t labelBackground = 0, labelText = 0;
	std::string labelShape = "theme";
	// Standings: the columns in order, shaded every other row, the top N's color
	std::string columns = "rank,name,record,points,diff,buchholz";
	bool zebra = false;
	uint32_t topColor = 0;
};

/** The layout theme's options the bracket focus layout uses (layout_theme.values) */
struct Theme {
	bool avatar = true, character = true, countryFlag = true, stateFlag = true, seed = true;
	bool roundNames = true, identifier = false, pending = true, dimLosers = true, focusLabel = true;
	/** text_case "uppercase" */
	bool upper = false;
	/** A faint outline under the text: HyperDrive's layouts have none anymore, so only where a theme or the source asks */
	bool textOutline = false;
	/** The theme's font, or "" for the layout's */
	std::string font;
	uint32_t text = 0xffffffff, background = 0xff12111c, accent = 0xffffb800, scoreText = 0xffffffff;
	uint32_t winner = 0xffffb800, onWinner = 0xff111214, lines = 0xff000000, focus = 0xffffb800;
	/** The standings' cells */
	uint32_t chip = 0xff12111c, chipText = 0xffffffff;
	Fill score{0xff26272c}, sponsor;
	/** The background and the standings' cells with their gradients (background and chip: their first colors) */
	Fill backgroundFill{0xff12111c}, chipFill{0xff12111c};
	double radius = 12;
	/** Text size (1 = the layout's), lines' width in world pixels, cards' shadow (1 = main.css's) */
	double textScale = 1, lineWidth = 5, shadow = 1;
	/** A round name in focus's accent: under, over, left, outline, fill or none, and its thickness */
	std::string roundAccent = "under";
	double roundAccentSize = 4;
	Style style;
	/** The focus caption: where ("top_left"... see CaptionPlace), its accent, shape (theme, pill, square) and sizes */
	std::string captionPosition = "bottom_center", captionAccent = "under", captionShape = "theme";
	double captionMargin = 32, captionAccentSize = 4, captionPadding = 28, captionScale = 1, captionOpacity = 1;
	/** 0: the theme's background and text */
	uint32_t captionBackground = 0;
	Fill captionText;
	/** The camera: room around what's in focus, the least it zooms (0: none), and its move (smooth, sine, out, linear) */
	double padding = 60, minZoom = 0;
	std::string easing = "smooth";
	/** Opacity of what's out of focus */
	double focusDim = 0.3;
	/** The most a set is enlarged (2 = 200%) */
	double maxZoom = 2;
	/** Seconds the camera takes to move */
	double focusTime = 1;
	/** Animation speed, 1 = normal; 0 = no animations */
	double speed = 1;
	int highlightTop = 0;
	bool gameDiff = true, points = true, buchholz = false;
	/** focus_glow_<mode> off, and focus_glow_color_<mode> with focus_glow_custom_<mode> on */
	std::set<std::string> noGlow;
	std::map<std::string, uint32_t> glowColors;

	bool glows(const std::string &mode) const { return !noGlow.count(mode); }
	uint32_t glowColor(const std::string &mode) const;
};

Theme parseTheme(const json *layoutTheme);

/** What's in focus on a channel */
struct Focus {
	std::string mode;
	/** The sets in focus that are placed */
	std::set<std::string> sets;
	/** Round names highlighted: in focus, or with a set in focus */
	std::set<std::string> rounds;
	/** Whether sets are in focus: the rest is dimmed */
	bool active = false;
	/** Outlined, with the theme's glow on for the mode */
	bool glow = false;
	uint32_t color = 0;
	std::string label;
	/** player mode: the player's slot */
	std::string player;
	/**
	 * Copies of the round names of sets in focus that are far above them
	 * (the winners side's, in a run through losers), pinned just above
	 * them: "<y>:<round key>": where
	 */
	std::map<std::string, Box> pins;
	/** What the camera shows, in world pixels, with the round names above it */
	Box box;

	bool lineFocused(const Line &line) const;
};

/**
 * The focus (bracket.focus.<channel>, null for none) on a bracket
 * (bracket.channels.<channel>.bracket) placed in a world of `world`'s size.
 */
Focus computeFocus(const json *focus, const json *bracket, const Placement &placed, const Theme &theme,
		   const Box &world);

/** The camera: shows the world point (cx, cy) at (ax, ay) on screen, at a scale */
struct View {
	double cx = 0, cy = 0, ax = 0, ay = 0, scale = 1;
	/** Where it puts the world's corner */
	double left() const { return ax - cx * scale; }
	double top() const { return ay - cy * scale; }
	/** What it shows of the world, in a viewport */
	Box shows(double width, double height) const;
};

/** Where the focus caption goes: one of the 8 places along the edges */
struct CaptionPlace {
	/** 0 top, 1 middle, 2 bottom */
	int row = 2;
	/** 0 left, 1 center, 2 right */
	int column = 1;
	/** "top_left", "middle_right", "bottom_center"... (bottom center otherwise) */
	static CaptionPlace parse(const std::string &value);
};

/** Room the camera leaves free in the viewport, from each edge */
struct Room {
	double top = 0, bottom = 0, left = 0, right = 0;
};

/**
 * The room for a caption (as wide as width) at a place: above or under what's
 * in focus at the top or the bottom, beside it in the middle
 */
Room captionRoom(const CaptionPlace &place, double width, double margin = kLabelMargin, double height = 50);

/** Where a caption of a size goes in a viewport (page pixels): its bottom center */
std::array<double, 2> captionAt(const CaptionPlace &place, const Box &viewport, double width, double height,
				double margin = kLabelMargin);

/** The view of a box in a viewport, leaving room free, and padding around it */
View fitView(const Box &target, double width, double height, const Room &room, double maxZoom,
	     double padding = kPadding);
/**
 * The view t (0 to 1) of the way from a to b: the scale changes
 * geometrically, around the one point that stays put on screen, so zooming
 * in feels like zooming out played backwards.
 */
View between(const View &a, const View &b, double t);

double easeInOut(double t);
double easeOut(double t);
double easeSine(double t);

} // namespace hd::bracket
