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
#include "source.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <graphics/image-file.h>
#include <obs-module.h>
#include <util/platform.h>

#include "bracket/paint.hpp"
#include "companion.hpp"
#include "core/state.hpp"
#include "plugin-support.h"
#include <QCollator>
#include <QFontDatabase>
#include "ui/bracket-editor.hpp"

namespace {

using namespace hd::bracket;
using json = nlohmann::json;

constexpr const char *kId = "hyperdrive_bracket_focus";
// The layout's: sets come in over STAGGER_TIME at most, a content change
// fades over HD.set()'s time
constexpr double kStaggerTime = 1.5, kSetIn = 0.4, kContentFade = 0.5;
// The settings that show, hide or keep the theme's choice
constexpr const char *kThemeChoices[] = {"show_caption", "glow",      "dim_losers", "round_names", "pending",
					 "avatar",       "character", "flags",      "seed"};
// The same, on or off: the text's, and the sets' and standings' extras
constexpr const char *kToggles[] = {"uppercase", "text_outline", "identifier", "game_diff", "points", "buchholz"};
// HyperDrive's focus modes, each with its own outline
constexpr const char *kGlowModes[] = {"sets", "rounds", "side", "player", "follow", "tour"};
// The colors the source can set instead of the theme's (0: the theme's)
const std::pair<const char *, uint32_t Theme::*> kColors[] = {
	{"text", &Theme::text},         {"background", &Theme::background},
	{"accent", &Theme::accent},     {"score_text", &Theme::scoreText},
	{"winner", &Theme::winner},     {"on_winner", &Theme::onWinner},
	{"lines", &Theme::lines},       {"chip", &Theme::chip},
	{"chip_text", &Theme::chipText}};

/** An OBS color (0xAABBGGRR) as 0xAARRGGBB */
uint32_t argb(uint32_t c)
{
	return (c & 0xff00ff00) | ((c & 0xff) << 16) | ((c >> 16) & 0xff);
}

/** The source's settings that change the layout theme's */
void overrideTheme(Theme &t, const json &s)
{
	auto choice = [&s](const char *key, std::initializer_list<bool *> values) {
		std::string v = s.value(key, "theme");
		for (bool *b : values)
			*b = v == "theme" ? *b : v == "on";
	};
	choice("show_caption", {&t.focusLabel});
	choice("dim_losers", {&t.dimLosers});
	choice("round_names", {&t.roundNames});
	choice("pending", {&t.pending});
	choice("avatar", {&t.avatar});
	choice("character", {&t.character});
	choice("flags", {&t.countryFlag, &t.stateFlag});
	choice("seed", {&t.seed});
	for (auto [key, value] : {std::pair<const char *, bool *>{"uppercase", &t.upper},
				  {"text_outline", &t.textOutline},
				  {"identifier", &t.identifier},
				  {"game_diff", &t.gameDiff},
				  {"points", &t.points},
				  {"buchholz", &t.buchholz}})
		choice(key, {value});
	auto color = [&s](const std::string &key) {
		uint32_t c = s.value("color_" + key, 0u);
		return c >> 24 ? argb(c) | 0xff000000 : 0;
	};
	for (auto [key, field] : kColors)
		if (uint32_t c = color(key))
			t.*field = c;
	if (uint32_t c = color("score"))
		t.score = Fill(c);
	// Text that reads on a winner of its own color
	if (color("winner") && !color("on_winner"))
		t.onWinner = textOn(t.winner);
	if (std::string font = s.value("font", ""); !font.empty())
		t.font = font;
	if (int radius = s.value("corner_radius", -1); radius >= 0)
		t.radius = radius;
	if (int top = s.value("highlight_top", -1); top >= 0)
		t.highlightTop = top;
	// The theme's Bracket Focus section, unless set here: a choice other than "theme", a number from 0, a color
	auto pick = [&s](const char *key, std::string &out) {
		auto it = s.find(key);
		if (it != s.end() && it->is_string() && !it->get_ref<const std::string &>().empty() && *it != "theme")
			out = it->get<std::string>();
	};
	auto picked = [&pick](const char *key, const std::string &current) {
		std::string value = current;
		pick(key, value);
		return value;
	};
	auto amount = [&s](const char *key, double &out, double scale = 1, int least = 0) {
		auto it = s.find(key);
		if (it != s.end() && it->is_number() && it->get<int>() >= 0)
			out = std::max(least, it->get<int>()) * scale;
	};
	// "theme", "on" or "off"; older versions saved a switch
	auto toggle = [&s](const char *key, bool &out) {
		auto it = s.find(key);
		if (it != s.end() && (it->is_boolean() || *it == "on" || *it == "off"))
			out = it->is_boolean() ? it->get<bool>() : *it == "on";
	};
	auto own = [&color](const std::string &key, uint32_t &out) {
		if (uint32_t c = color(key))
			out = c;
	};
	if (color("background"))
		t.backgroundFill = Fill(t.background);
	if (color("chip"))
		t.chipFill = Fill(t.chip);
	amount("text_size", t.textScale, 0.01, 10);
	amount("line_width", t.lineWidth, 1, 1);
	amount("shadow", t.shadow, 0.01);
	Style &st = t.style;
	amount("loser_fade", st.loserFade, 0.01);
	pick("loser_mark", st.loserMark);
	pick("winner_mark", st.winnerMark);
	st.scoreLeft = picked("score_side", st.scoreLeft ? "left" : "right") == "left";
	amount("score_width", st.scoreWidth);
	amount("score_size", st.scoreScale, 0.01);
	pick("live_marker", st.live);
	pick("sponsor_tag", st.sponsorTag);
	pick("sponsor_separator", st.separator);
	st.ellipsis = picked("long_names", st.ellipsis ? "ellipsis" : "squeeze") == "ellipsis";
	pick("seed_style", st.seedStyle);
	st.seedRight = picked("seed_side", st.seedRight ? "right" : "left") == "right";
	pick("icon_shape", st.iconShape);
	amount("icon_size", st.iconScale, 0.01);
	pick("name_font", st.nameFont);
	pick("score_font", st.scoreFont);
	pick("round_font", st.roundFont);
	st.nameBold = picked("name_weight", st.nameBold ? "bold" : "normal") == "bold";
	amount("letter_spacing", st.letterSpacing);
	pick("line_shape", st.lineShape);
	own("line_decided", st.decided);
	own("line_pending", st.pending);
	toggle("pending_dashed", st.dashPending);
	own("winners", st.winnersTint);
	own("losers", st.losersTint);
	own("round_background", st.roundBackground);
	// Text's own color, a gradient with a second one
	auto ownText = [&s, &color](const std::string &key, Fill &out) {
		uint32_t first = color(key), second = color(key + "_to");
		if (!first)
			return;
		out = Fill(first);
		if (second) {
			out.gradient = true;
			out.color2 = second;
			std::string direction = s.value(key + "_direction", "right");
			std::replace(direction.begin(), direction.end(), '_', ' ');
			out.direction = "to " + direction;
			out.position = s.value(key + "_position", 50);
		}
	};
	ownText("round_text", st.roundText);
	ownText("name_text", st.nameText);
	ownText("score_text", st.scoreText);
	amount("round_text_size", st.roundScale, 0.01);
	amount("round_corners", st.roundRadius);
	own("arrow_background", st.labelBackground);
	own("arrow_text", st.labelText);
	pick("arrow_shape", st.labelShape);
	pick("standings_columns", st.columns);
	toggle("standings_zebra", st.zebra);
	own("standings_top", st.topColor);
	pick("round_accent", t.roundAccent);
	amount("round_accent_size", t.roundAccentSize, 1, 1);
	pick("caption_position", t.captionPosition);
	amount("caption_margin", t.captionMargin);
	pick("caption_accent", t.captionAccent);
	amount("caption_accent_size", t.captionAccentSize, 1, 1);
	pick("caption_shape", t.captionShape);
	amount("caption_padding", t.captionPadding);
	amount("caption_text_size", t.captionScale, 0.01);
	amount("caption_opacity", t.captionOpacity, 0.01);
	own("caption_background", t.captionBackground);
	ownText("caption_text", t.captionText);
	amount("focus_padding", t.padding);
	amount("min_zoom", t.minZoom, 0.01);
	pick("easing", t.easing);
	if (int dim = s.value("focus_dim", -1); dim >= 0)
		t.focusDim = dim / 100.0;
	if (int ms = s.value("focus_time", -1); ms >= 0)
		t.focusTime = ms / 1000.0;
	if (int speed = s.value("speed", -1); speed >= 0)
		t.speed = speed / 100.0;
	if (s.value("custom_focus_color", false)) {
		t.focus = argb(s.value("focus_color", 0u)) | 0xff000000;
		t.glowColors.clear();
	}
	// Every mode's outline, then each one's
	for (const char *mode : kGlowModes) {
		std::string m = mode, glow = s.value("glow_" + m, "theme");
		if (glow == "theme")
			glow = s.value("glow", "theme");
		if (glow == "on")
			t.noGlow.erase(m);
		else if (glow == "off")
			t.noGlow.insert(m);
		if (uint32_t c = color("glow_" + m))
			t.glowColors[m] = c;
	}
}

// Draws a premultiplied picture, faded by color (its opacity in each channel)
constexpr const char *kEffect = R"(
uniform float4x4 ViewProj;
uniform texture2d image;
uniform float4 color;
// Colors drawn from OBS sources: a picture painted with a primary color for each (image has them black), the
// sources' pictures, how much of each a shape is made of (xyz) or a picture with a mask (w), and where the quad
// is on them
uniform texture2d mask;
uniform texture2d fill0;
uniform texture2d fill1;
uniform texture2d fill2;
uniform float4 fill;
uniform float4 fillRect;
// 0: a picture; 1: a focus ring and its glow; 2: a card's shadow; 3: the page's dark edges;
// 4: a picture out of focus, grayed
uniform float mode;
// A picture out of focus: how gray (0 to 1)
uniform float gray;
// The rounded box: its center and half size, from the quad's corner, in world pixels
uniform float4 shape;
uniform float2 size;
uniform float radius;
// A screen pixel, in world pixels
uniform float px;
sampler_state textureSampler { Filter = Linear; AddressU = Clamp; AddressV = Clamp; };
struct VertInOut { float4 pos : POSITION; float2 uv : TEXCOORD0; };
VertInOut VSDefault(VertInOut vert_in)
{
	VertInOut vert_out;
	vert_out.pos = mul(float4(vert_in.pos.xyz, 1.0), ViewProj);
	vert_out.uv = vert_in.uv;
	return vert_out;
}
float distanceOut(float2 p)
{
	float2 q = abs(p) - shape.zw + radius;
	return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
}
float erfcApprox(float x)
{
	float x2 = x * x;
	return 1.0 - sqrt(1.0 - exp(-x2 * (1.2732395 + 0.147 * x2) / (1.0 + 0.147 * x2)));
}
// A layer of index.css's --bf-shadow: the box moved down dy, blurred over blur
float shadowLayer(float2 p, float dy, float blur, float alpha)
{
	float b = max(blur, px);
	return 1.0 - alpha * saturate((b * 0.5 - distanceOut(p - float2(0.0, dy))) / b);
}
float3 fillColor(float2 uv, float3 m)
{
	float2 f = fillRect.xy + uv * fillRect.zw;
	return m.r * fill0.Sample(textureSampler, f).rgb + m.g * fill1.Sample(textureSampler, f).rgb +
	       m.b * fill2.Sample(textureSampler, f).rgb;
}
// A painted color adds to the picture in proportion: what a primary adds is how much of its source shows
float4 picture(float2 uv)
{
	float4 c = image.Sample(textureSampler, uv);
	if (fill.w > 0.5)
		c.rgb += fillColor(uv, saturate(mask.Sample(textureSampler, uv).rgb - c.rgb));
	return c;
}
float4 PSDraw(VertInOut vert_in) : TARGET
{
	if (mode < 0.5)
		return picture(vert_in.uv) * color;
	if (mode > 3.5) {
		float4 c = picture(vert_in.uv);
		float g = dot(c.rgb, float3(0.2126, 0.7152, 0.0722));
		c.rgb = lerp(c.rgb, float3(g, g, g), gray);
		return c * color;
	}
	if (mode > 2.5) {
		float2 q = (vert_in.uv * 2.0 - 1.0) * float2(1.0, 0.85);
		return color * smoothstep(0.55, 1.35, length(q));
	}
	float2 p = vert_in.uv * size - shape.xy;
	if (mode > 1.5)
		return color * (1.0 - shadowLayer(p, 2.0, 2.0, 0.12) * shadowLayer(p, 3.0, 1.0, 0.14) *
					      shadowLayer(p, 1.0, 5.0, 0.12));
	// box-shadow: 0 0 0 4px, and 0 0 28px 4px: a ring, and a glow around it
	// fading out over 28px (a blur of 14px's deviation)
	float d = distanceOut(p);
	float ring = saturate(d / px + 0.5) * saturate((4.0 - d) / px + 0.5);
	float glow = d > 3.0 ? 0.5 * erfcApprox((d - 3.0) / 19.79899) : 0.0;
	float4 tint = color;
	if (fill.x + fill.y + fill.z > 0.5)
		tint.rgb = fillColor(vert_in.uv, fill.xyz) * color.a;
	return tint * (ring + glow * (1.0 - ring));
}
technique Draw { pass { vertex_shader = VSDefault(vert_in); pixel_shader = PSDraw(vert_in); } }
)";

// What's out of focus, blurred: Spectrum's dual Kawase blur, as
// https://blog.en.uwa4d.com/2022/09/06/screen-post-processing-effects-chapter-5-dual-blur-and-its-implementation/
// defines it. Drawn at half size, halved twice, doubled back once: most of the work on small pictures
constexpr const char *kKawase = R"(
uniform float4x4 ViewProj;
uniform texture2d image;
uniform float2 texel_step;
sampler_state textureSampler { Filter = Linear; AddressU = Clamp; AddressV = Clamp; MinLOD = 0; MaxLOD = 0; };
struct VertData { float4 pos : POSITION; float2 uv : TEXCOORD0; };
VertData VSDefault(VertData v)
{
	v.pos = mul(float4(v.pos.xyz, 1.0), ViewProj);
	return v;
}
float4 down(float2 uv)
{
	float2 h = 0.5 * texel_step;
	return (4.0 * image.Sample(textureSampler, uv) + image.Sample(textureSampler, uv + h) +
		image.Sample(textureSampler, uv + float2(-h.x, h.y)) + image.Sample(textureSampler, uv + float2(h.x, -h.y)) +
		image.Sample(textureSampler, uv - h)) / 8.0;
}
float4 up(float2 uv)
{
	float2 s = texel_step, h = 0.5 * texel_step;
	return (image.Sample(textureSampler, uv + float2(0.0, s.y)) + image.Sample(textureSampler, uv - float2(0.0, s.y)) +
		image.Sample(textureSampler, uv + float2(s.x, 0.0)) + image.Sample(textureSampler, uv - float2(s.x, 0.0)) +
		2.0 * (image.Sample(textureSampler, uv + h) + image.Sample(textureSampler, uv + float2(-h.x, h.y)) +
		       image.Sample(textureSampler, uv + float2(h.x, -h.y)) + image.Sample(textureSampler, uv - h))) / 12.0;
}
float4 PSDown(VertData v) : TARGET { return down(v.uv); }
float4 PSUp(VertData v) : TARGET { return up(v.uv); }
technique Down { pass { vertex_shader = VSDefault(v); pixel_shader = PSDown(v); } }
technique Up { pass { vertex_shader = VSDefault(v); pixel_shader = PSUp(v); } }
)";
// From the half-size layer: a quarter, an eighth, a quarter again
constexpr int kKawaseLevels = 2;

