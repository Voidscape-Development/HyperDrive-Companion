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

#include "bracket-editor.hpp"

#include <algorithm>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include <QApplication>
#include <QButtonGroup>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <nlohmann/json.hpp>
#include <obs-frontend-api.h>
#include <obs.hpp>

#include "bracket/source.hpp"
#include "style.hpp"
#include "text.hpp"

namespace {

using style::label;

constexpr const char *kId = "hyperdrive_bracket_focus";
// What copying, importing and resetting keep: which bracket the source shows, not how
constexpr const char *kKept[] = {"instance", "channel", "display"};

// The side menu's icons: the source's own settings', then its groups'
const std::pair<const char *, const char *> kIcons[] = {
	{"source", "<rect x='3' y='4' width='18' height='12' rx='2'/><path d='M8 20h8M12 16v4'/>"},
	{"camera", "<rect x='3' y='6' width='12' height='12' rx='2'/><path d='m15 10 6-3v10l-6-3'/>"},
	{"theme", "<path d='M12 3s6 6.5 6 11a6 6 0 0 1-12 0c0-4.5 6-11 6-11z'/>"},
	{"look", "<path d='M2 12s3.5-7 10-7 10 7 10 7-3.5 7-10 7S2 12 2 12z'/><circle cx='12' cy='12' r='3'/>"},
	{"title", "<path d='M4 7V5h16v2M9 19h6M12 5v14'/>"},
	{"glow", "<circle cx='12' cy='12' r='4'/><circle cx='12' cy='12' r='9' stroke-dasharray='3 3'/>"},
	{"colors", "<circle cx='8' cy='9' r='4'/><circle cx='16' cy='9' r='4'/><circle cx='12' cy='16' r='4'/>"},
	{"text", "<path d='m5 20 7-16 7 16M8 14h8'/>"},
	{"shape", "<rect x='4' y='4' width='16' height='16' rx='5'/>"},
	{"caption", "<rect x='3' y='14' width='18' height='7' rx='2'/><path d='M3 10h18M7 6h10'/>"},
	{"looks", "<path d='M12 3l2.2 5.6L20 9l-4.5 3.8L17 19l-5-3.2L7 19l1.5-6.2L4 9l5.8-.4z'/>"},
	{"sets",
	 "<rect x='3' y='5' width='18' height='6' rx='1.5'/><rect x='3' y='13' width='18' height='6' rx='1.5'/>"},
	{"lines", "<path d='M3 6h6v12h6M9 12h12'/>"},
	{"rounds", "<path d='M4 5h16v6H4zM4 15h10'/>"},
	{"motion", "<path d='M5 12h10M11 6l6 6-6 6M19 6v12'/>"},
	{"extras", "<path d='M4 6h16M4 12h16M4 18h10'/>"},
};
// The side menu's sections, by page: what picks the bracket, the bracket, the focus, the page, the motion
const std::pair<const char *, const char *> kSections[] = {
	{"source", "source"},  {"looks", "source"},   {"sets", "bracket"},  {"lines", "bracket"},
	{"rounds", "bracket"}, {"extras", "bracket"}, {"theme", "bracket"}, {"colors", "bracket"},
	{"text", "bracket"},   {"shape", "bracket"},  {"camera", "focus"},  {"glow", "focus"},
	{"caption", "focus"},  {"title", "page"},     {"look", "page"},     {"motion", "motion"}};
const char *kReset = "<path d='M3 12a9 9 0 1 0 3-6.7L3 8M3 3v5h5'/>";

QString q(const char *s)
{
	return QString::fromUtf8(s ? s : "");
}

bool kept(const std::string &key)
{
	return std::any_of(std::begin(kKept), std::end(kKept), [&](const char *k) { return key == k; });
}

/** The Bracket Focus sources' names */
QStringList bracketSources()
{
	QStringList names;
	obs_enum_sources(
		[](void *list, obs_source_t *s) {
			if (!strcmp(obs_source_get_unversioned_id(s), kId))
				static_cast<QStringList *>(list)->append(q(obs_source_get_name(s)));
			return true;
		},
		&names);
	names.sort(Qt::CaseInsensitive);
	return names;
}

/** An OBS color (0xAABBGGRR) as a QColor, and back */
QColor toColor(long long c)
{
	return QColor(c & 0xff, (c >> 8) & 0xff, (c >> 16) & 0xff, (c >> 24) & 0xff);
}
long long fromColor(const QColor &c)
{
	return static_cast<long long>(static_cast<uint32_t>(c.alpha()) << 24 | static_cast<uint32_t>(c.blue()) << 16 |
				      static_cast<uint32_t>(c.green()) << 8 | static_cast<uint32_t>(c.red()));
}

class Editor : public QDialog {
public:
	explicit Editor(QWidget *parent);
	~Editor() override;

	void setSource(obs_source_t *source);
	bool hasSource() const { return OBSSourceAutoRelease(source()).Get(); }
	void pickFirst();
	void refreshSources();

protected:
	void changeEvent(QEvent *event) override
	{
		if (event->type() == QEvent::ActivationChange && isActiveWindow())
			refreshSources();
		QDialog::changeEvent(event);
	}

private:
	obs_source_t *source() const { return obs_weak_source_get_source(weak_); }
	void later(std::function<void()> fn) { QTimer::singleShot(0, this, std::move(fn)); }