/** What's uploaded to the GPU in a frame, at most (one picture at least) */
constexpr size_t kUploadBytes = 8 << 20;

double now()
{
	return os_gettime_ns() / 1e9;
}

size_t hashOf(const std::string &s)
{
	return std::hash<std::string>()(s);
}

// What's drawn, bottom to top
enum Kind { kLine, kRound, kByes, kStandings, kSet, kPin, kGlowLine, kBar, kRing, kTitle, kLabel };

/** What the source's thread made of the state: drawn until the next one */
struct Model {
	Scene scene;
	Placement placed;
	Focus focus;
	Box world;
	double maxZoom = 2;
	/** Changes when the bracket must be drawn again from scratch */
	size_t signature = 0;
	/** Changes when the camera, the dimming or the outlines change */
	size_t focusKey = 0;
	json title;
	uint32_t width = 1920, height = 1080;
	bool showTitle = true, titleBottom = false, titleClear = false, intro = true;
	/** Not hidden by Display Controls: its folder (bracket_focus) and its groups on */
	bool visible = true;
	TitleStyle titleStyle;
	double titleScale = 1, padding = kPadding, minZoom = 0, captionMargin = kLabelMargin, maxTexture = 4096;
	std::string easing;
	/** Under everything, 0xAARRGGBB (0: none), or a picture (fill, fit, stretch or tile) */
	uint32_t background = 0;
	std::shared_ptr<gs_image_file_ex_t> image;
	std::string imageFit;
	/** Or an OBS source's picture, by its name */
	std::string fill;
	/**
	 * Colors drawn from OBS sources (3 at most, by name): the model with those colors black, and with each
	 * source's a primary (red, green, blue). The pictures are painted from both
	 */
	std::vector<std::string> fills;
	std::shared_ptr<const Model> dark, keyed;
	/** Each piece shows its sources whole, not its part of them on the page */
	bool fillPiece = false;
	/** What the unset colors show */
	std::map<std::string, uint32_t> colors;
	double titleHeight() const { return showTitle ? kTitleHeight * titleScale : 0; }
	/** What the title bar takes from the bracket: nothing when it floats over it */
	double titleRoom() const { return titleStyle.fit ? 0 : titleHeight(); }
	/** A floating title on the caption's edge: the caption goes past it */
	double captionInset() const
	{
		return showTitle && titleStyle.fit && caption.row == (titleBottom ? 2 : 0) ? titleHeight() : 0;
	}
	/** The focus caption: where it goes, and its width (for the camera's room) */
	CaptionPlace caption;
	CaptionStyle captionStyle;
	double captionWidth = 0, captionHeight = 50;
	/** A floating title's picture, in its own pixels (before titleScale) */
	Box titleBox;
	/** Nothing in focus: the camera shows the whole, holds, tours the rounds (every tourInterval s) or drifts */
	std::string idle = "whole";
	double tourInterval = 6;
	std::vector<Box> tourBoxes;
	/** Out of focus: faded, gray or blurred; the page's dark edges in focus (0 to 1); the outline's pulse (s) */
	std::string outOfFocus = "fade";
	double vignette = 0, pulse = 0;
	/** The intro: where sets come from, in what order; the caption's and title's motions */
	std::string introStyle = "left", introOrder = "rounds", captionMotion = "fade", titleMotion = "none";
	bool scoreFlash = false;
	/** Each set's score, to flash the ones that change */
	std::map<std::string, size_t> scores;
	/** Each line's color (0: the theme's), and whether it's dashed */
	std::vector<std::pair<uint32_t, bool>> lineLooks;
	/** What each piece shows, by key */
	std::map<std::string, size_t> content;
};

/** A slot's player, team, or where they come from */
std::string slotName(const json &players, const json &slot)
{
	std::string id = hd::text(hd::get(slot, "id"));
	const json *team = id.empty() || id == "0" || !players.is_object() || !players.contains(id) ? nullptr
												    : &players[id];
	if (!team)
		return hd::text(hd::get(slot, "source"));
	const json *members = hd::get(*team, "player");
	std::string name = members && members->size() == 1 ? "" : hd::text(hd::get(*team, "name"));
	if (name.empty() && members && (members->is_object() || members->is_array()))
		for (const json &member : *members)
			if (std::string n = hd::text(hd::get(member, "name")); !n.empty())
				name += (name.empty() ? "" : " / ") + n;
	return name;
}

/** What templates fill in: the tournament's, and the leftmost set in focus's */
std::map<std::string, std::string> placeholders(const Model &m, const json &info, const json &channel)
{
	std::string id;
	for (const std::string &set : m.focus.sets)
		if (id.empty() || m.placed.sets.at(set).x < m.placed.sets.at(id).x)
			id = set;
	const json &set = m.scene.bracket.contains("sets") && m.scene.bracket["sets"].contains(id)
				  ? m.scene.bracket["sets"][id]
				  : json::object();
	std::map<std::string, std::string> values = {{"label", m.focus.label},
						     {"tournament", hd::text(hd::get(info, "tournamentName"))},
						     {"event", hd::text(hd::get(info, "eventName"))},
						     {"phase", m.title.value("phase", "")},
						     {"group", hd::text(hd::get(channel, "phaseGroup"))}};
	if (const json *sides = hd::get(m.scene.bracket, "sides"); sides && sides->is_object())
		for (const json &columns : *sides)
			for (const json &column : columns.is_array() ? columns : json::array())
				if (const json *sets = hd::get(column, "sets"); sets && sets->is_array())
					for (const json &s : *sets)
						if (hd::text(&s) == id)
							values["round"] = hd::text(hd::get(column, "name"));
	const json *seats = hd::get(set, "players"), *score = hd::get(set, "score");
	for (size_t n = 0; n < 2; n++) {
		std::string slot = std::to_string(n + 1);
		if (seats && seats->is_array() && seats->size() > n)
			values["player" + slot] = slotName(m.scene.players, (*seats)[n]);
		if (score && score->is_array() && score->size() > n && !(*score)[n].is_null())
			values["score" + slot] = hd::number(&(*score)[n]) == -1 ? "DQ" : hd::text(&(*score)[n]);
	}
	return values;
}

/** A template, its {placeholders} filled in */
std::string fill(std::string text, const std::map<std::string, std::string> &values)
{
	for (const auto &[key, value] : values)
		for (size_t at; (at = text.find("{" + key + "}")) != std::string::npos;)
			text.replace(at, key.size() + 2, value);
	return text;
}

struct Options {
	/** The HyperDrive instance, "" for the default */
	std::string instance;
	std::string channel = "main";
	/** All the settings, defaults included */
	json s = json::object();
};

/** A value fading from one to another */
struct Anim {
	double from = 1, to = 1, start = 0, duration = 0;
	double at(double t) const
	{
		if (duration <= 0 || t >= start + duration)
			return to;
		return t <= start ? from : from + (to - from) * easeSine((t - start) / duration);
	}
	void go(double target, double t, double time)
	{
		from = at(t);
		to = target;
		start = t;
		duration = time;
	}
};

struct Texture {
	gs_texture_t *tex = nullptr;
	Box at;
	double scale = 0;
	size_t content = 0;
	bool incomplete = false;
	uint64_t assets = 0;
	/** When it was uploaded */
	double painted = 0;
	/** Painted with the sources' colors as primaries */
	gs_texture_t *mask = nullptr;
	void release()
	{
		gs_texture_destroy(tex);
		gs_texture_destroy(mask);
		tex = mask = nullptr;
	}
};

struct Element {
	Kind kind = kSet;
	/** A set whose score changed: when */
	double flashAt = -1;
	std::string id;
	/** In world pixels (page pixels for the title and caption) */
	Box box;
	int line = -1;
	size_t content = 0;
	Texture tex, old;
	double fadeStart = 0;
	Anim opacity;
	double introAt = -1;
	/** An outline fading out, then removed */
	bool gone = false;
};

/** An OBS source drawn here (this one's own reference), on a picture of its own; drawn this frame */
struct Live {
	obs_source_t *source = nullptr;
	gs_texrender_t *render = nullptr;
	bool drawn = false;
};

struct Job {
	std::shared_ptr<const Model> model;
	std::string key;
	Kind kind;
	std::string id;
	int line;
	Box box;
	double scale;
	size_t content;
	uint64_t assets;
};

struct Result {
	std::string key;
	size_t content;
	double scale;
	uint64_t assets;
	Sprite sprite;
};

std::string keyOf(Kind kind, const std::string &id)
{
	return std::to_string(kind) + ":" + id;
}

class Source;
std::mutex sourcesMutex;
std::set<Source *> sources;

class Source {
public:
	explicit Source(obs_source_t *self) : self_(self)
	{
		obs_enter_graphics();
		char *error = nullptr;
		effect_ = gs_effect_create(kEffect, "hyperdrive-bracket.effect", &error);
		if (!effect_)
			obs_log(LOG_ERROR, "Bracket focus effect: %s", error ? error : "?");
		imageParam_ = effect_ ? gs_effect_get_param_by_name(effect_, "image") : nullptr;
		colorParam_ = effect_ ? gs_effect_get_param_by_name(effect_, "color") : nullptr;
		for (auto [param, name] : {std::pair{&modeParam_, "mode"},
					   {&shapeParam_, "shape"},
					   {&sizeParam_, "size"},
					   {&radiusParam_, "radius"},
					   {&pxParam_, "px"},
					   {&grayParam_, "gray"},
					   {&maskParam_, "mask"},
					   {&fillParam_, "fill"},
					   {&fillRectParam_, "fillRect"},
					   {&fillParams_[0], "fill0"},
					   {&fillParams_[1], "fill1"},
					   {&fillParams_[2], "fill2"}})
			*param = effect_ ? gs_effect_get_param_by_name(effect_, name) : nullptr;
		bfree(error);
		// Every parameter has a value before the first draw, whichever comes first
		if (effect_) {
			struct vec4 zero4;
			struct vec2 zero2;
			vec4_zero(&zero4);
			vec2_zero(&zero2);
			for (gs_eparam_t *param : {colorParam_, shapeParam_, fillParam_, fillRectParam_})
				gs_effect_set_vec4(param, &zero4);
			gs_effect_set_vec2(sizeParam_, &zero2);
			for (gs_eparam_t *param : {modeParam_, radiusParam_, grayParam_})
				gs_effect_set_float(param, 0);
			gs_effect_set_float(pxParam_, 1);
		}
		world_ = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		kawase_ = gs_effect_create(kKawase, "hyperdrive-bracket-kawase.effect", &error);
		bfree(error);
		layer_ = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		for (Live &live : live_)
			live.render = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		const uint32_t none = 0;
		const uint8_t *pixel = reinterpret_cast<const uint8_t *>(&none);
		blank_ = gs_texture_create(1, 1, GS_BGRA, 1, &pixel, 0);
		for (gs_texrender_t *&level : levels_)
			level = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		obs_leave_graphics();
		std::lock_guard<std::mutex> lock(sourcesMutex);
		sources.insert(this);
		// Painting is most of the work: on a few threads (the first also makes the model)
		unsigned n = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u);
		for (unsigned i = 0; i < n; i++)
			threads_.emplace_back([this, i]() { run(i == 0); });
	}

	~Source()
	{
		stop();
		for (Live &live : live_)
			setFill(live, nullptr);
		{
			std::lock_guard<std::mutex> lock(sourcesMutex);
			sources.erase(this);
		}
		obs_enter_graphics();
		for (auto &[key, e] : elements_) {
			e.tex.release();
			e.old.release();
		}
		gs_texrender_destroy(world_);
		gs_effect_destroy(effect_);
		gs_texrender_destroy(layer_);
		for (Live &live : live_)
			gs_texrender_destroy(live.render);
		gs_texture_destroy(blank_);
		for (gs_texrender_t *level : levels_)
			gs_texrender_destroy(level);
		gs_effect_destroy(kawase_);
		obs_leave_graphics();
	}

	void stop()
	{
		{
			std::lock_guard<std::mutex> lock(mutex_);
			stopping_ = true;
		}
		wake_.notify_all();
		for (std::thread &thread : threads_)
			thread.join();
		threads_.clear();
	}

	void update(obs_data_t *settings)
	{
		Options o;
		// As HyperDrive keeps it (HDBracket.ChannelName()): no dots or extra spaces
		std::string name = obs_data_get_string(settings, "channel");
		std::replace(name.begin(), name.end(), '.', ' ');
		std::istringstream words(name);
		std::string channel;
		for (std::string word; words >> word;)
			channel += (channel.empty() ? "" : " ") + word;
		channel = channel.substr(0, 40);
		while (!channel.empty() && channel.back() == ' ')
			channel.pop_back();
		o.channel = channel.empty() ? "main" : channel;
		o.instance = obs_data_get_string(settings, "instance");
		o.s = json::parse(obs_data_get_json_with_defaults(settings), nullptr, false);
		{
			std::lock_guard<std::mutex> lock(mutex_);
			// The intro changed (not the first settings): played again, to see it
			for (const char *key : {"intro", "intro_style", "intro_order", "title_motion"})
				if (!options_.s.empty() && options_.s.value(key, json()) != o.s.value(key, json()))
					replay_ = 1;
			options_ = o;
			dirty_ = true;
		}
		width_ = static_cast<uint32_t>(std::max<long long>(1, obs_data_get_int(settings, "width")));
		height_ = static_cast<uint32_t>(std::max<long long>(1, obs_data_get_int(settings, "height")));
		wake_.notify_all();
	}

	obs_source_t *self() const { return self_; }
	/** A source drawn here: shown and active as this one is, unless it shows this one */
	void setFill(Live &live, obs_source_t *source)
	{
		obs_source_t *old = live.source;
		if (source && !obs_source_add_active_child(self_, source))
			source = nullptr;
		{
			std::lock_guard<std::mutex> lock(fillMutex_);
			live.source = source ? obs_source_get_ref(source) : nullptr;
		}
		if (old) {
			obs_source_remove_active_child(self_, old);
			obs_source_release(old);
		}
	}
	void enumFill(obs_source_enum_proc_t callback, void *param)
	{
		std::lock_guard<std::mutex> lock(fillMutex_);
		for (Live &live : live_)
			if (live.source)
				callback(self_, live.source, param);
	}
	/** Played on the next frame: the intro (1), or the outro then the intro (2) */
	void replay(int what) { replay_ = what; }
	/** The color an unset color setting shows (the theme's, 0xAARRGGBB), 0 for none */
	uint32_t themeColor(const std::string &key)
	{
		std::lock_guard<std::mutex> lock(mutex_);
		auto it = themeColors_.find(key);
		return it == themeColors_.end() ? 0 : it->second;
	}
	uint32_t width() const { return width_; }
	uint32_t height() const { return height_; }

	// -----------------------------------------------------------------
	// The source's threads: the model from the state (the first), and the pictures

	void run(bool builds)
	{
		uint64_t seenState = 0;
		while (true) {
			std::list<Job>::iterator job;
			bool painting = false, dirty = false;
			Options options;
			{
				std::unique_lock<std::mutex> lock(mutex_);
				wake_.wait_for(lock, std::chrono::milliseconds(50),
					       [&]() { return stopping_ || (builds && dirty_) || !jobs_.empty(); });
				if (stopping_)
					return;
				if (!jobs_.empty()) {
					job = busy_.insert(busy_.end(), std::move(jobs_.front()));
					jobs_.pop_front();
					painting = true;
				}
				if (builds) {
					dirty = dirty_;
					dirty_ = false;
				}
				options = options_;
			}
			Companion *companion = Companion::instance();
			uint64_t state = companion ? companion->stateVersion() : 0;
			if (companion)
				setAssetBase(hd::baseUrl(hd::connectAddress(
					companion->hyperdrive(options.instance)->client->address())));
			if (builds && companion && (dirty || state != seenState)) {
				seenState = state;
				build(*companion, options);
			}
			if (painting) {
				Result result{job->key, job->content, job->scale, job->assets, paintJob(*job)};
				std::lock_guard<std::mutex> lock(mutex_);
				results_.push_back(std::move(result));
				busy_.erase(job);
			}
		}
	}

	/** The model, when what it's made from changed */
	void build(Companion &companion, const Options &options)
	{
		json input = {{"options", options.s}, {"name", options.channel}};
		companion.hyperdrive(options.instance)->client->withState([&](const json &state) {
			const json *channel = hd::get(state, "bracket.channels");
			channel = channel && channel->is_object() && channel->contains(options.channel)
					  ? &(*channel)[options.channel]
					  : nullptr;
			input["channel"] = channel ? *channel : json();
			const json *focus = hd::get(state, "bracket.focus");
			input["focus"] = focus && focus->is_object() && focus->contains(options.channel)
						 ? (*focus)[options.channel]
						 : json();
			std::string path = channel ? hd::text(hd::get(*channel, "playersPath")) : "";
			const json *players = path.empty() ? nullptr : hd::get(state, path + ".slot");
			input["players"] = players ? *players : json::object();
			const json *theme = hd::get(state, "layout_theme");
			input["theme"] = theme ? *theme : json();
			const json *info = hd::get(state, "tournamentInfo");
			input["info"] = info ? *info : json();
			input["visible"] =
				hd::displayState(state).shown("bracket_focus", options.s.value("display", ""));
		});
		if (input == lastInput_)
			return;
		lastInput_ = input;

		// Colors with a source ("source_<color's setting>": its name): the model twice more, with them
		// black, then a primary for each source
		json dark = options.s, keyed = options.s;
		std::vector<std::string> fills;
		for (const auto &[key, value] : options.s.items()) {
			if (key.rfind("source_", 0) || !value.is_string() || value.get<std::string>().empty())
				continue;
			std::string name = value;
			size_t n = std::find(fills.begin(), fills.end(), name) - fills.begin();
			if (n == fills.size() && n < 3)
				fills.push_back(name);
			if (n < 3) {
				dark[key.substr(7)] = 0xff000000u;
				keyed[key.substr(7)] = 0xff000000u | 0xffu << (8 * n);
			}
		}
		std::shared_ptr<Model> model = make(input, options.s);
		if (!fills.empty()) {
			model->fills = fills;
			model->dark = make(input, dark);
			model->keyed = make(input, keyed);
		}
		std::lock_guard<std::mutex> lock(mutex_);
		pending_ = model;
		themeColors_ = model->colors;
	}

	/** The model of settings */
	std::shared_ptr<Model> make(json &input, const json &s)
	{
		auto model = std::make_shared<Model>();
		const json &channel = input["channel"];
		std::optional<Placement> placed = parsePlacement(hd::get(channel, "placement"));
		bool showStandings = s.value("standings", true), showByes = s.value("byes", true);
		if (placed && !showStandings)
			placed->standings.reset();
		if (placed && !showByes)
			placed->byes.clear();
		if (!placed && !channel.is_null() && !warned_) {
			warned_ = true;
			obs_log(LOG_WARNING, "\"%s\": this HyperDrive doesn't place the bracket for OBS: update it",
				obs_source_get_name(self_));
		}
		model->width = static_cast<uint32_t>(std::max(1, s.value("width", 1920)));
		model->height = static_cast<uint32_t>(std::max(1, s.value("height", 1080)));
		model->showTitle = s.value("title", true);
		std::string titlePlace = s.value("title_position", "top_left");
		model->titleBottom = titlePlace.rfind("bottom", 0) == 0;
		TitleStyle &ts = model->titleStyle;
		ts.logo = s.value("title_logo", true);
		ts.fit = s.value("title_style", "bar") == "floating";
		ts.align = CaptionPlace::parse(titlePlace).column;
		ts.opacity = s.value("title_opacity", 100) / 100.0;
		ts.logoRight = s.value("title_logo_side", "left") == "right";
		ts.logoScale = s.value("title_logo_size", 100) / 100.0;
		ts.topSize = s.value("title_top_size", 24);
		ts.bottomSize = s.value("title_bottom_size", 20);
		ts.accent = parseAccent(s.value("title_accent", "none"));
		ts.accentSize = s.value("title_accent_size", 4);
		// Read once, not at every state change
		if (std::string logo = s.value("title_logo_file", ""); logo != logoPath_) {
			logoPath_ = logo;
			logoImage_ = logo.empty() ? QImage() : QImage(QString::fromStdString(logo));
		}
		ts.logoImage = logoImage_;
		model->titleClear = model->titleStyle.fit && s.value("title_clear", true);
		model->titleScale = std::max(10, s.value("title_size", 100)) / 100.0;
		model->idle = s.value("idle", "whole");
		model->tourInterval = std::max(1, s.value("tour_interval", 6));
		model->outOfFocus = s.value("out_of_focus", "fade");
		model->vignette = s.value("vignette", 0) / 100.0;
		std::string pulse = s.value("focus_pulse", "none");
		model->pulse = pulse == "slow" ? 2.4 : pulse == "fast" ? 1.0 : 0;
		model->introStyle = s.value("intro_style", "left");
		model->introOrder = s.value("intro_order", "rounds");
		model->captionMotion = s.value("caption_motion", "fade");
		model->titleMotion = s.value("title_motion", "none");
		model->scoreFlash = s.value("score_flash", "none") == "ring";
		model->intro = s.value("intro", true);
		model->visible = input["visible"];
		model->maxTexture = s.value("max_texture", 4096);
		model->scene.bracket = channel.contains("bracket") ? channel["bracket"] : json::object();
		model->scene.players = input["players"];
		model->scene.theme = parseTheme(&input["theme"]);
		overrideTheme(model->scene.theme, s);
		// The caption's place and the camera: the theme's, or the source's
		model->caption = CaptionPlace::parse(model->scene.theme.captionPosition);
		model->captionMargin = model->scene.theme.captionMargin;
		model->padding = model->scene.theme.padding;
		model->minZoom = model->scene.theme.minZoom;
		model->easing = model->scene.theme.easing;
		std::string background = s.value("background", "none");
		model->background = background == "theme"    ? model->scene.theme.background
				    : background == "custom" ? argb(s.value("background_color", 0u))
							     : 0;
		// Read once, here: the graphics thread only uploads it
		std::string imagePath = background == "image" ? s.value("background_image", "") : "";
		if (imagePath != imagePath_) {
			imagePath_ = imagePath;
			image_.reset();
			if (!imagePath.empty()) {
				image_.reset(new gs_image_file_ex_t(), [](gs_image_file_ex_t *image) {
					obs_enter_graphics();
					gs_image_file_ex_free(image);
					obs_leave_graphics();
					delete image;
				});
				gs_image_file_ex_init(image_.get(), imagePath.c_str(), GS_IMAGE_ALPHA_PREMULTIPLY);
			}
		}
		model->image = image_;
		model->imageFit = s.value("background_fit", "fill");
		model->fill = background == "source" ? s.value("background_source", "") : "";
		model->fillPiece = s.value("fill_mapping", "page") == "piece";
		const json &info = input["info"];
		std::string phase = hd::text(hd::get(channel, "phase"));
		model->title = {{"tournament", hd::text(hd::get(info, "tournamentName"))},
				{"event", hd::text(hd::get(info, "eventName"))},
				{"phase", phase.empty() ? hd::text(hd::get(model->scene.bracket, "name")) : phase},
				{"group", hd::text(hd::get(channel, "phaseGroup"))}};
		const Theme &theme = model->scene.theme;
		size_t themeHash = hashOf(input["theme"].dump() + s.dump());
		if (placed) {
			model->placed = *placed;
			model->world = {0, 0, placed->width, placed->height};
			if (placed->standings) {
				Sprite standings = paintStandings(model->scene, *placed->standings, 0.05);
				model->world = unite(model->world, {standings.at.x, standings.at.y, standings.at.w + 32,
								    standings.at.h + 32});
			}
		}
		model->focus = computeFocus(s.value("ignore_focus", false) ? nullptr : &input["focus"],
					    &model->scene.bracket, model->placed, theme, model->world);
		// The templates: the caption's lines, and the title's zones (without the fields it hides)
		std::map<std::string, std::string> values = placeholders(*model, info, channel);
		CaptionStyle &cs = model->captionStyle;
		if (model->focus.active) {
			if (std::string caption = s.value("caption_text", ""); !caption.empty())
				model->focus.label = fill(caption, values);
			cs.subtitle = fill(s.value("caption_subtext", ""), values);
		}
		cs.accent = parseAccent(theme.captionAccent);
		cs.accentSize = theme.captionAccentSize;
		cs.radius = theme.captionShape == "pill" ? 1e4 : theme.captionShape == "square" ? 0 : -1;
		cs.padding = theme.captionPadding;
		cs.textScale = theme.captionScale;
		cs.opacity = theme.captionOpacity;
		std::string width = s.value("caption_width", "fit");
		cs.width = width == "fixed"                             ? s.value("caption_fixed_width", 600)
			   : width == "full" && model->caption.row != 1 ? model->width - 2 * model->captionMargin
									: 0;
		cs.background = theme.captionBackground;
		cs.text = theme.captionText;
		auto color = [&s](const char *key) {
			uint32_t c = s.value(key, 0u);
			return c >> 24 ? argb(c) | 0xff000000 : 0;
		};
		for (const char *field : {"tournament", "event", "phase", "group"})
			if (!s.value("title_" + std::string(field), true))
				values[field] = "";
		model->title = json::object();
		for (const char *zone :
		     {"left_top", "left_bottom", "center_top", "center_bottom", "right_top", "right_bottom"})
			model->title[zone] = fill(s.value("title_" + std::string(zone), ""), values);
		ts.text = color("color_title_text");
		ts.accentColor = color("color_title_accent") ? color("color_title_accent") : model->focus.color;
		model->content[keyOf(kTitle, "")] = hashOf(model->title.dump()) ^ themeHash ^ ts.accentColor;
		const Focus &focus = model->focus;
		int maxZoom = s.value("max_zoom", 0);
		model->maxZoom = maxZoom > 0 ? maxZoom / 100.0 : theme.maxZoom;
		if (focus.mode == "player")
			model->scene.focusPlayer = focus.player;
		model->scene.focusColor = focus.color;

		// HDBracket.Signature(): the shape, not the scores or the players
		model->signature = hashOf(hd::get(channel, "placement") ? channel["placement"].dump() : "") ^
				   hashOf(phase + "|" + hd::text(hd::get(channel, "phaseGroup")) + "|" +
					  std::to_string(showStandings) + std::to_string(showByes)) ^
				   input["players"].size();
		// Nothing in focus: the camera stays where it was, if asked to
		if (heldSignature_ != model->signature)
			held_.reset();
		if (focus.active)
			held_ = focus.box;
		heldSignature_ = model->signature;
		if (!focus.active && held_ && s.value("idle", "whole") == "hold" && !s.value("ignore_focus", false))
			model->focus.box = *held_;
		model->focusKey = hashOf(input["focus"].dump() + "|" + s.dump() + "|" + input["theme"].dump());
		model->content[keyOf(kLabel, "")] = hashOf(focus.label + "\n" + cs.subtitle) ^ themeHash ^ focus.color;
		if (!focus.label.empty()) {
			Box caption = paintLabel(focus.label, theme, focus.color, 0.05, cs).at;
			model->captionWidth = caption.w;
			model->captionHeight = caption.h;
		}
		if (model->titleClear)
			model->titleBox = paintTitle(model->title, theme, model->width / model->titleScale, 0.05,
						     model->titleStyle)
						  .at;

		const json &sets = model->scene.bracket.contains("sets") ? model->scene.bracket["sets"] : json();
		const json &players = model->scene.players;
		for (const auto &[id, box] : model->placed.sets) {
			std::string what = themeHash ? std::to_string(themeHash) : "";
			const json &set = sets.is_object() && sets.contains(id) ? sets[id] : json();
			what += set.dump();
			if (set.contains("players") && set["players"].is_array())
				for (const json &slot : set["players"]) {
					std::string slotId = hd::text(hd::get(slot, "id"));
					if (players.is_object() && players.contains(slotId))
						what += players[slotId].dump();
					if (!model->scene.focusPlayer.empty() && slotId == model->scene.focusPlayer)
						what += "focus" + std::to_string(focus.color);
				}
			model->content[keyOf(kSet, id)] = hashOf(what);
			if (set.is_object())
				model->scores[id] =
					hashOf(set.value("score", json()).dump() + set.value("winner", json()).dump());
		}
		const json &sides = model->scene.bracket.contains("sides") ? model->scene.bracket["sides"] : json();
		// The tour: each round, its name and its sets, column by column
		for (const json &columns : sides)
			for (const json &column : columns.is_array() ? columns : json::array()) {
				auto header = model->placed.headers.find(hd::text(hd::get(column, "key")));
				if (header == model->placed.headers.end())
					continue;
				Box box = header->second;
				for (const json &id : column.value("sets", json::array()))
					if (auto set = model->placed.sets.find(hd::text(&id));
					    set != model->placed.sets.end())
						box = unite(box, set->second);
				model->tourBoxes.push_back(box);
			}
		std::stable_sort(model->tourBoxes.begin(), model->tourBoxes.end(),
				 [](const Box &a, const Box &b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
		for (const auto &[key, box] : model->placed.headers) {
			std::string name;
			for (const json &columns : sides)
				for (const json &column : columns)
					if (hd::text(hd::get(column, "key")) == key)
						name = hd::text(hd::get(column, "name"));
			model->content[keyOf(kRound, key)] = hashOf(name) ^ themeHash;
			model->content[keyOf(kBar, key)] = themeHash ^ focus.color;
		}
		for (const auto &[id, box] : focus.pins) {
			model->content[keyOf(kPin, id)] = model->content[keyOf(kRound, id.substr(id.find(':') + 1))];
			model->content[keyOf(kBar, id)] = themeHash ^ focus.color;
		}
		const json &byes = model->scene.bracket.contains("byes") ? model->scene.bracket["byes"] : json();
		for (const auto &[key, box] : model->placed.byes)
			model->content[keyOf(kByes, key)] =
				hashOf(byes.is_object() && byes.contains(key) ? byes[key].dump() : "") ^ themeHash;
		if (model->placed.standings)
			model->content[keyOf(kStandings, "")] =
				hashOf(hd::get(model->scene.bracket, "standings")
					       ? model->scene.bracket["standings"].dump()
					       : "") ^
				hashOf(players.dump()) ^ themeHash;
		// Lines out of decided sets, out of pending ones, and a player's run in the focus color
		for (size_t i = 0; i < model->placed.lines.size(); i++) {
			const Line &line = model->placed.lines[i];
			const json &from = sets.is_object() && sets.contains(line.from) ? sets[line.from] : json();
			bool decided = hd::truthy(hd::get(from, "completed")) ||
				       (from.contains("winner") && from["winner"].is_number());
			uint32_t color = focus.mode == "player" && focus.lineFocused(line) ? focus.color
					 : decided                                         ? theme.style.decided
											   : theme.style.pending;
			bool dashed = !decided && theme.style.dashPending;
			model->lineLooks.push_back({color, dashed});
			model->content[keyOf(kLine, std::to_string(i))] = themeHash ^ color ^
									  static_cast<size_t>(dashed);
			model->content[keyOf(kGlowLine, std::to_string(i))] = themeHash ^ focus.color;
		}

		// What the unset colors show
		std::map<std::string, uint32_t> &colors = model->colors;
		for (auto [key, field] : kColors)
			colors["color_" + std::string(key)] = theme.*field;
		colors["color_score"] = theme.score.color;
		colors["color_line_decided"] = colors["color_line_pending"] = theme.lines;
		colors["color_standings_top"] = theme.winner;
		colors["color_title_accent"] = theme.focus;
		for (const char *key : {"arrow", "round", "caption"}) {
			colors["color_" + std::string(key) + "_background"] = theme.background;
			colors["color_" + std::string(key) + "_text"] = theme.text;
		}
		colors["color_title_text"] = theme.text;
		for (const char *mode : kGlowModes)
			colors["color_glow_" + std::string(mode)] = theme.glowColor(mode);

		return model;
	}

	/** A picture, with its mask when its colors come from sources: painted with them black, then primaries */
	static Sprite paintJob(const Job &job)
	{
		const Model &m = *job.model;
		if (!m.dark)
			return paintFrom(m, job);
		Sprite sprite = paintFrom(*m.dark, job), keyed = paintFrom(*m.keyed, job);
		if (keyed.image != sprite.image)
			sprite.mask = keyed.image;
		sprite.incomplete |= keyed.incomplete;
		return sprite;
	}

	static Sprite paintFrom(const Model &m, const Job &job)
	{
		const Theme &theme = m.scene.theme;
		switch (job.kind) {
		case kSet:
			return paintSet(m.scene, job.id, job.box, job.scale);
		case kRound:
			return paintHeader(m.scene, job.id, job.box, job.scale);
		case kPin:
			return paintHeader(m.scene, job.id.substr(job.id.find(':') + 1), job.box, job.scale);
		case kByes:
			return paintByes(m.scene, job.id, job.box, job.scale);
		case kStandings:
			return paintStandings(m.scene, *m.placed.standings, job.scale);
		case kLine:
			return paintLine(m.placed.lines[job.line], theme, job.scale, 0, m.lineLooks[job.line].first,
					 m.lineLooks[job.line].second);
		case kGlowLine:
			return paintLine(m.placed.lines[job.line], theme, job.scale, m.focus.color);
		case kRing:
			break;
		case kBar:
			return paintBar(job.box, theme, m.focus.color, job.scale);
		case kTitle:
			return paintTitle(m.title, theme, m.width / m.titleScale, job.scale, m.titleStyle);
		case kLabel:
			return paintLabel(m.focus.label, theme, m.focus.color, job.scale, m.captionStyle);
		}
		return {};
	}

	// -----------------------------------------------------------------
	// OBS's graphics thread: the camera, the fades, and the pictures to ask for

	void tick()
	{
		double t = now();
		std::shared_ptr<const Model> model;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			model.swap(pending_);
		}
		if (model)
			apply(model, t);
		if (!model_)
			return;
		// The background's source, then the colors': found once they exist (a collection loads them later),
		// let go when removed
		for (size_t i = 0; i < std::size(live_); i++) {
			Live &live = live_[i];
			std::string name = i == 0                      ? model_->fill
					   : i <= model_->fills.size() ? model_->fills[i - 1]
								       : "";
			if (live.source &&
			    (obs_source_removed(live.source) || name != obs_source_get_name(live.source)))
				setFill(live, nullptr);
			obs_source_t *source = !live.source && !name.empty() ? obs_get_source_by_name(name.c_str())
									     : nullptr;
			if (source && source != self_)
				setFill(live, source);
			obs_source_release(source);
		}
		if (int what = replay_.exchange(0); what && shown_) {
			if (what == 2)
				reshowAt_ = t + hide(t);
			else
				introPending_ = true;
		}
		if (reshowAt_ > 0 && t >= reshowAt_) {
			reshowAt_ = 0;
			if (model_->visible)
				show();
		}
		// Before asking for more, so what was painted counts
		obs_enter_graphics();
		upload(t);
		if (model_->image && model_->image->loaded && !model_->image->texture)
			gs_image_file_ex_init_texture(model_->image.get());
		for (auto &[key, e] : elements_)
			if (e.old.tex && t - e.fadeStart >= time(kContentFade) && (e.kind != kLabel || t >= labelSwap_))
				e.old.release();
		obs_leave_graphics();
		// The sets come in once they're painted (or after a second)
		if (introPending_ &&
		    (t - builtAt_ > 1 || std::all_of(elements_.begin(), elements_.end(), [](const auto &e) {
			     return e.second.tex.tex || e.second.kind >= kTitle || e.second.kind == kRing;
		     })))
			startIntro(t);
		// Nothing in focus: the next round, every so often
		const Model &m = *model_;
		if (m.idle == "tour" && !m.focus.active && !m.tourBoxes.empty() && t >= tourAt_ && hasView_) {
			aim(m.tourBoxes[tour_++ % m.tourBoxes.size()], false, t, true);
			tourAt_ = t + m.tourInterval;
		}
		request(t);
		if (orderDirty_) {
			order_.clear();
			for (auto &[key, e] : elements_)
				order_.push_back(&e);
			std::stable_sort(order_.begin(), order_.end(),
					 [](const Element *a, const Element *b) { return a->kind < b->kind; });
			orderDirty_ = false;
		}
		frame_ = t;
		worldDrawn_ = false;
	}

	double speed() const { return model_ ? model_->scene.theme.speed : 1; }
	double time(double seconds) const { return speed() > 0 ? seconds / speed() : 0; }

	double viewportHeight() const { return std::max(1.0, model_->height - model_->titleRoom()); }

	bool drifting(double t) const
	{
		return model_->idle == "drift" && !model_->focus.active && (!moving_ || t >= moveStart_ + moveTime_);
	}

	/** Where the camera is; drifting, swaying around it unless asked for where it rests */
	View viewNow(double t, bool drift = true) const
	{
		// Nothing in focus, drifting: a slow sway around the view, never still
		if (drift && drifting(t)) {
			View v = view_;
			const double pi = 3.14159265358979;
			v.scale *= 1.02 + 0.02 * std::sin(t * 2 * pi / 17);
			v.cx += std::sin(t * 2 * pi / 23) * 0.03 * model_->width / v.scale;
			v.cy += std::sin(t * 2 * pi / 29) * 0.03 * viewportHeight() / v.scale;
			return v;
		}
		if (!moving_ || t >= moveStart_ + moveTime_)
			return view_;
		double k = std::max(0.0, (t - moveStart_) / moveTime_);
		const std::string &e = model_->easing;
		k = moveEaseOut_ || e == "out" ? easeOut(k)
		    : e == "sine"              ? easeSine(k)
		    : e == "linear"            ? k
					       : easeInOut(k);
		return between(moveFrom_, view_, k);
	}

	/** The view at rest, on whole pixels so the pictures are sharp */
	static View snapped(View v)
	{
		v.ax += std::round(v.left()) - v.left();
		v.ay += std::round(v.top()) - v.top();
		return v;
	}

	Element &add(Kind kind, const std::string &id, const Box &box, int line = -1)
	{
		Element &e = elements_[keyOf(kind, id)];
		e.kind = kind;
		e.id = id;
		e.box = box;
		e.line = line;
		orderDirty_ = true;
		return e;
	}

	void clearElements()
	{
		obs_enter_graphics();
		for (auto &[key, e] : elements_) {
			e.tex.release();
			e.old.release();
		}
		obs_leave_graphics();
		elements_.clear();
		orderDirty_ = true;
		std::lock_guard<std::mutex> lock(mutex_);
		jobs_.clear();
	}

	void apply(const std::shared_ptr<const Model> &model, double t)
	{
		bool rebuild = !model_ || model->signature != model_->signature;
		bool resized = model_ && (model->width != model_->width || model->height != model_->height ||
					  model->titleRoom() != model_->titleRoom() ||
					  model->caption.row != model_->caption.row ||
					  model->caption.column != model_->caption.column);
		bool refocus = rebuild || resized || model->focusKey != model_->focusKey;
		bool animate = model_ && !rebuild && !resized;
		// The sets whose score changed flash, if asked to
		if (model_ && !rebuild && model->scoreFlash)
			for (const auto &[id, score] : model->scores)
				if (auto old = model_->scores.find(id);
				    old != model_->scores.end() && old->second != score)
					if (auto e = elements_.find(keyOf(kSet, id)); e != elements_.end())
						e->second.flashAt = t;
		// Shown or hidden by Display Controls: the intro, or the outro then gone
		if (!model_ ? !model->visible : model->visible != model_->visible) {
			model_ = model;
			if (!model->visible)
				hide(t, animate);
			else
				show();
		}
		model_ = model;
		if (rebuild) {
			clearElements();
			const Placement &p = model->placed;
			for (size_t i = 0; i < p.lines.size(); i++)
				add(kLine, std::to_string(i), grow(p.lines[i].bounds(), 12), static_cast<int>(i));
			for (const auto &[key, box] : p.headers)
				add(kRound, key, box);
			for (const auto &[key, box] : p.byes)
				add(kByes, key, {box.x, box.y, box.w, 30});
			if (p.standings)
				add(kStandings, "",
				    {p.standings->x, p.standings->y, p.standings->w, model->world.h - p.standings->y});
			for (const auto &[id, box] : p.sets)
				add(kSet, id, box);
			introPending_ = true;
			builtAt_ = t;
		}
		add(kTitle, "", {0, 0, model->width / model->titleScale, kTitleHeight});
		add(kLabel, "", {});
		for (auto &[key, e] : elements_) {
			auto it = model->content.find(key);
			e.content = it == model->content.end() ? 0 : it->second;
		}
		if (refocus)
			applyFocus(t, animate);
	}

	static Box grow(const Box &b, double by) { return {b.x - by, b.y - by, b.w + by * 2, b.h + by * 2}; }

	void applyFocus(double t, bool animate)
	{
		const Model &m = *model_;
		const Focus &f = m.focus;
		const Theme &theme = m.scene.theme;
		double fade = animate ? time(kFadeTime) : 0;

		// Out of focus, dimmed while sets are in focus
		std::set<std::string> outlined;
		for (auto &[key, e] : elements_) {
			bool focused = false;
			if (e.kind == kSet)
				focused = f.sets.count(e.id);
			else if (e.kind == kLine)
				focused = f.lineFocused(m.placed.lines[e.line]);
			else if (e.kind == kRound)
				focused = f.rounds.count(e.id);
			else if (e.kind != kByes && e.kind != kStandings)
				continue;
			e.opacity.go(!f.active || focused ? 1 : theme.focusDim, t, fade);
			if (focused && f.glow && (f.active || e.kind == kRound))
				outlined.insert(keyOf(e.kind == kSet    ? kRing
						      : e.kind == kLine ? kGlowLine
									: kBar,
						      e.id));
		}
		// The pinned round names, and their outlines when they have them
		for (const auto &[id, box] : f.pins) {
			outlined.insert(keyOf(kPin, id));
			if (f.glow)
				outlined.insert(keyOf(kBar, id));
		}
		// The outlines: coming and going together
		for (auto &[key, e] : elements_) {
			if ((e.kind == kRing || e.kind == kGlowLine || e.kind == kBar || e.kind == kPin) &&
			    !outlined.count(key)) {
				e.opacity.go(0, t, fade);
				e.gone = true;
			}
		}
		for (const std::string &key : outlined) {
			bool exists = elements_.count(key) > 0;
			Kind kind = static_cast<Kind>(std::stoi(key));
			std::string id = key.substr(key.find(':') + 1);
			Element &e = exists ? elements_[key]
					    : add(kind, id,
						  kind == kGlowLine  ? grow(m.placed.lines[std::stoi(id)].bounds(), 8)
						  : kind == kRing    ? grow(m.placed.sets.at(id), 36)
						  : f.pins.count(id) ? f.pins.at(id)
								     : m.placed.headers.at(id),
						  kind == kGlowLine ? std::stoi(id) : -1);
			if (!exists) {
				e.opacity = Anim{0, 0, t, 0};
				e.content = m.content.count(key) ? m.content.at(key) : 0;
			}
			e.gone = false;
			e.opacity.go(1, t, fade);
		}

		// The caption: faded out, filled in, faded in as the camera gets there
		std::string label = f.active ? f.label : "";
		bool shown = !label.empty() && theme.focusLabel;
		if (label != shownLabel_ || shown != labelShown_) {
			double out = animate && labelShown_ ? time(0.25) : 0;
			labelOut_ = Anim{labelAlpha(t), 0, t, out};
			labelIn_ = Anim{0, shown ? 1.0 : 0.0,
					t + std::max(out, animate ? time(theme.focusTime * 0.6) : 0),
					animate ? time(0.4) : 0};
			labelSwap_ = t + out;
			shownLabel_ = label;
			labelShown_ = shown;
		}

		vignette_.go(f.active ? m.vignette : 0, t, animate ? time(theme.focusTime) : 0);
		tourAt_ = t + m.tourInterval;
		tour_ = 0;
		aim(f.box, shown, t, animate);
	}

	/** The camera to a box, from wherever it is (even halfway through a move), the caption's room kept */
	void aim(const Box &target, bool shown, double t, bool animate)
	{
		const Model &m = *model_;
		const Theme &theme = m.scene.theme;
		// The camera: from wherever it is, even halfway through a move
		double vw = m.width, vh = viewportHeight();
		auto fit = [&](const Room &room) {
			View v = fitView(target, vw, vh, room, m.maxZoom, m.padding);
			v.scale = std::max(v.scale, std::min(m.minZoom, m.maxZoom));
			return v;
		};
		Room room = shown ? captionRoom(m.caption, m.captionWidth, m.captionMargin + m.captionInset(),
						m.captionHeight)
				  : Room{};
		View to = fit(room);
		// A floating title's corner kept clear, if asked to: what's in focus
		// goes under (or over) it, or beside it, whichever is bigger
		double k = m.titleScale, th = m.titleHeight();
		Box title{m.titleBox.x * k, m.titleBottom ? vh - th : 0, m.titleBox.w * k, th};
		Box onScreen{to.ax + (target.x - to.cx) * to.scale, to.ay + (target.y - to.cy) * to.scale,
			     target.w * to.scale, target.h * to.scale};
		if (m.titleClear && overlaps(title, onScreen)) {
			Room below = room, beside = room;
			double &side = m.titleBottom ? below.bottom : below.top;
			side = std::max(side, th);
			to = fit(below);
			if (m.titleStyle.align != 1) {
				double &edge = m.titleStyle.align == 0 ? beside.left : beside.right;
				edge = std::max(edge, m.titleStyle.align == 0 ? title.x + title.w : vw - title.x);
				View v = fit(beside);
				to = v.scale > to.scale ? v : to;
			}
		}
		double duration = time(theme.focusTime);
		if (!animate || !hasView_ || duration < 0.02) {
			view_ = snapped(to);
			moving_ = false;
		} else {
			View from = viewNow(t);
			moveEaseOut_ = moving_ && t < moveStart_ + moveTime_;
			moveFrom_ = from;
			view_ = snapped(to);
			moveStart_ = t;
			moveTime_ = duration;
			moving_ = true;
		}
		hasView_ = true;
		baseScale_ = fitView(m.world, vw, vh, {}, m.maxZoom, m.padding).scale;
	}

	double labelAlpha(double t) const { return t < labelSwap_ ? labelOut_.at(t) : labelIn_.at(t); }

	/** Sizes the pictures are painted at while moving: steps of √2 */
	static double step(double scale) { return std::pow(2.0, std::ceil(std::log2(scale) * 2 - 1e-9) / 2); }

	/**
	 * Asks the source's thread for the pictures missing for where the camera
	 * is and is going, most needed first: at rest, the middle of the screen
	 * first; moving, what stays on screen longest (where the camera is going).
	 */
	void request(double t)
	{
		const Model &m = *model_;
		double vw = m.width, vh = viewportHeight();
		// Drifting, the pictures are painted once, as big as the sway gets: not again every frame
		View v = viewNow(t, false);
		double rest = drifting(t) ? v.scale * 1.04 : v.scale;
		bool moving = moving_ && t < moveStart_ + moveTime_;
		moving_ = moving;
		// Where the camera will be, every 80 ms to the end of its move
		std::vector<std::pair<Box, double>> ahead;
		for (double s = t; moving && s < moveStart_ + moveTime_ + 0.1 && ahead.size() < 40; s += 0.08) {
			View f = viewNow(s);
			ahead.push_back({f.shows(vw, vh), f.scale});
		}
		Box shown = v.shows(vw, vh);
		uint64_t assets = Assets::instance() ? Assets::instance()->version() : 0;
		double base = step(baseScale_);

		std::vector<std::pair<double, Job>> wants;
		for (auto it = elements_.begin(); it != elements_.end();) {
			Element &e = it->second;
			if (e.gone && e.opacity.at(t) <= 0) {
				obs_enter_graphics();
				e.tex.release();
				e.old.release();
				obs_leave_graphics();
				it = elements_.erase(it);
				orderDirty_ = true;
				continue;
			}
			// Drawn by the shader
			if (e.kind == kRing) {
				++it;
				continue;
			}
			bool page = e.kind == kTitle || e.kind == kLabel;
			bool visible = page || overlaps(e.box, shown);
			double scale = 0, priority = 0;
			if (page) {
				bool hidden = (e.kind == kTitle && !m.showTitle) ||
					      (e.kind == kLabel && shownLabel_.empty());
				scale = hidden ? 0 : e.kind == kTitle ? m.titleScale : 1;
				priority = 1e6;
			} else if (visible && !moving) {
				// At rest: as sharp as can be
				scale = rest;
				priority = 1000 - std::hypot((e.box.x + e.box.w / 2 - shown.x - shown.w / 2) / shown.w,
							     (e.box.y + e.box.h / 2 - shown.y - shown.h / 2) / shown.h);
			} else if (moving) {
				// As big as it gets in the next half second on screen (at most
				// twice as big as now), unless what it has is close enough
				int first = -1, last = -1;
				double most = 0;
				for (size_t i = 0; i < ahead.size(); i++) {
					if (!overlaps(e.box, ahead[i].first))
						continue;
					first = first < 0 ? static_cast<int>(i) : first;
					last = static_cast<int>(i);
					if (i * 0.08 < 0.5 || most == 0)
						most = std::max(most, std::min(ahead[i].second, v.scale * 2));
				}
				// Not worth painting bigger when it's leaving the screen
				bool leaving = visible && e.tex.tex && last + 1 < static_cast<int>(ahead.size()) &&
					       last * 0.08 < 0.2;
				if (most > 0 && !leaving) {
					bool close = e.tex.tex && e.tex.scale >= most * 0.75 && e.tex.scale <= most * 3;
					scale = close ? e.tex.scale : step(most);
					priority = 500 + last * 10 - first;
				}
			}
			// Painted while images were loading: again when they're in, at most twice a second
			bool stale = e.tex.content != e.content ||
				     (e.tex.incomplete && e.tex.assets != assets && t - e.tex.painted >= 0.5);
			// Off screen, a small one: there at once when the camera gets there
			if (scale == 0 && !e.gone && (!e.tex.tex || (!visible && e.tex.scale > base * 2.5) || stale))
				scale = base;
			scale = std::min(scale, m.maxTexture / std::max({e.box.w, e.box.h, 1.0}));
			if (scale > 0 && (!e.tex.tex || e.tex.scale != scale || stale))
				wants.push_back(
					{priority,
					 {model_, it->first, e.kind, e.id, e.line, e.box, scale, e.content, assets}});
			++it;
		}
		std::stable_sort(wants.begin(), wants.end(),
				 [](const auto &a, const auto &b) { return a.first > b.first; });
		std::lock_guard<std::mutex> lock(mutex_);
		// Not one being painted, or painted and not taken yet
		auto done = [this](const Job &job) {
			auto same = [&job](const std::string &key, double scale, size_t content, uint64_t version) {
				return key == job.key && scale == job.scale && content == job.content &&
				       version == job.assets;
			};
			return std::any_of(busy_.begin(), busy_.end(),
					   [&same](const Job &b) {
						   return same(b.key, b.scale, b.content, b.assets);
					   }) ||
			       std::any_of(results_.begin(), results_.end(), [&same](const Result &r) {
				       return same(r.key, r.scale, r.content, r.assets);
			       });
		};
		jobs_.clear();
		for (auto &[priority, job] : wants)
			if (!done(job))
				jobs_.push_back(std::move(job));
		if (!jobs_.empty())
			wake_.notify_all();
	}

	// -----------------------------------------------------------------
	// Drawing

	void upload(double t)
	{
		// A few MB a frame: a burst of pictures doesn't hold a frame up
		std::vector<Result> results;
		{
			std::lock_guard<std::mutex> lock(mutex_);
			size_t n = 0, bytes = 0;
			while (n < results_.size() && (n == 0 || bytes < kUploadBytes))
				bytes += static_cast<size_t>(results_[n++].sprite.image.sizeInBytes());
			results.assign(std::make_move_iterator(results_.begin()),
				       std::make_move_iterator(results_.begin() + static_cast<long>(n)));
			results_.erase(results_.begin(), results_.begin() + static_cast<long>(n));
		}
		for (Result &r : results) {
			auto it = elements_.find(r.key);
			if (it == elements_.end())
				continue;
			Element &e = it->second;
			if (r.content != e.content || r.sprite.image.isNull())
				continue;
			const QImage &image = r.sprite.image;
			const uint8_t *data = image.constBits();
			gs_texture_t *tex = gs_texture_create(static_cast<uint32_t>(image.width()),
							      static_cast<uint32_t>(image.height()), GS_BGRA, 1, &data,
							      0);
			if (!tex)
				continue;
			if (e.tex.tex && e.tex.content != r.content) {
				// The new content fades in over the old (a new caption goes in
				// once the old one has faded out)
				e.old.release();
				e.old = e.tex;
				e.fadeStart = t;
			} else {
				e.tex.release();
			}
			e.tex = {tex, r.sprite.at, r.scale, r.content, r.sprite.incomplete, r.assets, t};
			if (const QImage &mask = r.sprite.mask; !mask.isNull()) {
				data = mask.constBits();
				e.tex.mask = gs_texture_create(static_cast<uint32_t>(mask.width()),
							       static_cast<uint32_t>(mask.height()), GS_BGRA, 1, &data,
							       0);
			}
		}
	}

	/** Hidden, as a layout is: its intro backwards, then a fade; how long it takes */
	double hide(double t, bool animate = true)
	{
		shown_ = false;
		reshowAt_ = 0;
		bool played = model_->intro && speed() > 0;
		double out = animate ? startIntro(t, true) : 0;
		page_ = Anim{1, 0, t + out, animate ? time(played ? 0.15 : 0.3) : 0};
		return out + page_.duration;
	}

	/** Shown again, with the intro once the sets are painted */
	void show()
	{
		shown_ = true;
		reshowAt_ = 0;
		page_ = Anim{};
		introPending_ = true;
	}

	/** The intro, or the outro (it backwards); how long it takes */
	double startIntro(double t, bool outro = false)
	{
		introPending_ = false;
		outro_ = outro;
		if (speed() <= 0 || !model_->intro) {
			for (auto &[key, e] : elements_)
				e.introAt = -1;
			titleIntroAt_ = -1;
			return 0;
		}
		std::vector<Element *> sets;
		for (auto &[key, e] : elements_) {
			if (e.kind == kSet)
				sets.push_back(&e);
			else if (e.kind == kLine || e.kind == kRound)
				e.introAt = t + time(outro ? 0 : 0.3);
		}
		// Round by round, top to bottom, or from what's in focus out
		const Model &m = *model_;
		double fx = m.focus.box.x + m.focus.box.w / 2, fy = m.focus.box.y + m.focus.box.h / 2;
		auto order = [&](const Element *e) {
			double x = e->box.x + e->box.w / 2, y = e->box.y + e->box.h / 2;
			return m.introOrder == "rows"    ? e->box.y * 1e4 + e->box.x
			       : m.introOrder == "focus" ? std::hypot(x - fx, y - fy)
							 : e->box.x * 1e4 + e->box.y;
		};
		std::stable_sort(sets.begin(), sets.end(), [&](Element *a, Element *b) { return order(a) < order(b); });
		titleIntroAt_ = t;
		double stagger = sets.empty() ? 0 : std::min(0.015, kStaggerTime / sets.size());
		for (size_t i = 0; i < sets.size(); i++)
			sets[i]->introAt = t + time(stagger * (outro ? sets.size() - 1 - i : i));
		return time(std::max(stagger * sets.size() + kSetIn, 0.6));
	}

	/** A picture, faded, and grayed when out of focus */
	void drawTexture(const Texture &tex, double x, double y, double scale, double alpha, double gray = 0)
	{
		if (!tex.tex || alpha <= 0.002)
			return;
		struct vec4 color;
		vec4_set(&color, static_cast<float>(alpha), static_cast<float>(alpha), static_cast<float>(alpha),
			 static_cast<float>(alpha));
		// The plain picture's path unless it's grayed
		gs_effect_set_float(modeParam_, gray > 0 ? 4.0f : 0.0f);
		if (gray > 0)
			gs_effect_set_float(grayParam_, static_cast<float>(gray));
		gs_effect_set_texture(imageParam_, tex.tex);
		gs_effect_set_texture(maskParam_, tex.mask ? tex.mask : tex.tex);
		setFillOn({x + tex.at.x * scale, y + tex.at.y * scale, tex.at.w * scale, tex.at.h * scale}, 3,
			  tex.mask);
		gs_effect_set_vec4(colorParam_, &color);
		gs_matrix_push();
		gs_matrix_translate3f(static_cast<float>(x + tex.at.x * scale),
				      static_cast<float>(y + tex.at.y * scale), 0);
		gs_matrix_scale3f(static_cast<float>(tex.at.w * scale / gs_texture_get_width(tex.tex)),
				  static_cast<float>(tex.at.h * scale / gs_texture_get_height(tex.tex)), 1);
		gs_draw_sprite(tex.tex, 0, 0, 0);
		gs_matrix_pop();
	}

	/**
	 * The source standing for a color (3: none): the color is black in one of the models the pictures are
	 * painted from, a primary in the other
	 */
	template<typename Color> int fillOf(Color color) const
	{
		const Model &m = *model_;
		if (!m.keyed || (color(*m.dark) & 0xffffff))
			return 3;
		uint32_t key = color(*m.keyed) & 0xffffff;
		return key == 0xff0000 ? 0 : key == 0xff00 ? 1 : key == 0xff ? 2 : 3;
	}

	/** What a quad (in the pixels of what's drawn on) shows of the sources: a shape's, or a picture's mask's */
	void setFillOn(const Box &quad, int source, bool masked)
	{
		const Model &m = *model_;
		struct vec4 fill, rect;
		vec4_set(&fill, source == 0, source == 1, source == 2, masked);
		if (m.fillPiece)
			vec4_set(&rect, 0, 0, 1, 1);
		else
			vec4_set(&rect, static_cast<float>(quad.x / m.width),
				 static_cast<float>((quad.y + fillTop_) / m.height),
				 static_cast<float>(quad.w / m.width), static_cast<float>(quad.h / m.height));
		gs_effect_set_vec4(fillParam_, &fill);
		gs_effect_set_vec4(fillRectParam_, &rect);
	}

	/** A focus ring (mode 1) or a card's shadow (2) around a box, on the quad around it, in a color or a source's */
	void drawShape(float mode, const Box &box, const Box &quad, double x, double y, double scale, uint32_t argb,
		       double alpha, int source = 3)
	{
		if (alpha <= 0.002)
			return;
		setFillOn({x + quad.x * scale, y + quad.y * scale, quad.w * scale, quad.h * scale}, source, false);
		float a = static_cast<float>(alpha * (argb >> 24) / 255);
		struct vec4 color, shape;
		struct vec2 size;
		vec4_set(&color, a * ((argb >> 16) & 0xff) / 255, a * ((argb >> 8) & 0xff) / 255,
			 a * (argb & 0xff) / 255, a);
		vec4_set(&shape, static_cast<float>(box.x - quad.x + box.w / 2),
			 static_cast<float>(box.y - quad.y + box.h / 2), static_cast<float>(box.w / 2),
			 static_cast<float>(box.h / 2));
		vec2_set(&size, static_cast<float>(quad.w), static_cast<float>(quad.h));
		gs_effect_set_float(modeParam_, mode);
		gs_effect_set_vec4(colorParam_, &color);
		gs_effect_set_vec4(shapeParam_, &shape);
		gs_effect_set_vec2(sizeParam_, &size);
		gs_effect_set_float(radiusParam_, static_cast<float>(model_->scene.theme.radius / 2));
		gs_effect_set_float(pxParam_, static_cast<float>(1 / scale));
		gs_matrix_push();
		gs_matrix_translate3f(static_cast<float>(x + quad.x * scale), static_cast<float>(y + quad.y * scale),
				      0);
		gs_matrix_scale3f(static_cast<float>(quad.w * scale), static_cast<float>(quad.h * scale), 1);
		gs_draw_sprite(nullptr, 0, 1, 1);
		gs_matrix_pop();
	}

	/** The background picture: fill (its middle, cropped), fit (all of it, in the middle), stretch or tile */
	static void drawPicture(gs_texture_t *tex, const std::string &fit, double w, double h)
	{
		gs_effect_t *effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
		gs_effect_set_texture(gs_effect_get_param_by_name(effect, "image"), tex);
		double iw = gs_texture_get_width(tex), ih = gs_texture_get_height(tex);
		double scale = fit == "fill" ? std::max(w / iw, h / ih) : std::min(w / iw, h / ih);
		while (gs_effect_loop(effect, "Draw")) {
			gs_matrix_push();
			if (fit == "tile") {
				for (double y = 0; y < h; y += ih)
					for (double x = 0; x < w; x += iw) {
						gs_matrix_push();
						gs_matrix_translate3f(static_cast<float>(x), static_cast<float>(y), 0);
						gs_draw_sprite_subregion(tex, 0, 0, 0,
									 static_cast<uint32_t>(std::min(iw, w - x)),
									 static_cast<uint32_t>(std::min(ih, h - y)));
						gs_matrix_pop();
					}
			} else if (fit == "stretch") {
				gs_draw_sprite(tex, 0, static_cast<uint32_t>(w), static_cast<uint32_t>(h));
			} else if (fit == "fill") {
				double cw = w / scale, ch = h / scale;
				gs_matrix_scale3f(static_cast<float>(scale), static_cast<float>(scale), 1);
				gs_draw_sprite_subregion(tex, 0, static_cast<uint32_t>((iw - cw) / 2),
							 static_cast<uint32_t>((ih - ch) / 2),
							 static_cast<uint32_t>(cw), static_cast<uint32_t>(ch));
			} else {
				gs_matrix_translate3f(static_cast<float>((w - iw * scale) / 2),
						      static_cast<float>((h - ih * scale) / 2), 0);
				gs_draw_sprite(tex, 0, static_cast<uint32_t>(iw * scale),
					       static_cast<uint32_t>(ih * scale));
			}
			gs_matrix_pop();
		}
	}

	void drawElement(const Element &e, double x, double y, double scale, double alpha, double t, double gray = 0)
	{
		double fade = e.old.tex ? std::min(1.0, (t - e.fadeStart) / std::max(0.001, time(kContentFade))) : 1;
		if (e.old.tex && fade < 1)
			drawTexture(e.old, x, y, scale, alpha, gray);
		drawTexture(e.tex, x, y, scale, alpha * easeSine(fade), gray);
	}

	/** How far out of focus a piece is, 0 to 1: grayed or blurred as much */
	double outOfFocus(const Element &e, double t) const
	{
		bool dims = e.kind == kSet || e.kind == kLine || e.kind == kRound || e.kind == kByes ||
			    e.kind == kStandings;
		double dim = model_->scene.theme.focusDim;
		return dims && dim < 1 ? std::clamp((1 - e.opacity.at(t)) / (1 - dim), 0.0, 1.0) : 0;
	}

	/**
	 * The pieces through the viewport: only those blurred out of focus (1), or all of them (0), those
	 * blurred out of focus faded as much again (as the blur comes in, they go)
	 */
	void drawPieces(int which, double t, const View &v, const Box &shown, double blurredAlpha = 1)
	{
		const Model &m = *model_;
		bool blur = m.outOfFocus == "blur";
		for (const Element *e : order_) {
			if (introPending_ || e->kind == kTitle || e->kind == kLabel ||
			    !overlaps(e->tex.tex ? e->tex.at : e->box, shown))
				continue;
			double out = outOfFocus(*e, t);
			bool blurred = blur && out > 0.001;
			if ((which == 1 && !blurred) || (which == 0 && blurred && blurredAlpha <= 0.002))
				continue;
			double alpha = e->opacity.at(t) * (which == 0 && blurred ? blurredAlpha : 1), dx = 0, dy = 0;
			if (e->introAt >= 0) {
				double k = std::clamp((t - e->introAt) / time(e->kind == kSet ? kSetIn : kFadeTime),
						      0.0, 1.0);
				k = outro_ ? 1 - k : k;
				double eased = 1 - (1 - k) * (1 - k);
				alpha *= eased;
				if (e->kind == kSet) {
					const std::string &from = m.introStyle;
					(from == "up" || from == "down" ? dy : dx) += (from == "right" || from == "up"
											       ? 40
										       : from == "fade" ? 0
													: -40) *
										      (1 - eased);
				}
			}
			double x = v.left() + dx * v.scale, y = v.top() + dy * v.scale;
			// The outlines pulse, if asked to
			if (m.pulse > 0 && (e->kind == kRing || e->kind == kGlowLine))
				alpha *= 0.6 + 0.4 * (0.5 + 0.5 * std::cos(t * 2 * 3.14159265358979 / m.pulse));
			if (e->kind == kRing) {
				drawShape(1, m.placed.sets.at(e->id), e->box, x, y, v.scale, m.focus.color, alpha,
					  fillOf([](const Model &of) { return of.focus.color; }));
				continue;
			}
			// The cards' shadows, under them once they're painted
			bool card = e->kind == kSet ||
				    ((e->kind == kRound || e->kind == kPin) && m.scene.theme.roundNames);
			if (card && e->tex.tex)
				drawShape(2, e->box, grow(e->box, 8), x, y, v.scale, 0xff000000,
					  alpha * m.scene.theme.shadow);
			drawElement(*e, x, y, v.scale, alpha, t, m.outOfFocus == "desaturate" ? out : 0);
			// A score changed: the set flashes
			if (e->kind == kSet && e->flashAt >= 0 && t - e->flashAt < time(0.9))
				drawShape(1, e->box, grow(e->box, 36), x, y, v.scale, m.scene.theme.winner,
					  1 - (t - e->flashAt) / time(0.9),
					  fillOf([](const Model &of) { return of.scene.theme.winner; }));
		}
	}

	/** One of the blur's passes, into a level as big as asked */
	gs_texture_t *kawasePass(gs_texrender_t *level, const char *technique, gs_texture_t *from, uint32_t w,
				 uint32_t h, uint32_t stepW, uint32_t stepH)
	{
		struct vec2 step;
		vec2_set(&step, 1.0f / static_cast<float>(stepW), 1.0f / static_cast<float>(stepH));
		gs_texrender_reset(level);
		if (!gs_texrender_begin(level, w, h))
			return from;
		gs_ortho(0, static_cast<float>(w), 0, static_cast<float>(h), -100, 100);
		gs_effect_set_texture(gs_effect_get_param_by_name(kawase_, "image"), from);
		gs_effect_set_vec2(gs_effect_get_param_by_name(kawase_, "texel_step"), &step);
		while (gs_effect_loop(kawase_, technique))
			gs_draw_sprite(from, 0, w, h);
		gs_texrender_end(level);
		return gs_texrender_get_texture(level);
	}

	void render()
	{
		// Drawn once per frame, however many views show the source
		if (!model_ || !effect_ || orderDirty_)
			return;
		double t = frame_, page = page_.at(t);
		// Hidden by Display Controls
		if (page <= 0.002)
			return;

		const Model &m = *model_;
		uint32_t vw = m.width, vh = static_cast<uint32_t>(viewportHeight());
		View v = viewNow(t);
		bool srgb = gs_framebuffer_srgb_enabled();
		gs_enable_framebuffer_srgb(false);
		gs_blend_state_push();
		gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
		gs_technique_t *tech = gs_effect_get_technique(effect_, "Draw");
		double top = m.titleBottom ? 0 : m.titleRoom();

		// The world, through the viewport: once per frame. Blurring what's out of focus, that's drawn
		// on a layer of its own at half size, blurred once, then the rest drawn sharp over it
		if (!worldDrawn_) {
			worldDrawn_ = true;
			Box shown = v.shows(vw, vh);
			struct vec4 clear;
			vec4_zero(&clear);
			double amount = 0;
			if (m.outOfFocus == "blur" && kawase_ && !introPending_)
				for (const Element *e : order_)
					amount = std::max(amount, outOfFocus(*e, t));
			// The sources, each on a picture of its own: the background's fitted and cropped as a picture
			// is, the colors' shown through the pictures' masks
			for (Live &live : live_) {
				uint32_t fw = live.source ? obs_source_get_width(live.source) : 0,
					 fh = live.source ? obs_source_get_height(live.source) : 0;
				gs_texrender_reset(live.render);
				if ((live.drawn = fw && fh && gs_texrender_begin(live.render, fw, fh))) {
					bool linear = gs_set_linear_srgb(false);
					gs_clear(GS_CLEAR_COLOR, &clear, 0, 0);
					gs_ortho(0, static_cast<float>(fw), 0, static_cast<float>(fh), -100, 100);
					obs_source_video_render(live.source);
					gs_texrender_end(live.render);
					gs_set_linear_srgb(linear);
				}
			}
			for (size_t i = 0; i < 3; i++)
				gs_effect_set_texture(fillParams_[i],
						      live_[i + 1].drawn ? gs_texrender_get_texture(live_[i + 1].render)
									 : blank_);
			// The world goes under the title
			fillTop_ = top;
			gs_texture_t *blurred = nullptr;
			uint32_t hw = std::max(1u, vw / 2), hh = std::max(1u, vh / 2);
			gs_texrender_reset(layer_);
			if (amount > 0.001 && gs_texrender_begin(layer_, hw, hh)) {
				gs_clear(GS_CLEAR_COLOR, &clear, 0, 0);
				gs_ortho(0, static_cast<float>(vw), 0, static_cast<float>(vh), -100, 100);
				gs_technique_begin(tech);
				gs_technique_begin_pass(tech, 0);
				drawPieces(1, t, v, shown);
				gs_technique_end_pass(tech);
				gs_technique_end(tech);
				gs_texrender_end(layer_);
				// Halved twice, doubled back once: each pass replaces what it draws
				gs_blend_state_push();
				gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);
				blurred = gs_texrender_get_texture(layer_);
				for (int i = 1; i <= kKawaseLevels; i++)
					blurred = kawasePass(levels_[i - 1], "Down", blurred, std::max(1u, hw >> i),
							     std::max(1u, hh >> i), std::max(1u, hw >> i),
							     std::max(1u, hh >> i));
				for (int i = kKawaseLevels - 1; i >= 1; i--)
					blurred = kawasePass(levels_[2 * kKawaseLevels - 1 - i], "Up", blurred,
							     std::max(1u, hw >> i), std::max(1u, hh >> i),
							     std::max(1u, hw >> (i + 1)), std::max(1u, hh >> (i + 1)));
				gs_blend_state_pop();
			}
			gs_texrender_reset(world_);
			if (gs_texrender_begin(world_, vw, vh)) {
				gs_clear(GS_CLEAR_COLOR, &clear, 0, 0);
				gs_ortho(0, static_cast<float>(vw), 0, static_cast<float>(vh), -100, 100);
				gs_technique_begin(tech);
				gs_technique_begin_pass(tech, 0);
				// The blur, stretched smoothly back to the viewport, coming in as the pieces go
				double k = easeSine(amount);
				if (blurred)
					drawTexture({blurred, {0, 0, static_cast<double>(vw), static_cast<double>(vh)}},
						    0, 0, 1, k);
				drawPieces(0, t, v, shown, blurred ? 1 - k : 1);
				gs_technique_end_pass(tech);
				gs_technique_end(tech);
				gs_texrender_end(world_);
			}
		}

		// The page: the background, the title, the world under or over it, the caption
		fillTop_ = 0;
		if (m.background >> 24) {
			gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
			float a = static_cast<float>(page * (m.background >> 24) / 255);
			struct vec4 bg;
			vec4_set(&bg, a * ((m.background >> 16) & 0xff) / 255, a * ((m.background >> 8) & 0xff) / 255,
				 a * (m.background & 0xff) / 255, a);
			gs_effect_set_vec4(gs_effect_get_param_by_name(solid, "color"), &bg);
			while (gs_effect_loop(solid, "Solid"))
				gs_draw_sprite(nullptr, 0, m.width, m.height);
		}
		if (gs_texture_t *image = live_[0].drawn ? gs_texrender_get_texture(live_[0].render)
					  : m.image      ? m.image->texture
							 : nullptr)
			drawPicture(image, m.imageFit, m.width, m.height);
		gs_technique_begin(tech);
		gs_technique_begin_pass(tech, 0);
		Texture world{gs_texrender_get_texture(world_),
			      {0, 0, static_cast<double>(vw), static_cast<double>(vh)}};
		drawTexture(world, 0, top, 1, page);
		// Dark edges, while something's in focus
		if (double a = vignette_.at(t); a > 0.002)
			drawShape(3, {0, 0, 1, 1}, {0, 0, static_cast<double>(m.width), static_cast<double>(m.height)},
				  0, 0, 1, 0xff000000, a * page);
		if (m.showTitle) {
			// Coming in with the intro: faded or slid in from its edge
			double p = std::clamp((t - titleIntroAt_) / std::max(0.001, time(0.6)), 0.0, 1.0);
			double k = m.titleMotion == "none" || titleIntroAt_ < 0 ? 1 : easeOut(outro_ ? 1 - p : p);
			double slide = m.titleMotion == "slide" ? (1 - k) * m.titleHeight() * (m.titleBottom ? 1 : -1)
								: 0;
			drawElement(elements_[keyOf(kTitle, "")], 0,
				    (m.titleBottom ? m.height - m.titleHeight() : 0) + slide, m.titleScale,
				    (m.titleMotion == "none" ? 1 : k) * page, t);
		}
		const Element &label = elements_[keyOf(kLabel, "")];
		const Texture &caption = t < labelSwap_ && label.old.tex ? label.old : label.tex;
		double inset = m.captionInset();
		auto [cx, cy] = captionAt(
			m.caption, {0, top + (m.titleBottom ? 0 : inset), static_cast<double>(m.width), vh - inset},
			caption.at.w, caption.at.h, m.captionMargin);
		// Sliding: from its edge as it fades in, back as it fades out
		double a = labelAlpha(t), off = m.captionMotion == "slide" ? (1 - a) * 40 : 0;
		if (m.caption.row == 1)
			cx += m.caption.column == 0 ? -off : off;
		else
			cy += m.caption.row == 0 ? -off : off;
		drawTexture(caption, cx, cy, 1, a * page);
		gs_technique_end_pass(tech);
		gs_technique_end(tech);

		gs_blend_state_pop();
		gs_enable_framebuffer_srgb(srgb);
	}