	/** The pages, from the source's properties: its own, then a page per group */
	void rebuild();
	QVBoxLayout *addPage(const char *name, const QString &title, obs_property_t *group, obs_data_t *settings);
	void addRow(QVBoxLayout *rows, obs_property_t *p, obs_data_t *settings);
	QWidget *control(obs_property_t *p, obs_data_t *settings);
	QWidget *list(obs_property_t *p, obs_data_t *settings);

	/** Changes the source's settings, and shows it right away */
	void edit(const std::function<void(obs_data_t *)> &fn);
	/** All of them, keeping the source's HyperDrive and channel (keep) */
	void replace(obs_data_t *from, bool keep);
	void reset(int page);
	void changed();
	void filter();
	void showPage(int page);
	void exportSettings();
	void importSettings();
	void grab();

	OBSWeakSourceAutoRelease weak_;
	OBSDataAutoRelease original_;
	obs_properties_t *props_ = nullptr;
	QComboBox *sources_;
	QLineEdit *search_;
	QLabel *noMatch_;
	QListWidget *nav_;
	/** The section of the last page added */
	const char *section_ = nullptr;
	QStackedWidget *pages_;
	QLabel *preview_, *size_;
	QPushButton *revert_;
	struct Row {
		int page;
		QWidget *widget;
		QString text;
	};
	std::vector<Row> rows_;
	/** Each page's settings, for its reset */
	std::vector<std::vector<std::string>> keys_;
	std::vector<QToolButton *> resets_;

	gs_texrender_t *texrender_ = nullptr;
	gs_stagesurf_t *stages_[2] = {};
	unsigned frame_ = 0;
	QPixmap checker_;
};

QPointer<Editor> editor;

Editor::Editor(QWidget *parent) : QDialog(parent)
{
	setWindowTitle(T("HyperDrive.BracketEditor.Title"));
	setAttribute(Qt::WA_DeleteOnClose);
	style::apply(this);
	resize(1180, 760);
	QVBoxLayout *layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);
	QHBoxLayout *body = new QHBoxLayout();
	body->setSpacing(0);

	// The side menu: the source, the search, the pages
	QFrame *side = new QFrame(this);
	side->setObjectName(QStringLiteral("hdSide"));
	side->setFixedWidth(230);
	QVBoxLayout *sideLayout = new QVBoxLayout(side);
	sideLayout->setContentsMargins(12, 16, 12, 14);
	sideLayout->setSpacing(10);
	sideLayout->addWidget(new QLabel(QStringLiteral("<b style=\"font-size:14px\">HyperDrive</b><br>") +
						 T("HyperDrive.BracketEditor.Title"),
					 side));
	sideLayout->addWidget(label(T("HyperDrive.BracketEditor.Source").toUpper(), "hdSection", side));
	sources_ = new QComboBox(side);
	connect(sources_, &QComboBox::currentTextChanged, this, [this](const QString &name) {
		OBSSourceAutoRelease s = obs_get_source_by_name(name.toUtf8().constData());
		if (s)
			setSource(s);
	});
	sideLayout->addWidget(sources_);
	search_ = new QLineEdit(side);
	search_->setPlaceholderText(T("HyperDrive.BracketEditor.Search"));
	search_->setClearButtonEnabled(true);
	connect(search_, &QLineEdit::textChanged, this, [this]() { filter(); });
	sideLayout->addWidget(search_);
	search_->setFocus();
	nav_ = new QListWidget(side);
	nav_->setObjectName(QStringLiteral("hdNav"));
	nav_->setIconSize(QSize(17, 17));
	sideLayout->addWidget(nav_, 1);
	noMatch_ = label(T("HyperDrive.BracketEditor.NoMatch"), "hdMuted", side);
	sideLayout->addWidget(noMatch_);
	body->addWidget(side);

	pages_ = new QStackedWidget(this);
	// A page's item has its page; a section's header, none
	connect(nav_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
		if (item && item->data(Qt::UserRole).toInt() >= 0)
			pages_->setCurrentIndex(item->data(Qt::UserRole).toInt());
	});
	body->addWidget(pages_, 1);

	// The preview, and the settings as a whole
	QWidget *column = new QWidget(this);
	column->setFixedWidth(400);
	QVBoxLayout *right = new QVBoxLayout(column);
	right->setContentsMargins(0, 18, 24, 18);
	right->setSpacing(8);
	right->addWidget(label(T("HyperDrive.BracketEditor.Preview").toUpper(), "hdSection", column));
	preview_ = new QLabel(column);
	preview_->setObjectName(QStringLiteral("hdPreview"));
	preview_->setAlignment(Qt::AlignCenter);
	preview_->setFixedSize(376, 212);
	right->addWidget(preview_);
	size_ = label(QString(), "hdMuted", column);
	right->addWidget(size_);
	right->addSpacing(12);
	right->addWidget(label(T("HyperDrive.BracketEditor.Presets").toUpper(), "hdSection", column));
	QHBoxLayout *presets = new QHBoxLayout();
	QPushButton *copy = new QPushButton(T("HyperDrive.BracketEditor.CopyFrom"), column);
	QMenu *menu = new QMenu(copy);
	copy->setMenu(menu);
	connect(menu, &QMenu::aboutToShow, this, [this, menu]() {
		menu->clear();
		OBSSourceAutoRelease s = source();
		for (const QString &name : bracketSources()) {
			if (s && name == q(obs_source_get_name(s)))
				continue;
			connect(menu->addAction(name), &QAction::triggered, this, [this, name]() {
				OBSSourceAutoRelease other = obs_get_source_by_name(name.toUtf8().constData());
				OBSDataAutoRelease settings = other ? obs_source_get_settings(other) : nullptr;
				replace(settings, true);
			});
		}
		if (menu->isEmpty())
			menu->addAction(T("HyperDrive.BracketEditor.NoOther"))->setEnabled(false);
	});
	presets->addWidget(copy);
	for (const auto &item : {std::pair<const char *, void (Editor::*)()>{"Import", &Editor::importSettings},
				 {"Export", &Editor::exportSettings}}) {
		QPushButton *b = new QPushButton(T(std::string("HyperDrive.BracketEditor.") + item.first), column);
		connect(b, &QPushButton::clicked, this, [this, fn = item.second]() { (this->*fn)(); });
		presets->addWidget(b);
	}
	presets->addStretch(1);
	right->addLayout(presets);
	right->addWidget(label(T("HyperDrive.BracketEditor.Presets.Help"), "hdMuted", column));
	right->addStretch(1);
	body->addWidget(column);
	layout->addLayout(body, 1);

	QFrame *footer = new QFrame(this);
	footer->setObjectName(QStringLiteral("hdFooter"));
	QHBoxLayout *footerLayout = new QHBoxLayout(footer);
	footerLayout->setContentsMargins(16, 10, 16, 10);
	footerLayout->addWidget(label(T("HyperDrive.BracketEditor.Live"), "hdMuted", footer), 1);
	revert_ = new QPushButton(T("HyperDrive.BracketEditor.Revert"), footer);
	revert_->setToolTip(T("HyperDrive.BracketEditor.Revert.Tip"));
	connect(revert_, &QPushButton::clicked, this, [this]() { replace(original_, false); });
	footerLayout->addWidget(revert_);
	QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Close, footer);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
	footerLayout->addWidget(buttons);
	layout->addWidget(footer);

	// Under the preview: a checkerboard, for what's transparent
	checker_ = QPixmap(16, 16);
	checker_.fill(QColor(56, 56, 60));
	QPainter painter(&checker_);
	painter.fillRect(0, 0, 8, 8, QColor(74, 74, 80));
	painter.fillRect(8, 8, 8, 8, QColor(74, 74, 80));
	QTimer *timer = new QTimer(this);
	connect(timer, &QTimer::timeout, this, &Editor::grab);
	timer->start(66);
}

Editor::~Editor()
{
	if (OBSSourceAutoRelease s = source())
		obs_source_dec_showing(s);
	obs_enter_graphics();
	gs_texrender_destroy(texrender_);
	for (gs_stagesurf_t *stage : stages_)
		if (stage)
			gs_stagesurface_destroy(stage);
	obs_leave_graphics();
	obs_properties_destroy(props_);
}

void Editor::setSource(obs_source_t *s)
{
	OBSSourceAutoRelease old = source();
	if (s && old == s)
		return;
	if (old)
		obs_source_dec_showing(old);
	weak_ = s ? obs_source_get_weak_source(s) : nullptr;
	original_ = nullptr;
	if (s) {
		// Drawn, for the preview, even when no scene on the canvas has it
		obs_source_inc_showing(s);
		OBSDataAutoRelease settings = obs_source_get_settings(s);
		original_ = obs_data_create_from_json(obs_data_get_json(settings));
		QSignalBlocker block(sources_);
		sources_->setCurrentText(q(obs_source_get_name(s)));
	}
	rebuild();
}

void Editor::pickFirst()
{
	OBSSourceAutoRelease first =
		sources_->count() ? obs_get_source_by_name(sources_->itemText(0).toUtf8().constData()) : nullptr;
	setSource(first);
}

void Editor::refreshSources()
{
	OBSSourceAutoRelease s = source();
	QSignalBlocker block(sources_);
	sources_->clear();
	sources_->addItems(bracketSources());
	if (s)
		sources_->setCurrentText(q(obs_source_get_name(s)));
}