private:
	obs_source_t *self_;
	std::atomic<uint32_t> width_{1920}, height_{1080};
	std::vector<std::thread> threads_;

	// Shared with the source's thread
	std::mutex mutex_;
	std::condition_variable wake_;
	bool stopping_ = false;
	bool dirty_ = true;
	Options options_;
	std::deque<Job> jobs_;
	/** The jobs being painted */
	std::list<Job> busy_;
	std::vector<Result> results_;
	std::shared_ptr<const Model> pending_;
	std::map<std::string, uint32_t> themeColors_;
	std::atomic<int> replay_{0};

	// The source's thread's
	json lastInput_;
	bool warned_ = false;
	std::string imagePath_, logoPath_;
	std::shared_ptr<gs_image_file_ex_t> image_;
	QImage logoImage_;
	/** What was last in focus, on the bracket of a signature */
	std::optional<Box> held_;
	size_t heldSignature_ = 0;

	// The graphics thread's
	std::shared_ptr<const Model> model_;
	std::map<std::string, Element> elements_;
	std::vector<Element *> order_;
	bool orderDirty_ = true;
	bool introPending_ = false;
	/** Not hidden by Display Controls; the intro playing backwards; the page's opacity; shown again then */
	bool shown_ = true, outro_ = false;
	Anim page_;
	double reshowAt_ = 0;
	double builtAt_ = 0;
	gs_effect_t *effect_ = nullptr, *kawase_ = nullptr;
	/** What's out of focus at half size, before it's blurred; the blur's levels: ¼, ⅛, then ¼ again */
	gs_texrender_t *layer_ = nullptr, *levels_[2 * kKawaseLevels - 1] = {};
	gs_eparam_t *grayParam_ = nullptr;
	gs_eparam_t *imageParam_ = nullptr, *colorParam_ = nullptr, *modeParam_ = nullptr, *shapeParam_ = nullptr,
		    *sizeParam_ = nullptr, *radiusParam_ = nullptr, *pxParam_ = nullptr;
	double frame_ = 0;
	bool worldDrawn_ = false;
	gs_texrender_t *world_ = nullptr;
	/**
	 * The sources drawn here (the background's, then the colors'): changed on the graphics thread. What's
	 * drawn on is that far down the page; a picture for the colors whose source isn't drawn
	 */
	std::mutex fillMutex_;
	Live live_[4];
	double fillTop_ = 0;
	gs_texture_t *blank_ = nullptr;
	gs_eparam_t *maskParam_ = nullptr, *fillParam_ = nullptr, *fillRectParam_ = nullptr, *fillParams_[3] = {};
	View view_, moveFrom_;
	bool hasView_ = false, moving_ = false, moveEaseOut_ = false;
	double moveStart_ = 0, moveTime_ = 0, baseScale_ = 1;
	std::string shownLabel_;
	bool labelShown_ = false;
	Anim labelOut_{0, 0, 0, 0}, labelIn_{0, 0, 0, 0};
	double labelSwap_ = 0;
	/** The dark edges' strength; the tour's next move and round; the title's intro */
	Anim vignette_{0, 0, 0, 0};
	double tourAt_ = 0, titleIntroAt_ = -1;
	size_t tour_ = 0;
};