void Editor::rebuild()
{
	int page = std::max(0, pages_->currentIndex());
	while (QWidget *w = pages_->widget(0)) {
		pages_->removeWidget(w);
		w->deleteLater();
	}
	{
		QSignalBlocker block(nav_);
		nav_->clear();
	}
	section_ = nullptr;
	rows_.clear();
	keys_.clear();
	resets_.clear();
	obs_properties_destroy(props_);
	props_ = nullptr;
	OBSSourceAutoRelease s = source();
	if (!s) {
		QWidget *none = new QWidget();
		QVBoxLayout *layout = new QVBoxLayout(none);
		layout->setContentsMargins(24, 18, 24, 18);
		layout->addWidget(label(T("HyperDrive.BracketEditor.None"), "hdMuted", none));
		layout->addStretch(1);
		pages_->addWidget(none);
		changed();
		filter();
		return;
	}
	props_ = obs_source_properties(s);
	OBSDataAutoRelease settings = obs_source_get_settings(s);
	QVBoxLayout *own = addPage("source", T("HyperDrive.BracketEditor.Source"), nullptr, settings);
	for (obs_property_t *p = obs_properties_first(props_); p; obs_property_next(&p)) {
		if (obs_property_get_type(p) != OBS_PROPERTY_GROUP) {
			addRow(own, p, settings);
			continue;
		}
		QVBoxLayout *rows = addPage(obs_property_name(p), q(obs_property_description(p)), p, settings);
		for (obs_property_t *c = obs_properties_first(obs_property_group_content(p)); c; obs_property_next(&c))
			addRow(rows, c, settings);
	}
	// Nothing to reset on a page of buttons
	for (size_t i = 0; i < resets_.size(); i++)
		resets_[i]->setVisible(!keys_[i].empty());
	showPage(std::min(page, pages_->count() - 1));
	filter();
	changed();
	// Enter in the search isn't a click
	for (QPushButton *b : findChildren<QPushButton *>())
		b->setAutoDefault(false);
}

QVBoxLayout *Editor::addPage(const char *name, const QString &title, obs_property_t *group, obs_data_t *settings)
{
	int index = pages_->count();
	keys_.emplace_back();
	const char *icon = kIcons[0].second;
	for (auto [n, i] : kIcons)
		if (!strcmp(n, name))
			icon = i;
	// A section's header before its first page
	const char *section = "bracket";
	for (auto [n, sec] : kSections)
		if (!strcmp(n, name))
			section = sec;
	if (!section_ || strcmp(section, section_)) {
		section_ = section;
		QListWidgetItem *header = new QListWidgetItem(
			T(std::string("HyperDrive.BracketEditor.Section.") + section).toUpper(), nav_);
		header->setFlags(Qt::NoItemFlags);
		header->setData(Qt::UserRole, -1);
		QFont small = header->font();
		small.setPointSizeF(small.pointSizeF() * 0.8);
		small.setBold(true);
		small.setLetterSpacing(QFont::AbsoluteSpacing, 1);
		header->setFont(small);
	}
	QListWidgetItem *item =
		new QListWidgetItem(style::icon(icon, palette().color(QPalette::WindowText)), title, nav_);
	item->setData(Qt::UserRole, index);

	QWidget *page = new QWidget();
	QVBoxLayout *layout = new QVBoxLayout(page);
	layout->setContentsMargins(24, 18, 24, 18);
	layout->setSpacing(14);
	QHBoxLayout *top = new QHBoxLayout();
	QVBoxLayout *titles = new QVBoxLayout();
	titles->setSpacing(2);
	titles->addWidget(label(title, "hdTitle", page));
	titles->addWidget(label(T(std::string("HyperDrive.BracketEditor.Help.") + name), "hdMuted", page));
	top->addLayout(titles, 1);
	QToolButton *reset = new QToolButton(page);
	reset->setText(T("HyperDrive.BracketEditor.Reset"));
	reset->setToolTip(T("HyperDrive.BracketEditor.Reset.Tip"));
	reset->setIcon(style::icon(kReset, palette().color(QPalette::WindowText)));
	reset->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
	reset->setAutoRaise(true);
	connect(reset, &QToolButton::clicked, this, [this, index]() { this->reset(index); });
	resets_.push_back(reset);
	top->addWidget(reset, 0, Qt::AlignTop);
	QFrame *card = new QFrame(page);
	card->setObjectName(QStringLiteral("hdCard"));
	// A group with a checkbox: its switch, by the title
	if (group && obs_property_group_type(group) == OBS_GROUP_CHECKABLE) {
		std::string key = name;
		keys_.back().push_back(key);
		style::Switch *on = new style::Switch(page);
		on->setChecked(obs_data_get_bool(settings, name));
		card->setEnabled(on->isChecked());
		connect(on, &QAbstractButton::toggled, this, [this, key, card](bool v) {
			card->setEnabled(v);
			edit([&](obs_data_t *d) { obs_data_set_bool(d, key.c_str(), v); });
		});
		top->addWidget(on, 0, Qt::AlignTop);
	}
	layout->addLayout(top);
	QVBoxLayout *rows = new QVBoxLayout(card);
	// Its rows can come after other pages' (OBS's properties put the info last)
	rows->setProperty("page", index);
	rows->setContentsMargins(14, 2, 14, 2);
	rows->setSpacing(0);
	layout->addWidget(card);
	layout->addStretch(1);

	QScrollArea *scroll = new QScrollArea();
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	scroll->setWidget(page);
	pages_->addWidget(scroll);
	return rows;
}