// ---------------------------------------------------------------------
// OBS

const char *getName(void *)
{
	return obs_module_text("HyperDrive.BracketFocus");
}

void *create(obs_data_t *settings, obs_source_t *self)
{
	Source *source = new Source(self);
	source->update(settings);
	return source;
}

void destroy(void *data)
{
	delete static_cast<Source *>(data);
}

void update(void *data, obs_data_t *settings)
{
	static_cast<Source *>(data)->update(settings);
}

void getDefaults(obs_data_t *settings)
{
	obs_data_set_default_string(settings, "channel", "main");
	for (const char *key : {"title", "title_clear", "title_logo", "title_tournament", "title_event", "title_phase",
				"title_group", "intro", "standings", "byes"})
		obs_data_set_default_bool(settings, key, true);
	for (const char *key : kThemeChoices)
		obs_data_set_default_string(settings, key, "theme");
	for (const char *key : kToggles)
		obs_data_set_default_string(settings, key, "theme");
	for (const char *mode : kGlowModes)
		obs_data_set_default_string(settings, ("glow_" + std::string(mode)).c_str(), "theme");
	for (auto [key, value] : {std::pair<const char *, const char *>{"caption_position", "theme"},
				  {"idle", "whole"},
				  {"easing", "theme"},
				  {"round_text_direction", "right"},
				  {"name_text_direction", "right"},
				  {"score_text_direction", "right"},
				  {"caption_text_direction", "right"},
				  {"background", "none"},
				  {"title_style", "bar"},
				  {"title_position", "top_left"},
				  {"background_fit", "fill"},
				  {"fill_mapping", "page"},
				  {"round_accent", "theme"},
				  {"caption_accent", "theme"},
				  {"caption_shape", "theme"},
				  {"caption_width", "fit"},
				  {"title_left_top", "{tournament}"},
				  {"title_left_bottom", "{event}"},
				  {"title_right_top", "{phase}"},
				  {"title_right_bottom", "{group}"},
				  {"title_logo_side", "left"},
				  {"title_accent", "none"},
				  {"loser_mark", "theme"},
				  {"winner_mark", "theme"},
				  {"score_side", "theme"},
				  {"live_marker", "theme"},
				  {"sponsor_tag", "theme"},
				  {"pending_dashed", "theme"},
				  {"standings_zebra", "theme"},
				  {"long_names", "theme"},
				  {"seed_style", "theme"},
				  {"seed_side", "theme"},
				  {"icon_shape", "theme"},
				  {"name_weight", "theme"},
				  {"line_shape", "theme"},
				  {"arrow_shape", "theme"},
				  {"out_of_focus", "fade"},
				  {"focus_pulse", "none"},
				  {"intro_style", "left"},
				  {"intro_order", "rounds"},
				  {"caption_motion", "fade"},
				  {"title_motion", "none"},
				  {"score_flash", "none"}})
		obs_data_set_default_string(settings, key, value);
	for (auto [key, value] : {std::pair<const char *, long long>{"width", 1920},
				  {"max_zoom", 0},
				  {"min_zoom", -1},
				  {"height", 1080},
				  {"focus_padding", -1},
				  {"caption_margin", -1},
				  {"title_size", 100},
				  {"title_opacity", 100},
				  {"max_texture", 4096},
				  {"focus_dim", -1},
				  {"text_size", -1},
				  {"round_text_position", 50},
				  {"name_text_position", 50},
				  {"score_text_position", 50},
				  {"caption_text_position", 50},
				  {"line_width", -1},
				  {"shadow", -1},
				  {"corner_radius", -1},
				  {"highlight_top", -1},
				  {"round_accent_size", -1},
				  {"caption_accent_size", -1},
				  {"caption_fixed_width", 600},
				  {"caption_padding", -1},
				  {"caption_text_size", -1},
				  {"caption_opacity", -1},
				  {"title_top_size", 24},
				  {"title_bottom_size", 20},
				  {"title_logo_size", 100},
				  {"title_accent_size", 4},
				  {"loser_fade", -1},
				  {"score_width", -1},
				  {"score_size", -1},
				  {"icon_size", -1},
				  {"letter_spacing", -1},
				  {"round_text_size", -1},
				  {"round_corners", -1},
				  {"tour_interval", 6},
				  {"vignette", 0},
				  {"focus_time", -1},
				  {"speed", -1},
				  {"focus_color", 0xff00b8ff},
				  {"background_color", 0xff1c1112}})
		obs_data_set_default_int(settings, key, value);
}

const char *text(const std::string &key)
{
	return obs_module_text(("HyperDrive.BracketFocus." + key).c_str());
}

obs_property_t *addList(obs_properties_t *props, const char *key, const std::string &name,
			std::initializer_list<const char *> values, const std::string &valueNames = "")
{
	obs_property_t *list =
		obs_properties_add_list(props, key, text(name), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	for (const char *value : values)
		obs_property_list_add_string(list, text((valueNames.empty() ? name : valueNames) + "." + value), value);
	return list;
}

obs_property_t *addInt(obs_properties_t *props, const char *key, const std::string &name, int min, int max, int step,
		       const char *suffix)
{
	obs_property_t *p = obs_properties_add_int_slider(props, key, text(name), min, max, step);
	obs_property_int_set_suffix(p, suffix);
	if (min < 0)
		obs_property_set_long_description(p, text("Theme.Help"));
	return p;
}

bool useCanvasSize(obs_properties_t *, obs_property_t *, void *data)
{
	obs_video_info ovi;
	if (!data || !obs_get_video_info(&ovi))
		return false;
	obs_source_t *self = static_cast<Source *>(data)->self();
	obs_data_t *settings = obs_source_get_settings(self);
	obs_data_set_int(settings, "width", ovi.base_width);
	obs_data_set_int(settings, "height", ovi.base_height);
	obs_source_update(self, settings);
	obs_data_release(settings);
	return true;
}

/**
 * A look: the design back to its defaults (not what picks the bracket, nor its size), then the look's
 * settings ("#rrggbb" strings are colors)
 */
bool applyLook(void *data, const char *values)
{
	obs_source_t *self = static_cast<Source *>(data)->self();
	obs_data_t *settings = obs_source_get_settings(self);
	std::vector<std::string> keys;
	for (obs_data_item_t *item = obs_data_first(settings); item; obs_data_item_next(&item))
		keys.push_back(obs_data_item_get_name(item));
	for (const std::string &key : keys)
		if (key != "instance" && key != "channel" && key != "width" && key != "height" &&
		    key != "ignore_focus" && key != "display")
			obs_data_unset_user_value(settings, key.c_str());
	// Kept alive for the loop: items() only refers to it
	json look = json::parse(values);
	for (const auto &[key, value] : look.items()) {
		std::string text = value.is_string() ? value.get<std::string>() : "";
		unsigned r, g, b;
		if (value.is_boolean())
			obs_data_set_bool(settings, key.c_str(), value.get<bool>());
		else if (value.is_number())
			obs_data_set_int(settings, key.c_str(), value.get<long long>());
		else if (text.size() == 7 && std::sscanf(text.c_str(), "#%2x%2x%2x", &r, &g, &b) == 3)
			obs_data_set_int(settings, key.c_str(), 0xff000000u | b << 16 | g << 8 | r);
		else
			obs_data_set_string(settings, key.c_str(), text.c_str());
	}
	obs_source_update(self, nullptr);
	obs_data_release(settings);
	return true;
}

const std::pair<const char *, obs_property_clicked_t> kLooks[] = {
	{"classic",
	 [](obs_properties_t *, obs_property_t *, void *data) {
		 return applyLook(data, "{}");
	 }},
	{"minimal",
	 [](obs_properties_t *, obs_property_t *, void *data) {
		 return applyLook(data, R"({"shadow": 0, "line_width": 3, "corner_radius": 4, "text_outline": "off",
			"caption_accent": "left", "caption_accent_size": 3, "caption_shape": "square", "round_accent_size": 2,
			"winner_mark": "bar", "score_width": 44, "color_lines": "#4b4f5c", "focus_dim": 45,
			"icon_shape": "square", "title_opacity": 90})");
	 }},
	{"neon",
	 [](obs_properties_t *, obs_property_t *, void *data) {
		 return applyLook(data, R"({"color_background": "#0d0b1e", "color_lines": "#7c3aed",
			"color_winner": "#22d3ee", "color_on_winner": "#04121a", "color_accent": "#f472b6",
			"color_score": "#1a1633", "custom_focus_color": true, "focus_color": "#22d3ee", "focus_pulse": "slow",
			"corner_radius": 16, "line_width": 4, "line_shape": "rounded", "shadow": 160, "caption_accent": "outline",
			"caption_shape": "pill", "round_accent": "outline", "vignette": 40, "background": "custom",
			"background_color": "#07060f", "icon_shape": "circle", "seed_style": "badge", "winner_mark": "color",
			"title_accent": "under", "live_marker": "dot", "out_of_focus": "desaturate"})");
	 }},
	{"broadcast",
	 [](obs_properties_t *, obs_property_t *, void *data) {
		 return applyLook(data,
				  R"({"uppercase": "on", "text_size": 105, "shadow": 180, "caption_accent": "fill",
			"caption_shape": "square", "caption_width": "full", "caption_subtext": "{player1} vs {player2}",
			"title_accent": "under", "title_accent_size": 6, "winner_mark": "check", "live_marker": "edge",
			"score_size": 110, "letter_spacing": 2, "seed_style": "hash", "pending_dashed": "on",
			"intro_style": "up", "title_motion": "slide", "caption_motion": "slide", "score_flash": "ring"})");
	 }},
};