void Editor::addRow(QVBoxLayout *rows, obs_property_t *p, obs_data_t *settings)
{
	std::string key = obs_property_name(p);
	int page = rows->property("page").toInt();
	obs_property_type type = obs_property_get_type(p);
	bool info = type == OBS_PROPERTY_TEXT && obs_property_text_type(p) == OBS_TEXT_INFO;
	QWidget *control = info || key == "open_editor" ? nullptr : this->control(p, settings);
	if (!info && !control)
		return;
	QFrame *row = new QFrame();
	row->setObjectName(QStringLiteral("hdRow"));
	row->setProperty("first", rows->count() == 0);
	QHBoxLayout *layout = new QHBoxLayout(row);
	layout->setContentsMargins(0, 10, 0, 10);
	layout->setSpacing(16);
	QString name = q(obs_property_description(p)), help = q(obs_property_long_description(p));
	if (info) {
		layout->addWidget(label(name, "hdMuted", row));
	} else if (type == OBS_PROPERTY_BUTTON) {
		layout->addWidget(control);
		if (!help.isEmpty())
			layout->addWidget(label(help, "hdMuted", row), 1);
		else
			layout->addStretch(1);
	} else {
		QVBoxLayout *text = new QVBoxLayout();
		text->setSpacing(2);
		text->addWidget(label(name, "hdRowName", row));
		if (!help.isEmpty())
			text->addWidget(label(help, "hdMuted", row));
		layout->addLayout(text, 1);
		layout->addWidget(control);
		// With a color's source, if it has one
		if (!kept(key))
			for (const std::string &k : {key, "source_" + key})
				keys_[static_cast<size_t>(page)].push_back(k);
	}
	rows->addWidget(row);
	// Found by its name, what it's for, its page's title, its key, and its choices
	QString text = name + QLatin1Char(' ') + help + QLatin1Char(' ') + nav_->item(nav_->count() - 1)->text() +
		       QLatin1Char(' ') + QString::fromStdString(key).replace('_', ' ');
	if (type == OBS_PROPERTY_LIST)
		for (size_t i = 0; i < obs_property_list_item_count(p); i++)
			text += QLatin1Char(' ') + q(obs_property_list_item_name(p, i));
	rows_.push_back({page, row, text});
}

QWidget *Editor::control(obs_property_t *p, obs_data_t *settings)
{
	std::string key = obs_property_name(p);
	switch (obs_property_type type = obs_property_get_type(p)) {
	case OBS_PROPERTY_BOOL: {
		style::Switch *on = new style::Switch();
		on->setChecked(obs_data_get_bool(settings, key.c_str()));
		connect(on, &QAbstractButton::toggled, this,
			[this, key](bool v) { edit([&](obs_data_t *d) { obs_data_set_bool(d, key.c_str(), v); }); });
		return on;
	}
	case OBS_PROPERTY_LIST:
		return list(p, settings);
	case OBS_PROPERTY_INT: {
		QSpinBox *spin = new QSpinBox();
		spin->setRange(obs_property_int_min(p), obs_property_int_max(p));
		spin->setSingleStep(obs_property_int_step(p));
		spin->setSuffix(q(obs_property_int_suffix(p)));
		spin->setValue(static_cast<int>(obs_data_get_int(settings, key.c_str())));
		// -1: the layout theme's
		if (spin->minimum() < 0)
			spin->setSpecialValueText(T("HyperDrive.BracketEditor.ThemeValue"));
		connect(spin, &QSpinBox::valueChanged, this,
			[this, key](int v) { edit([&](obs_data_t *d) { obs_data_set_int(d, key.c_str(), v); }); });
		if (obs_property_int_type(p) != OBS_NUMBER_SLIDER)
			return spin;
		QSlider *slider = new QSlider(Qt::Horizontal);
		slider->setRange(spin->minimum(), spin->maximum());
		slider->setSingleStep(spin->singleStep());
		slider->setPageStep(spin->singleStep() * 5);
		slider->setValue(spin->value());
		slider->setMinimumWidth(150);
		connect(slider, &QSlider::valueChanged, spin, &QSpinBox::setValue);
		connect(spin, &QSpinBox::valueChanged, slider, &QSlider::setValue);
		QWidget *both = new QWidget();
		QHBoxLayout *layout = new QHBoxLayout(both);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->addWidget(slider);
		layout->addWidget(spin);
		return both;
	}
	case OBS_PROPERTY_COLOR:
	case OBS_PROPERTY_COLOR_ALPHA: {
		bool alpha = type == OBS_PROPERTY_COLOR_ALPHA;
		// A color whose default is none: the layout theme's until set
		bool optional = !alpha && !obs_data_get_default_int(settings, key.c_str());
		QWidget *box = new QWidget();
		QHBoxLayout *layout = new QHBoxLayout(box);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(2);
		QToolButton *clear = optional ? new QToolButton(box) : nullptr;
		QToolButton *b = new QToolButton(box);
		b->setObjectName(QStringLiteral("hdSwatch"));
		b->setIconSize(QSize(24, 24));
		// Unset: the theme's color, as the source shows it
		OBSSourceAutoRelease s = source();
		uint32_t argb = optional ? bracket_source_theme_color(s, key.c_str()) : 0;
		QColor theme = argb ? QColor::fromRgba(argb) : QColor();
		auto show = [b, clear, theme](const QColor &c) {
			bool none = clear && !c.alpha();
			QColor shown = none ? theme : c;
			b->setProperty("color", c);
			b->setProperty("shown", shown);
			b->setIcon(style::swatch(shown.isValid() ? shown.name(QColor::HexArgb) : QString(), 24));
			b->setToolTip(none ? T("HyperDrive.BracketEditor.ThemeValue") +
						      (theme.isValid()
							       ? QStringLiteral(" (%1)").arg(theme.name().toUpper())
							       : QString())
					   : c.name(QColor::HexArgb).toUpper());
			if (clear)
				clear->setVisible(!none);
		};
		auto set = [this, key, show, optional](const QColor &c) {
			show(c);
			edit([&](obs_data_t *d) {
				if (optional && !c.alpha())
					obs_data_unset_user_value(d, key.c_str());
				else
					obs_data_set_int(d, key.c_str(), fromColor(c));
			});
		};
		QColor c = toColor(obs_data_get_int(settings, key.c_str()));
		if (!alpha && (c.alpha() || !optional))
			c.setAlpha(255);
		show(c);
		if (clear) {
			clear->setText(QStringLiteral("✕"));
			clear->setToolTip(T("HyperDrive.BracketEditor.Clear"));
			clear->setAutoRaise(true);
			connect(clear, &QToolButton::clicked, this, [set]() { set(QColor(0, 0, 0, 0)); });
			layout->addWidget(clear);
		}
		layout->addWidget(b);
		// Shown as it's picked; cancelled, back to what it was
		connect(b, &QToolButton::clicked, this, [this, b, alpha, set, name = q(obs_property_description(p))]() {
			QColor was = b->property("color").value<QColor>(), shown = b->property("shown").value<QColor>();
			QColorDialog dialog(shown.isValid() ? shown : QColor(Qt::white), this);
			dialog.setWindowTitle(name);
			dialog.setOption(QColorDialog::ShowAlphaChannel, alpha);
			connect(&dialog, &QColorDialog::currentColorChanged, this, set);
			set(dialog.exec() == QDialog::Accepted ? dialog.currentColor() : was);
		});
		if (alpha)
			return box;
		// An OBS source drawn where the color goes ("source_<key>": its name)
		QToolButton *fill = new QToolButton(box);
		fill->setAutoRaise(true);
		fill->setPopupMode(QToolButton::InstantPopup);
		fill->setToolTip(T("HyperDrive.BracketEditor.FillSource"));
		auto showFill = [fill](const QString &name) {
			fill->setText(name.isEmpty() ? QStringLiteral("▶") : QStringLiteral("▶ ") + name);
		};
		showFill(q(obs_data_get_string(settings, ("source_" + key).c_str())));
		QMenu *menu = new QMenu(fill);
		fill->setMenu(menu);
		connect(menu, &QMenu::aboutToShow, this, [this, menu, key, showFill]() {
			QStringList names{QString()};
			auto add = [](void *list, obs_source_t *s) {
				if ((obs_source_get_output_flags(s) & OBS_SOURCE_VIDEO) &&
				    strcmp(obs_source_get_unversioned_id(s), kId))
					static_cast<QStringList *>(list)->append(q(obs_source_get_name(s)));
				return true;
			};
			obs_enum_sources(add, &names);
			obs_enum_scenes(add, &names);
			menu->clear();
			for (const QString &name : names)
				connect(menu->addAction(name.isEmpty() ? T("HyperDrive.BracketEditor.NoSource") : name),
					&QAction::triggered, this, [this, key, name, showFill]() {
						showFill(name);
						edit([&](obs_data_t *d) {
							obs_data_set_string(d, ("source_" + key).c_str(),
									    name.toUtf8().constData());
						});
					});
		});
		layout->addWidget(fill);
		return box;
	}
	case OBS_PROPERTY_TEXT: {
		QLineEdit *line = new QLineEdit(q(obs_data_get_string(settings, key.c_str())));
		line->setMinimumWidth(240);
		connect(line, &QLineEdit::textEdited, this, [this, key](const QString &v) {
			edit([&](obs_data_t *d) { obs_data_set_string(d, key.c_str(), v.toUtf8().constData()); });
		});
		return line;
	}
	case OBS_PROPERTY_PATH: {
		QWidget *box = new QWidget();
		QHBoxLayout *layout = new QHBoxLayout(box);
		layout->setContentsMargins(0, 0, 0, 0);
		QLineEdit *line = new QLineEdit(q(obs_data_get_string(settings, key.c_str())), box);
		line->setMinimumWidth(180);
		auto set = [this, key](const QString &v) {
			edit([&](obs_data_t *d) { obs_data_set_string(d, key.c_str(), v.toUtf8().constData()); });
		};
		connect(line, &QLineEdit::editingFinished, this, [line, set]() { set(line->text()); });
		QPushButton *browse = new QPushButton(T("HyperDrive.BracketEditor.Browse"), box);
		connect(browse, &QPushButton::clicked, this,
			[this, line, set, filter = q(obs_property_path_filter(p)),
			 title = q(obs_property_description(p))]() {
				QString file = QFileDialog::getOpenFileName(this, title, line->text(), filter);
				if (!file.isEmpty()) {
					line->setText(file);
					set(file);
				}
			});
		layout->addWidget(line, 1);
		layout->addWidget(browse);
		return box;
	}
	case OBS_PROPERTY_BUTTON: {
		QPushButton *b = new QPushButton(q(obs_property_description(p)));
		connect(b, &QPushButton::clicked, this, [this, p]() {
			OBSSourceAutoRelease s = source();
			if (s && obs_property_button_clicked(p, s))
				later([this]() { rebuild(); });
			changed();
		});
		return b;
	}
	default:
		return nullptr;
	}
}