bool openEditor(obs_properties_t *, obs_property_t *, void *data)
{
	bracket_editor::show(static_cast<Source *>(data)->self(), true);
	return false;
}

// The groups are the editor's: OBS's properties show only what picks the bracket
obs_properties_t *getProperties(void *data)
{
	obs_properties_t *props = obs_properties_create();
	addInstanceList(props);
	obs_property_t *channel = obs_properties_add_list(props, "channel",
							  obs_module_text("HyperDrive.Layout.Channel"),
							  OBS_COMBO_TYPE_EDITABLE, OBS_COMBO_FORMAT_STRING);
	std::vector<std::string> channels{"main"};
	if (Companion *companion = Companion::instance()) {
		std::string instance;
		if (data) {
			obs_data_t *settings = obs_source_get_settings(static_cast<Source *>(data)->self());
			instance = obs_data_get_string(settings, "instance");
			obs_data_release(settings);
		}
		companion->hyperdrive(instance)->client->withState(
			[&channels](const nlohmann::json &state) { channels = hd::bracketChannels(state); });
	}
	for (const std::string &name : channels)
		obs_property_list_add_string(channel, name.c_str(), name.c_str());
	obs_property_set_long_description(channel, obs_module_text("HyperDrive.Layout.Channel.Help"));
	obs_property_set_long_description(obs_properties_add_text(props, "display",
								  obs_module_text("HyperDrive.Layout.Display"),
								  OBS_TEXT_DEFAULT),
					  text("Display.Help"));
	obs_properties_add_bool(props, "ignore_focus", text("IgnoreFocus"));
	obs_properties_add_int(props, "width", obs_module_text("HyperDrive.Layout.Width"), 1, 8192, 1);
	obs_properties_add_int(props, "height", obs_module_text("HyperDrive.Layout.Height"), 1, 8192, 1);
	if (data) {
		obs_properties_add_button2(props, "canvas_size", text("CanvasSize"), useCanvasSize, data);
		obs_property_set_long_description(obs_properties_add_button2(props, "open_editor", text("OpenEditor"),
									     openEditor, data),
						  text("OpenEditor.Help"));
	}

	// The groups are the editor's pages, in its sections' order: hidden in OBS's properties
	auto group = [props](const char *name, const char *label, obs_properties_t *content,
			     obs_group_type type = OBS_GROUP_NORMAL) {
		obs_property_set_visible(obs_properties_add_group(props, name, text(label), type, content), false);
	};
	// The installed fonts, listed once for the four lists
	std::vector<QByteArray> families;
	for (const QString &family : QFontDatabase::families())
		families.push_back(family.toUtf8());
	auto addFont = [&families](obs_properties_t *to, const char *key, const char *label) {
		obs_property_t *list =
			obs_properties_add_list(to, key, text(label), OBS_COMBO_TYPE_EDITABLE, OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(list, text("Choice.theme"), "");
		for (const QByteArray &family : families)
			obs_property_list_add_string(list, family.constData(), family.constData());
	};
	auto addColor = [](obs_properties_t *to, const std::string &key, const std::string &label) {
		return obs_properties_add_color(to, ("color_" + key).c_str(), text(label));
	};
	// Text's own color: one, or a gradient to a second
	auto addTextColor = [&addColor](obs_properties_t *to, const std::string &key, const std::string &label) {
		addColor(to, key, label);
		obs_property_set_long_description(addColor(to, key + "_to", label + ".To"), text("Color.To.Help"));
		addList(to, (key + "_direction").c_str(), label + ".Direction",
			{"right", "bottom", "bottom_right", "top_right", "left", "top"}, "Direction");
		obs_property_set_long_description(addInt(to, (key + "_position").c_str(), label + ".Position", 0, 100,
							 1, "%"),
						  text("Color.Position.Help"));
	};

	// Looks: many settings at once
	if (data) {
		obs_properties_t *looks = obs_properties_create();
		for (const auto &[key, apply] : kLooks)
			obs_property_set_long_description(
				obs_properties_add_button2(looks, ("look_" + std::string(key)).c_str(),
							   text("Looks." + std::string(key)), apply, data),
				text("Looks." + std::string(key) + ".Help"));
		group("looks", "Looks", looks);
	}

	obs_properties_t *sets = obs_properties_create();
	addInt(sets, "loser_fade", "LoserFade", -1, 90, 1, "%");
	addList(sets, "loser_mark", "LoserMark", {"theme", "none", "strike", "italic"}, "Mark");
	addList(sets, "winner_mark", "WinnerMark", {"theme", "none", "bar", "check", "color"}, "Mark");
	addList(sets, "score_side", "ScoreSide", {"theme", "right", "left"}, "Side");
	addInt(sets, "score_width", "ScoreWidth", -1, 120, 1, " px");
	addInt(sets, "score_size", "ScoreSize", -1, 200, 1, "%");
	addList(sets, "live_marker", "LiveMarker", {"theme", "none", "dot", "edge"});
	addList(sets, "sponsor_tag", "SponsorTag", {"theme", "accent", "text", "hidden"});
	obs_properties_add_text(sets, "sponsor_separator", text("SponsorSeparator"), OBS_TEXT_DEFAULT);
	addList(sets, "long_names", "LongNames", {"theme", "squeeze", "ellipsis"});
	addList(sets, "seed_style", "SeedStyle", {"theme", "plain", "hash", "badge"});
	addList(sets, "seed_side", "SeedSide", {"theme", "left", "right"}, "Side");
	addList(sets, "icon_shape", "IconShape", {"theme", "square", "rounded", "circle"});
	addInt(sets, "icon_size", "IconSize", -1, 150, 1, "%");
	group("sets", "Sets", sets);

	obs_properties_t *lines = obs_properties_create();
	addList(lines, "line_shape", "LineShape", {"theme", "square", "rounded", "diagonal"});
	addInt(lines, "line_width", "LineWidth", -1, 20, 1, " px");
	addColor(lines, "line_decided", "Color.line_decided");
	addColor(lines, "line_pending", "Color.line_pending");
	addList(lines, "pending_dashed", "PendingDashed", {"theme", "on", "off"}, "Toggle");
	addList(lines, "arrow_shape", "ArrowShape", {"theme", "pill", "square"}, "CaptionShape");
	addColor(lines, "arrow_background", "Color.arrow_background");
	addColor(lines, "arrow_text", "Color.arrow_text");
	group("lines", "Lines", lines);

	obs_properties_t *rounds = obs_properties_create();
	addColor(rounds, "round_background", "Color.round_background");
	addTextColor(rounds, "round_text", "Color.text");
	addInt(rounds, "round_text_size", "TextSize", -1, 200, 1, "%");
	addInt(rounds, "round_corners", "CornerRadius", -1, 40, 1, " px");
	addList(rounds, "round_accent", "RoundAccent", {"theme", "under", "over", "left", "outline", "fill", "none"},
		"Accent");
	addInt(rounds, "round_accent_size", "AccentSize", -1, 16, 1, " px");
	addFont(rounds, "round_font", "RoundFont");
	group("rounds", "Rounds", rounds);

	// Not "standings": the switch that shows them has that name
	obs_properties_t *standings = obs_properties_create();
	addList(standings, "identifier", "Identifier", {"theme", "on", "off"}, "Choice");
	addInt(standings, "highlight_top", "HighlightTop", -1, 32, 1, "");
	addColor(standings, "standings_top", "Color.standings_top");
	for (const char *key : {"game_diff", "points", "buchholz"})
		addList(standings, key, "Column." + std::string(key), {"theme", "on", "off"}, "Choice");
	obs_property_set_long_description(obs_properties_add_text(standings, "standings_columns", text("Columns"),
								  OBS_TEXT_DEFAULT),
					  text("Columns.Help"));
	addList(standings, "standings_zebra", "Zebra", {"theme", "on", "off"}, "Toggle");
	group("extras", "StandingsGroup", standings);

	obs_properties_t *theme = obs_properties_create();
	obs_property_set_long_description(addInt(theme, "focus_dim", "FocusDim", -1, 100, 1, "%"), text("Theme.Help"));
	obs_property_set_long_description(addInt(theme, "focus_time", "FocusTime", -1, 5000, 50, " ms"),
					  text("Theme.Help"));
	obs_property_set_long_description(addInt(theme, "speed", "Speed", -1, 400, 5, "%"), text("Theme.Help"));
	for (const char *key : kThemeChoices)
		if (strcmp(key, "glow"))
			addList(theme, key, "Choice." + std::string(key), {"theme", "on", "off"}, "Choice");
	group("theme", "Theme", theme);

	obs_properties_t *colors = obs_properties_create();
	for (const char *key : {"text", "background", "accent", "score", "score_text", "winner", "on_winner", "lines",
				"chip", "chip_text", "winners", "losers"})
		addColor(colors, key, "Color." + std::string(key));
	group("colors", "Colors", colors);

	obs_properties_t *type = obs_properties_create();
	addFont(type, "font", "Font");
	addInt(type, "text_size", "TextSize", -1, 200, 1, "%");
	addList(type, "uppercase", "Uppercase", {"theme", "on", "off"}, "Toggle");
	addList(type, "text_outline", "TextOutline", {"theme", "on", "off"}, "Toggle");
	addFont(type, "name_font", "NameFont");
	addTextColor(type, "name_text", "NameText");
	addTextColor(type, "score_text", "ScoreText");
	addList(type, "name_weight", "NameWeight", {"theme", "bold", "normal"});
	addFont(type, "score_font", "ScoreFont");
	addInt(type, "letter_spacing", "LetterSpacing", -1, 10, 1, " px");
	group("text", "Text", type);

	obs_properties_t *shape = obs_properties_create();
	addInt(shape, "corner_radius", "CornerRadius", -1, 48, 1, " px");
	addInt(shape, "shadow", "Shadow", -1, 200, 1, "%");
	group("shape", "Shape", shape);

	obs_properties_t *camera = obs_properties_create();
	obs_property_set_long_description(addInt(camera, "max_zoom", "MaxZoom", 0, 500, 10, "%"), text("MaxZoom.Help"));
	obs_property_set_long_description(addInt(camera, "min_zoom", "MinZoom", -1, 500, 1, "%"), text("MinZoom.Help"));
	addInt(camera, "focus_padding", "Padding", -1, 400, 1, " px");
	addList(camera, "idle", "Idle", {"whole", "hold", "tour", "drift"});
	addInt(camera, "tour_interval", "TourInterval", 2, 60, 1, " s");
	addList(camera, "easing", "Easing", {"theme", "smooth", "sine", "out", "linear"});
	addList(camera, "out_of_focus", "OutOfFocus", {"fade", "desaturate", "blur"});
	addInt(camera, "vignette", "Vignette", 0, 100, 5, "%");
	group("camera", "Camera", camera);

	// The outline of what's in focus: every mode's, then each one's
	obs_properties_t *glow = obs_properties_create();
	addList(glow, "glow", "Glow.All", {"theme", "on", "off"}, "Choice");
	addList(glow, "focus_pulse", "Pulse", {"none", "slow", "fast"});
	obs_properties_add_bool(glow, "custom_focus_color", text("CustomFocusColor"));
	obs_properties_add_color(glow, "focus_color", text("FocusColor"));
	for (const char *mode : kGlowModes) {
		std::string m = mode, name = text("Glow." + m);
		addList(glow, ("glow_" + m).c_str(), "Glow." + m, {"theme", "on", "off"}, "Choice");
		obs_properties_add_color(glow, ("color_glow_" + m).c_str(), (name + text("Glow.Color")).c_str());
	}
	group("glow", "Glow", glow);

	// The box saying what's in focus: where, what, and how it looks
	obs_properties_t *caption = obs_properties_create();
	addList(caption, "caption_position", "Caption",
		{"theme", "top_left", "top_center", "top_right", "middle_left", "middle_right", "bottom_left",
		 "bottom_center", "bottom_right"});
	addInt(caption, "caption_margin", "CaptionMargin", -1, 200, 1, " px");
	obs_property_set_long_description(obs_properties_add_text(caption, "caption_text", text("CaptionText"),
								  OBS_TEXT_DEFAULT),
					  text("CaptionText.Help"));
	obs_property_set_long_description(obs_properties_add_text(caption, "caption_subtext", text("CaptionSubtext"),
								  OBS_TEXT_DEFAULT),
					  text("Template.Help"));
	addList(caption, "caption_accent", "Accent", {"theme", "under", "over", "left", "outline", "fill", "none"});
	addInt(caption, "caption_accent_size", "AccentSize", -1, 16, 1, " px");
	addList(caption, "caption_shape", "CaptionShape", {"theme", "pill", "square"});
	addList(caption, "caption_width", "CaptionWidth", {"fit", "fixed", "full"});
	addInt(caption, "caption_fixed_width", "CaptionFixedWidth", 200, 1800, 10, " px");
	addInt(caption, "caption_padding", "CaptionPadding", -1, 80, 1, " px");
	addInt(caption, "caption_text_size", "TextSize", -1, 200, 1, "%");
	addColor(caption, "caption_background", "Color.caption_background");
	addTextColor(caption, "caption_text", "Color.text");
	addInt(caption, "caption_opacity", "CaptionOpacity", -1, 100, 1, "%");
	group("caption", "CaptionGroup", caption);

	obs_properties_t *title = obs_properties_create();
	addList(title, "title_style", "TitleStyle", {"bar", "floating"});
	obs_property_set_long_description(obs_properties_add_bool(title, "title_clear", text("TitleClear")),
					  text("TitleClear.Help"));
	obs_property_set_long_description(
		addList(title, "title_position", "TitlePosition",
			{"top_left", "top_center", "top_right", "bottom_left", "bottom_center", "bottom_right"},
			"Caption"),
		text("TitlePosition.Help"));
	addInt(title, "title_size", "TitleSize", 50, 200, 5, "%");
	addInt(title, "title_opacity", "TitleOpacity", 0, 100, 5, "%");
	for (const char *field : {"logo", "tournament", "event", "phase", "group"})
		obs_properties_add_bool(title, ("title_" + std::string(field)).c_str(),
					text("Title." + std::string(field)));
	// What each zone shows, on its two lines
	for (const char *zone : {"left_top", "left_bottom", "center_top", "center_bottom", "right_top", "right_bottom"})
		obs_property_set_long_description(obs_properties_add_text(title, ("title_" + std::string(zone)).c_str(),
									  text("Zone." + std::string(zone)),
									  OBS_TEXT_DEFAULT),
						  text("Template.Help"));
	addInt(title, "title_top_size", "TopSize", 10, 60, 1, " px");
	addInt(title, "title_bottom_size", "BottomSize", 10, 60, 1, " px");
	addColor(title, "title_text", "Color.text");
	addList(title, "title_logo_side", "LogoSide", {"left", "right"});
	addInt(title, "title_logo_size", "LogoSize", 25, 200, 5, "%");
	obs_properties_add_path(title, "title_logo_file", text("LogoFile"), OBS_PATH_FILE,
				"Images (*.png *.jpg *.jpeg *.bmp *.gif *.webp *.svg)", nullptr);
	addList(title, "title_accent", "Accent", {"under", "over", "left", "outline", "fill", "none"});
	addInt(title, "title_accent_size", "AccentSize", 1, 16, 1, " px");
	obs_property_set_long_description(addColor(title, "title_accent", "AccentColor"), text("AccentColor.Help"));
	group("title", "Title", title, OBS_GROUP_CHECKABLE);

	obs_properties_t *look = obs_properties_create();
	addList(look, "background", "Background", {"none", "theme", "custom", "image", "source"});
	obs_properties_add_color_alpha(look, "background_color", text("BackgroundColor"));
	obs_properties_add_path(look, "background_image", text("BackgroundImage"), OBS_PATH_FILE,
				"Images (*.png *.jpg *.jpeg *.bmp *.gif *.webp)", nullptr);
	obs_property_t *fill = obs_properties_add_list(look, "background_source", text("BackgroundSource"),
						       OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_set_long_description(fill, text("BackgroundSource.Help"));
	obs_property_list_add_string(fill, "", "");
	for (const QString &name : bracket_source_fills())
		obs_property_list_add_string(fill, name.toUtf8().constData(), name.toUtf8().constData());
	addList(look, "background_fit", "BackgroundFit", {"fill", "fit", "stretch", "tile"});
	obs_property_set_long_description(addList(look, "fill_mapping", "FillMapping", {"page", "piece"}),
					  text("FillMapping.Help"));
	obs_properties_add_bool(look, "standings", text("Standings"));
	obs_properties_add_bool(look, "byes", text("Byes"));
	obs_property_t *quality = obs_properties_add_list(look, "max_texture", text("Quality"), OBS_COMBO_TYPE_LIST,
							  OBS_COMBO_FORMAT_INT);
	for (int size : {2048, 4096, 8192})
		obs_property_list_add_int(quality, (std::to_string(size) + " px").c_str(), size);
	obs_property_set_long_description(quality, text("Quality.Help"));
	group("look", "Look", look);

	obs_properties_t *motion = obs_properties_create();
	obs_properties_add_bool(motion, "intro", text("Intro"));
	addList(motion, "intro_style", "IntroStyle", {"left", "right", "up", "down", "fade"});
	addList(motion, "intro_order", "IntroOrder", {"rounds", "rows", "focus"});
	addList(motion, "caption_motion", "CaptionMotion", {"fade", "slide"});
	addList(motion, "title_motion", "TitleMotion", {"none", "fade", "slide"});
	addList(motion, "score_flash", "ScoreFlash", {"none", "ring"});
	if (data)
		obs_property_set_long_description(obs_properties_add_button2(
							  motion, "test_motion", text("TestMotion"),
							  [](obs_properties_t *, obs_property_t *, void *source) {
								  static_cast<Source *>(source)->replay(2);
								  return false;
							  },
							  data),
						  text("TestMotion.Help"));
	group("motion", "Motion", motion);

	obs_property_t *info = obs_properties_add_text(props, "info", text("Info"), OBS_TEXT_INFO);
	obs_property_text_set_info_word_wrap(info, true);
	return props;
}

} // namespace

void bracket_source_register()
{
	hd::bracket::Assets::create();
	obs_source_info info = {};
	info.id = kId;
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
	info.icon_type = OBS_ICON_TYPE_SLIDESHOW;
	info.get_name = getName;
	info.create = create;
	info.destroy = destroy;
	info.update = update;
	info.get_defaults = getDefaults;
	info.get_properties = getProperties;
	info.get_width = [](void *data) {
		return static_cast<Source *>(data)->width();
	};
	info.get_height = [](void *data) {
		return static_cast<Source *>(data)->height();
	};
	info.video_tick = [](void *data, float) {
		static_cast<Source *>(data)->tick();
	};
	info.enum_active_sources = [](void *data, obs_source_enum_proc_t callback, void *param) {
		static_cast<Source *>(data)->enumFill(callback, param);
	};
	info.video_render = [](void *data, gs_effect_t *) {
		static_cast<Source *>(data)->render();
	};
	obs_register_source(&info);
}

uint32_t bracket_source_theme_color(obs_source_t *source, const char *key)
{
	return source && !strcmp(obs_source_get_unversioned_id(source), kId)
		       ? static_cast<Source *>(obs_obj_get_data(source))->themeColor(key)
		       : 0;
}

QStringList bracket_source_fills()
{
	QStringList names;
	auto add = [](void *list, obs_source_t *source) {
		if ((obs_source_get_output_flags(source) & OBS_SOURCE_VIDEO) &&
		    strcmp(obs_source_get_unversioned_id(source), kId))
			static_cast<QStringList *>(list)->append(QString::fromUtf8(obs_source_get_name(source)));
		return true;
	};
	obs_enum_sources(add, &names);
	obs_enum_scenes(add, &names);
	QCollator order;
	order.setNumericMode(true);
	order.setCaseSensitivity(Qt::CaseInsensitive);
	std::sort(names.begin(), names.end(), order);
	return names;
}

void bracket_source_shutdown()
{
	{
		std::lock_guard<std::mutex> lock(sourcesMutex);
		for (Source *source : sources)
			source->stop();
	}
	hd::bracket::Assets::destroy();
}