QWidget *Editor::list(obs_property_t *p, obs_data_t *settings)
{
	std::string key = obs_property_name(p);
	bool ints = obs_property_list_format(p) == OBS_COMBO_FORMAT_INT;
	auto value = [p, ints](size_t i) {
		return ints ? QVariant(obs_property_list_item_int(p, i))
			    : QVariant(q(obs_property_list_item_string(p, i)));
	};
	QVariant current = ints ? QVariant(obs_data_get_int(settings, key.c_str()))
				: QVariant(q(obs_data_get_string(settings, key.c_str())));
	auto set = [this, key, ints](const QVariant &v) {
		edit([&](obs_data_t *d) {
			if (ints)
				obs_data_set_int(d, key.c_str(), v.toLongLong());
			else
				obs_data_set_string(d, key.c_str(), v.toString().toUtf8().constData());
		});
		// The channels are the instance's
		if (key == "instance")
			later([this]() { rebuild(); });
	};
	size_t count = obs_property_list_item_count(p);
	bool editable = obs_property_list_type(p) == OBS_COMBO_TYPE_EDITABLE;
	int length = 0;
	for (size_t i = 0; i < count; i++)
		length += q(obs_property_list_item_name(p, i)).size();

	// A few short choices: chips
	if (!editable && count <= 3 && length <= 36) {
		QWidget *chips = new QWidget();
		QHBoxLayout *layout = new QHBoxLayout(chips);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(6);
		QButtonGroup *group = new QButtonGroup(chips);
		for (size_t i = 0; i < count; i++) {
			QPushButton *b = new QPushButton(q(obs_property_list_item_name(p, i)), chips);
			b->setObjectName(QStringLiteral("hdChip"));
			b->setCheckable(true);
			b->setChecked(value(i) == current);
			group->addButton(b);
			layout->addWidget(b);
			connect(b, &QPushButton::clicked, this, [set, v = value(i)]() { set(v); });
		}
		return chips;
	}
	QComboBox *combo = new QComboBox();
	combo->setEditable(editable);
	combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
	for (size_t i = 0; i < count; i++)
		combo->addItem(q(obs_property_list_item_name(p, i)), value(i));
	int index = combo->findData(current);
	// A value it doesn't list is kept
	if (index < 0) {
		combo->addItem(current.toString(), current);
		index = combo->count() - 1;
	}
	combo->setCurrentIndex(index);
	connect(combo, &QComboBox::currentTextChanged, this, [combo, set](const QString &text) {
		int i = combo->findText(text);
		set(i >= 0 ? combo->itemData(i) : QVariant(text));
	});
	return combo;
}

void Editor::edit(const std::function<void(obs_data_t *)> &fn)
{
	OBSSourceAutoRelease s = source();
	if (!s)
		return;
	OBSDataAutoRelease settings = obs_source_get_settings(s);
	fn(settings);
	obs_source_update(s, nullptr);
	changed();
}

void Editor::replace(obs_data_t *from, bool keep)
{
	OBSSourceAutoRelease s = source();
	if (!s || !from)
		return;
	OBSDataAutoRelease settings = obs_source_get_settings(s);
	OBSDataAutoRelease next = obs_data_create_from_json(obs_data_get_json(from));
	for (const char *key : kKept) {
		if (!keep)
			break;
		if (obs_data_has_user_value(settings, key))
			obs_data_set_string(next, key, obs_data_get_string(settings, key));
		else
			obs_data_unset_user_value(next, key);
	}
	obs_source_reset_settings(s, next);
	later([this]() { rebuild(); });
}

void Editor::reset(int page)
{
	edit([&](obs_data_t *d) {
		for (const std::string &key : keys_[static_cast<size_t>(page)])
			obs_data_unset_user_value(d, key.c_str());
	});
	later([this]() { rebuild(); });
}

void Editor::changed()
{
	OBSSourceAutoRelease s = source();
	OBSDataAutoRelease settings = s ? obs_source_get_settings(s) : nullptr;
	revert_->setEnabled(settings && original_ &&
			    strcmp(obs_data_get_json(settings), obs_data_get_json(original_)) != 0);
}

void Editor::showPage(int page)
{
	for (int i = 0; i < nav_->count(); i++)
		if (nav_->item(i)->data(Qt::UserRole).toInt() == page)
			nav_->setCurrentRow(i);
}

void Editor::filter()
{
	QString text = search_->text().trimmed();
	std::vector<int> found(static_cast<size_t>(pages_->count()));
	for (Row &r : rows_) {
		bool match = text.isEmpty() || r.text.contains(text, Qt::CaseInsensitive);
		r.widget->setVisible(match);
		found[static_cast<size_t>(r.page)] += match;
	}
	// The pages without a match hidden, and the headers of sections without one
	int first = -1;
	QListWidgetItem *header = nullptr;
	bool any = false;
	for (int i = 0; i <= nav_->count(); i++) {
		QListWidgetItem *item = i < nav_->count() ? nav_->item(i) : nullptr;
		int page = item ? item->data(Qt::UserRole).toInt() : -1;
		if (!item || page < 0) {
			if (header)
				header->setHidden(!any);
			header = item;
			any = false;
			continue;
		}
		item->setHidden(!text.isEmpty() && !found[static_cast<size_t>(page)]);
		any = any || !item->isHidden();
		if (first < 0 && !item->isHidden())
			first = page;
	}
	noMatch_->setVisible(pages_->count() > 1 && first < 0);
	if (first >= 0 && (!nav_->currentItem() || nav_->currentItem()->isHidden()))
		showPage(first);
}

void Editor::exportSettings()
{
	OBSSourceAutoRelease s = source();
	QString path = s ? QFileDialog::getSaveFileName(this, T("HyperDrive.BracketEditor.Export"),
							QStringLiteral("bracket-focus.json"),
							QStringLiteral("JSON (*.json)"))
			 : QString();
	QFile file(path);
	if (path.isEmpty() || !file.open(QIODevice::WriteOnly))
		return;
	OBSDataAutoRelease settings = obs_source_get_settings(s);
	nlohmann::json json = nlohmann::json::parse(obs_data_get_json(settings), nullptr, false);
	for (const char *key : kKept)
		json.erase(key);
	file.write(QByteArray::fromStdString(json.dump(2)));
}

void Editor::importSettings()
{
	QString path = QFileDialog::getOpenFileName(this, T("HyperDrive.BracketEditor.Import"), QString(),
						    QStringLiteral("JSON (*.json)"));
	QFile file(path);
	if (path.isEmpty() || !file.open(QIODevice::ReadOnly))
		return;
	nlohmann::json json = nlohmann::json::parse(file.readAll().toStdString(), nullptr, false);
	if (!json.is_object())
		return;
	OBSDataAutoRelease settings = obs_data_create_from_json(json.dump().c_str());
	replace(settings, true);
}

void Editor::grab()
{
	OBSSourceAutoRelease s = source();
	// Removed, or the scene collection changed
	if (!s && weak_) {
		weak_ = nullptr;
		refreshSources();
		pickFirst();
		return;
	}
	uint32_t w = s ? obs_source_get_width(s) : 0, h = s ? obs_source_get_height(s) : 0;
	if (!w || !h || !isVisible()) {
		preview_->clear();
		return;
	}
	size_->setText(QStringLiteral("%1 × %2").arg(w).arg(h));
	qreal ratio = preview_->devicePixelRatioF();
	double scale = std::min(preview_->width() * ratio / w, preview_->height() * ratio / h);
	uint32_t tw = std::max(1u, static_cast<uint32_t>(w * scale)),
		 th = std::max(1u, static_cast<uint32_t>(h * scale));

	// Drawn now, read a frame later: reading it right away would wait on the GPU
	QImage image;
	obs_enter_graphics();
	if (!texrender_)
		texrender_ = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	gs_texrender_reset(texrender_);
	if (gs_texrender_begin(texrender_, tw, th)) {
		vec4 clear;
		vec4_zero(&clear);
		gs_clear(GS_CLEAR_COLOR, &clear, 0, 0);
		gs_ortho(0, static_cast<float>(w), 0, static_cast<float>(h), -100, 100);
		gs_blend_state_push();
		gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
		obs_source_video_render(s);
		gs_blend_state_pop();
		gs_texrender_end(texrender_);
		unsigned i = frame_++ & 1;
		for (gs_stagesurf_t *&stage : stages_)
			if (stage &&
			    (gs_stagesurface_get_width(stage) != tw || gs_stagesurface_get_height(stage) != th)) {
				gs_stagesurface_destroy(stage);
				stage = nullptr;
			}
		if (!stages_[i])
			stages_[i] = gs_stagesurface_create(tw, th, GS_RGBA);
		gs_stage_texture(stages_[i], gs_texrender_get_texture(texrender_));
		uint8_t *data;
		uint32_t linesize;
		if (stages_[i ^ 1] && gs_stagesurface_map(stages_[i ^ 1], &data, &linesize)) {
			image = QImage(data, static_cast<int>(tw), static_cast<int>(th), static_cast<int>(linesize),
				       QImage::Format_RGBA8888_Premultiplied)
					.copy();
			gs_stagesurface_unmap(stages_[i ^ 1]);
		}
	}
	obs_leave_graphics();
	if (image.isNull())
		return;
	QPixmap pixmap(image.size());
	QPainter painter(&pixmap);
	painter.fillRect(pixmap.rect(), QBrush(checker_));
	painter.drawImage(0, 0, image);
	painter.end();
	pixmap.setDevicePixelRatio(ratio);
	preview_->setPixmap(pixmap);
}

} // namespace

namespace bracket_editor {

void show(obs_source_t *source, bool fromProperties)
{
	QWidget *main = static_cast<QWidget *>(obs_frontend_get_main_window());
	QWidget *properties = QApplication::activeWindow();
	if (!editor)
		editor = new Editor(main);
	editor->refreshSources();
	if (source)
		editor->setSource(source);
	else if (!editor->hasSource())
		editor->pickFirst();
	editor->show();
	editor->raise();
	editor->activateWindow();
	if (!fromProperties || !properties || properties == main || properties == editor)
		return;
	QTimer::singleShot(0, properties, [properties]() {
		if (QDialogButtonBox *box = properties->findChild<QDialogButtonBox *>())
			if (QPushButton *ok = box->button(QDialogButtonBox::Ok))
				ok->click();
		if (editor)
			editor->raise();
	});
}

void close()
{
	if (editor)
		delete editor;
}

} // namespace bracket_editor
