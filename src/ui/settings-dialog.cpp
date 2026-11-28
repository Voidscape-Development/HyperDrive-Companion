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

#include "settings-dialog.hpp"

#include <cstring>

#include <QButtonGroup>
#include <QColorDialog>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <obs-frontend-api.h>

#include "companion.hpp"
#include "core/state.hpp"
#include "style.hpp"
#include "text.hpp"

namespace {

QPointer<SettingsDialog> dialog;

const char *kTagColors[] = {"#f2b53a", "#3e7bfa", "#3dd68c", "#e5484d", "#b48cff", "#ff8a3d"};

// The line icons (24x24 SVG paths): the side menu's, then the buttons'
const char *kNavIcons[] = {
	"<path d='M13 2 4 14h7l-1 8 9-12h-7z'/>",
	"<path d='M3 12h4l3 8 4-16 3 8h4'/>",
	"<rect x='3' y='4' width='18' height='7' rx='2'/><rect x='3' y='13' width='18' height='7' rx='2'/><path d='M7 7.5h.01M7 16.5h.01'/>",
	"<path d='M4 6h9M17 6h3M4 12h3M11 12h9M4 18h11M19 18h1'/><circle cx='15' cy='6' r='2'/><circle cx='9' cy='12' r='2'/><circle cx='17' cy='18' r='2'/>",
};
const char *kPlay = "<path d='M7 4v16l13-8z'/>";
const char *kCopy = "<rect x='9' y='9' width='12' height='12' rx='2'/><path d='M5 15V5a2 2 0 0 1 2-2h10'/>";
const char *kTrash = "<path d='M4 7h16M10 11v6M14 11v6M6 7l1 13h10l1-13M9 7V4h6v3'/>";
const char *kPlus = "<path d='M12 5v14M5 12h14'/>";

const char *kStyle = R"(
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
)";

QString q(const std::string &s)
{
	return QString::fromStdString(s);
}

/** Choices: what's shown, and the value saved */
using Items = QList<QPair<QString, QString>>;

Items named(const QStringList &list, const QString &none = QString())
{
	Items items;
	if (!none.isNull())
		items << qMakePair(none, QString());
	for (const QString &s : list)
		items << qMakePair(s, s);
	return items;
}

Items instanceItems(const QString &none)
{
	Items items{qMakePair(none, QString())};
	if (Companion *companion = Companion::instance())
		for (const auto &drive : companion->hyperdrives())
			items << qMakePair(q(drive->config.name), q(drive->config.id));
	return items;
}

/** The status of the instance with this id; false when it isn't saved yet */
bool statusOf(const std::string &id, hd::ConnectionStatus &status)
{
	if (Companion *companion = Companion::instance())
		for (const auto &drive : companion->hyperdrives())
			if (drive->config.id == id) {
				status = drive->client->status();
				return true;
			}
	return false;
}

QString dot(const QString &color, const char *glyph = "●")
{
	return QStringLiteral("<span style=\"color:%1\">%2</span>").arg(color, QString::fromUtf8(glyph));
}

/**
 * A combo box that sets a value. An editable one also takes what's typed;
 * a value it doesn't list is kept (a renamed or removed scene...).
 */
QComboBox *choice(const Items &items, const std::string &current, bool editable,
		  const std::function<void(const std::string &)> &set)
{
	QComboBox *combo = new QComboBox();
	combo->setEditable(editable);
	combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	combo->setMinimumContentsLength(4);
	for (const auto &item : items)
		combo->addItem(item.first, item.second);
	int index = combo->findData(q(current));
	if (index < 0 && !current.empty()) {
		combo->addItem(editable ? q(current) : q(current) + QStringLiteral(" ⚠"), q(current));
		index = combo->count() - 1;
	}
	combo->setCurrentIndex(std::max(0, index));
	auto value = [combo]() {
		int i = combo->findText(combo->currentText());
		return (i >= 0 ? combo->itemData(i).toString() : combo->currentText()).toStdString();
	};
	QObject::connect(combo, &QComboBox::currentTextChanged, combo, [value, set]() { set(value()); });
	// What it shows is what's saved
	if (value() != current)
		set(value());
	return combo;
}

QToolButton *tool(const QString &text, const QString &tip, QWidget *parent, const std::function<void()> &onClick)
{
	QToolButton *b = new QToolButton(parent);
	b->setText(text);
	b->setToolTip(tip);
	b->setAutoRaise(true);
	QObject::connect(b, &QToolButton::clicked, parent, onClick);
	return b;
}

QToolButton *iconTool(const char *icon, const char *tipKey, QWidget *parent, const std::function<void()> &onClick)
{
	QToolButton *b = tool(QString(), T(tipKey), parent, onClick);
	b->setIcon(style::icon(icon, parent->palette().color(QPalette::WindowText)));
	return b;
}

QPushButton *push(const char *key, QWidget *parent, const std::function<void()> &onClick, const char *name = nullptr,
		  const char *icon = nullptr)
{
	QPushButton *b = new QPushButton(T(key), parent);
	if (name)
		b->setObjectName(QString::fromLatin1(name));
	if (icon)
		b->setIcon(style::icon(icon, name && !strcmp(name, "hdPrimary")
						     ? QColor(Qt::white)
						     : parent->palette().color(QPalette::Link)));
	QObject::connect(b, &QPushButton::clicked, parent, onClick);
	return b;
}

QLabel *label(const QString &text, const char *name, QWidget *parent)
{
	QLabel *l = new QLabel(text, parent);
	l->setObjectName(QString::fromLatin1(name));
	l->setWordWrap(true);
	return l;
}

QLabel *tag(const QString &text, const char *kind, QWidget *parent)
{
	QLabel *l = label(text, "hdTag", parent);
	l->setWordWrap(false);
	l->setProperty("kind", QString::fromLatin1(kind));
	l->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
	return l;
}

QVBoxLayout *pageLayout(QWidget *page)
{
	QVBoxLayout *layout = new QVBoxLayout(page);
	layout->setContentsMargins(24, 18, 24, 18);
	layout->setSpacing(14);
	return layout;
}

/** The page's title and what it's for; the row's right side takes its buttons */
QHBoxLayout *header(QVBoxLayout *into, QWidget *parent, const char *titleKey, const char *helpKey)
{
	QHBoxLayout *row = new QHBoxLayout();
	QVBoxLayout *titles = new QVBoxLayout();
	titles->setSpacing(2);
	titles->addWidget(label(T(titleKey), "hdTitle", parent));
	titles->addWidget(label(T(helpKey), "hdMuted", parent));
	row->addLayout(titles, 1);
	into->addLayout(row);
	return row;
}

/** A rounded card: a WHEN/ONLY IF/THEN tag (kind) or a title, and what it's for */
QVBoxLayout *card(QVBoxLayout *into, QWidget *parent, const char *titleKey, const char *kind, const char *helpKey)
{
	QFrame *frame = new QFrame(parent);
	frame->setObjectName(QStringLiteral("hdCard"));
	QVBoxLayout *layout = new QVBoxLayout(frame);
	layout->setContentsMargins(14, 12, 14, 14);
	layout->setSpacing(10);
	QBoxLayout *top = kind ? static_cast<QBoxLayout *>(new QHBoxLayout()) : new QVBoxLayout();
	top->setSpacing(kind ? 10 : 2);
	top->addWidget(kind ? tag(T(titleKey).toUpper(), kind, frame) : label(T(titleKey), "hdCardTitle", frame));
	if (helpKey)
		top->addWidget(label(T(helpKey), "hdMuted", frame), 1);
	layout->addLayout(top);
	into->addWidget(frame);
	return layout;
}

/** Puts a row in a list item, sized for it */
void setRow(QListWidget *list, QListWidgetItem *item, QWidget *row)
{
	row->ensurePolished();
	item->setSizeHint(row->sizeHint() + QSize(0, 4));
	list->setItemWidget(item, row);
}

hd::RuleGroup *findGroup(std::vector<hd::RuleGroup> &groups, const std::string &id)
{
	for (hd::RuleGroup &g : groups)
		if (g.id == id)
			return &g;
	return nullptr;
}

QString describe(const hd::Action &a)
{
	QString what = kindText(a.kind);
	if (a.kind == hd::ActionKind::Command) {
		for (const hd::NamedCommand &command : hd::namedCommands())
			if (a.target == command.id)
				return what + QStringLiteral(": ") +
				       T(command.textKey).section(QStringLiteral(": "), -1);
	}
	return a.target.empty() ? what : what + QStringLiteral(": ") + q(a.target).replace('|', QStringLiteral(", "));
}

/** "A set is won → Switch scene: Victory +2" */
QString summary(const hd::Rule &r)
{
	QString then = QStringLiteral("…");
	for (const hd::Action &a : r.actions) {
		if (a.kind != hd::ActionKind::Wait) {
			then = describe(a);
			break;
		}
	}
	int more = static_cast<int>(r.actions.size()) - 1;
	return QStringLiteral("%1 → %2%3")
		.arg(kindText(r.trigger), then, more > 0 ? QStringLiteral("  +%1").arg(more) : QString());
}

} // namespace

void SettingsDialog::showDialog(Page page)
{
	if (!dialog) {
		QWidget *main = static_cast<QWidget *>(obs_frontend_get_main_window());
		dialog = new SettingsDialog(main);
		dialog->setAttribute(Qt::WA_DeleteOnClose);
	}
	dialog->nav_->setCurrentRow(page);
	dialog->show();
	dialog->raise();
	dialog->activateWindow();
}

SettingsDialog::SettingsDialog(QWidget *parent) : QDialog(parent)
{
	setWindowTitle(T("HyperDrive.Settings.Title"));
	// Muted text: the text color, 60% of the way from the background
	QColor text = palette().color(QPalette::WindowText), back = palette().color(QPalette::Window);
	QColor muted((back.red() * 2 + text.red() * 3) / 5, (back.green() * 2 + text.green() * 3) / 5,
		     (back.blue() * 2 + text.blue() * 3) / 5);
	setStyleSheet(QString::fromLatin1(kStyle).replace(QStringLiteral("palette(placeholder-text)"), muted.name()));
	resize(1180, 740);
	QVBoxLayout *layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	QHBoxLayout *body = new QHBoxLayout();
	body->setSpacing(0);

	// The side menu, and every instance's status under it
	QFrame *side = new QFrame(this);
	side->setObjectName(QStringLiteral("hdSide"));
	side->setFixedWidth(210);
	QVBoxLayout *sideLayout = new QVBoxLayout(side);
	sideLayout->setContentsMargins(12, 16, 12, 14);
	sideLayout->setSpacing(10);
	sideLayout->addWidget(new QLabel(QStringLiteral("<b style=\"font-size:14px\">HyperDrive</b><br>") +
						 T("HyperDrive.Settings.Companion"),
					 side));
	nav_ = new QListWidget(side);
	nav_->setObjectName(QStringLiteral("hdNav"));
	nav_->setIconSize(QSize(17, 17));
	const char *pages[] = {"HyperDrive.Settings.Tab.Automation", "HyperDrive.Automation.Activity",
			       "HyperDrive.Settings.Tab.Instances", "HyperDrive.Settings.Tab.General"};
	for (size_t i = 0; i < std::size(pages); i++)
		new QListWidgetItem(style::icon(kNavIcons[i], palette().color(QPalette::WindowText)), T(pages[i]),
				    nav_);
	sideLayout->addWidget(nav_, 1);
	sideLayout->addWidget(label(T("HyperDrive.Settings.Connections").toUpper(), "hdSection", side));
	connections_ = new QLabel(side);
	sideLayout->addWidget(connections_);
	body->addWidget(side);

	pages_ = new QStackedWidget(this);
	pages_->addWidget(buildAutomationPage());
	pages_->addWidget(buildActivityPage());
	pages_->addWidget(buildInstancesPage());
	pages_->addWidget(buildGeneralPage());
	connect(nav_, &QListWidget::currentRowChanged, pages_, &QStackedWidget::setCurrentIndex);
	nav_->setCurrentRow(Automation);
	QVBoxLayout *right = new QVBoxLayout();
	right->setSpacing(0);
	right->addWidget(pages_, 1);
	body->addLayout(right, 1);
	layout->addLayout(body, 1);

	QFrame *footer = new QFrame(this);
	footer->setObjectName(QStringLiteral("hdFooter"));
	QHBoxLayout *footerLayout = new QHBoxLayout(footer);
	footerLayout->setContentsMargins(16, 10, 16, 10);
	unsaved_ = new QLabel(dot(QStringLiteral("#ff8a3d")) + QStringLiteral(" ") + T("HyperDrive.Settings.Unsaved"),
			      footer);
	footerLayout->addWidget(unsaved_);
	footerLayout->addStretch(1);
	QDialogButtonBox *buttons =
		new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Apply | QDialogButtonBox::Cancel, footer);
	connect(buttons, &QDialogButtonBox::accepted, this, [this]() {
		save();
		accept();
	});
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
	connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, &SettingsDialog::save);
	footerLayout->addWidget(buttons);
	right->addWidget(footer);

	QTimer *timer = new QTimer(this);
	connect(timer, &QTimer::timeout, this, [this]() { unsaved_->setVisible(dirty()); });
	timer->start(500);

	if (Companion *companion = Companion::instance()) {
		connect(companion, &Companion::statusChanged, this, &SettingsDialog::refreshStatus);
		connect(companion, &Companion::automationRan, this, [this](const QString &line) {
			log_->insertItem(0, line);
			refreshLastRun();
		});
	}
}

void SettingsDialog::showEvent(QShowEvent *event)
{
	load();
	QDialog::showEvent(event);
}

void SettingsDialog::later(std::function<void()> fn)
{
	QTimer::singleShot(0, this, std::move(fn));
}

// ---------------------------------------------------------------------
// Automation

QWidget *SettingsDialog::buildAutomationPage()
{
	QWidget *page = new QWidget(this);
	QVBoxLayout *layout = pageLayout(page);
	QHBoxLayout *top =
		header(layout, page, "HyperDrive.Settings.Tab.Automation", "HyperDrive.Settings.Automation.Help");
	top->addWidget(tool(T("HyperDrive.Automation.Import"), T("HyperDrive.Automation.Import.Tip"), page,
			    [this]() { importRules(); }));
	top->addWidget(tool(T("HyperDrive.Automation.Export"), T("HyperDrive.Automation.Export.Tip"), page,
			    [this]() { exportRules(); }));
	top->addSpacing(12);
	top->addWidget(new QLabel(T("HyperDrive.Settings.AutomationEnabled"), page));
	automationEnabled_ = new style::Switch(page);
	automationEnabled_->setToolTip(T("HyperDrive.Settings.AutomationEnabled"));
	connect(automationEnabled_, &QAbstractButton::toggled, this, [this](bool on) {
		working_.automationEnabled = on;
		refreshRules();
	});
	top->addWidget(automationEnabled_);

	// The groups: a chip each, and the one picked's name and switch
	QHBoxLayout *groups = new QHBoxLayout();
	chips_ = new QHBoxLayout();
	groups->addLayout(chips_);
	chipGroup_ = new QButtonGroup(this);
	QPushButton *addGroup = push(
		"HyperDrive.Automation.AddGroup", page,
		[this]() {
			std::string id = "g" + std::to_string(QDateTime::currentMSecsSinceEpoch());
			working_.groups.push_back({id, T("HyperDrive.Automation.NewGroup").toStdString(), true});
			allGroups_ = false;
			group_ = id;
			refreshGroups();
			groupName_->setFocus();
			groupName_->selectAll();
		},
		"hdChip", kPlus);
	groups->addWidget(addGroup);
	groups->addStretch(1);
	groupBar_ = new QWidget(page);
	QHBoxLayout *bar = new QHBoxLayout(groupBar_);
	bar->setContentsMargins(0, 0, 0, 0);
	groupName_ = new QLineEdit(groupBar_);
	groupName_->setPlaceholderText(T("HyperDrive.Automation.GroupName"));
	groupName_->setMaximumWidth(200);
	connect(groupName_, &QLineEdit::textEdited, this, [this](const QString &text) {
		if (hd::RuleGroup *g = findGroup(working_.groups, group_))
			g->name = text.toStdString();
		refreshGroups();
	});
	bar->addWidget(groupName_);
	groupEnabled_ = new style::Switch(groupBar_);
	groupEnabled_->setToolTip(T("HyperDrive.Automation.Groups.Tip"));
	connect(groupEnabled_, &QAbstractButton::toggled, this, [this](bool on) {
		if (hd::RuleGroup *g = findGroup(working_.groups, group_))
			g->enabled = on;
		refreshGroups();
	});
	bar->addWidget(groupEnabled_);
	bar->addWidget(iconTool(kTrash, "HyperDrive.Automation.RemoveGroup", groupBar_, [this]() {
		// Its rules stay, without a group
		for (hd::Rule &r : working_.rules)
			if (r.group == group_)
				r.group.clear();
		auto &groups = working_.groups;
		groups.erase(std::remove_if(groups.begin(), groups.end(),
					    [this](const hd::RuleGroup &g) { return g.id == group_; }),
			     groups.end());
		allGroups_ = true;
		later([this]() { refreshGroups(); });
	}));
	groups->addWidget(groupBar_);
	layout->addLayout(groups);

	QSplitter *split = new QSplitter(page);
	split->setChildrenCollapsible(false);

	// The rules
	QWidget *rulesColumn = new QWidget(split);
	QVBoxLayout *rulesLayout = new QVBoxLayout(rulesColumn);
	rulesLayout->setContentsMargins(0, 0, 8, 0);
	QHBoxLayout *rulesTop = new QHBoxLayout();
	QLabel *rulesTitle = label(T("HyperDrive.Automation.Rules").toUpper(), "hdSection", rulesColumn);
	rulesTitle->setWordWrap(false);
	rulesTop->addWidget(rulesTitle, 1);
	rulesTop->addWidget(
		tool(QStringLiteral("▲"), T("HyperDrive.Settings.Up"), rulesColumn, [this]() { moveRule(-1); }));
	rulesTop->addWidget(
		tool(QStringLiteral("▼"), T("HyperDrive.Settings.Down"), rulesColumn, [this]() { moveRule(1); }));
	rulesTop->addWidget(push(
		"HyperDrive.Automation.NewRule", rulesColumn,
		[this]() {
			hd::Rule r;
			r.group = allGroups_ ? "" : group_;
			r.actions.push_back({hd::ActionKind::SwitchScene, "", ""});
			working_.rules.push_back(r);
			current_ = static_cast<int>(working_.rules.size()) - 1;
			refreshGroups();
		},
		"hdPrimary", kPlus));
	rulesLayout->addLayout(rulesTop);
	rules_ = new QListWidget(rulesColumn);
	rules_->setObjectName(QStringLiteral("hdList"));
	rulesLayout->addWidget(rules_, 1);
	connect(rules_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
		if (!item || item->data(Qt::UserRole).toInt() == current_)
			return;
		current_ = item->data(Qt::UserRole).toInt();
		later([this]() { buildEditor(); });
	});
	lastRun_ = label(QString(), "hdMuted", rulesColumn);
	connect(lastRun_, &QLabel::linkActivated, this, [this]() { nav_->setCurrentRow(Activity); });
	rulesLayout->addWidget(lastRun_);

	editor_ = new QScrollArea(split);
	editor_->setWidgetResizable(true);
	editor_->setFrameShape(QFrame::NoFrame);
	editor_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	split->addWidget(rulesColumn);
	split->addWidget(editor_);
	split->setSizes({290, 710});
	split->setStretchFactor(1, 1);
	layout->addWidget(split, 1);
	return page;
}

hd::Rule *SettingsDialog::rule()
{
	return current_ >= 0 && static_cast<size_t>(current_) < working_.rules.size()
		       ? &working_.rules[static_cast<size_t>(current_)]
		       : nullptr;
}

void SettingsDialog::refreshGroups()
{
	if (!allGroups_ && !findGroup(working_.groups, group_))
		allGroups_ = true;
	for (QAbstractButton *b : chipGroup_->buttons()) {
		chipGroup_->removeButton(b);
		b->deleteLater();
	}
	auto chip = [this](const QString &name, const std::string &id, bool all, bool off) {
		long count = std::count_if(working_.rules.begin(), working_.rules.end(),
					   [&](const hd::Rule &r) { return all || r.group == id; });
		QPushButton *b = new QPushButton(
			QStringLiteral("%1  %2%3")
				.arg(name)
				.arg(count)
				.arg(off ? QStringLiteral(" · ") + T("HyperDrive.Automation.Off") : QString()));
		b->setObjectName(QStringLiteral("hdChip"));
		b->setCheckable(true);
		b->setChecked(all ? allGroups_ : !allGroups_ && id == group_);
		b->setProperty("off", off);
		chipGroup_->addButton(b);
		chips_->addWidget(b);
		connect(b, &QPushButton::clicked, this, [this, id, all]() {
			allGroups_ = all;
			group_ = id;
			later([this]() { refreshGroups(); });
		});
	};
	chip(T("HyperDrive.Automation.AllRules"), "", true, false);
	for (const hd::RuleGroup &g : working_.groups)
		chip(q(g.name), g.id, false, !g.enabled);

	hd::RuleGroup *g = allGroups_ ? nullptr : findGroup(working_.groups, group_);
	groupBar_->setVisible(g);
	if (g) {
		if (groupName_->text() != q(g->name))
			groupName_->setText(q(g->name));
		QSignalBlocker block(groupEnabled_);
		groupEnabled_->setChecked(g->enabled);
	}
	refreshRules();
}

QWidget *SettingsDialog::ruleRow(size_t i)
{
	const hd::Rule &r = working_.rules[i];
	const hd::RuleGroup *g = findGroup(working_.groups, r.group);
	QString off = !r.enabled                    ? T("HyperDrive.Automation.Off")
		      : g && !g->enabled            ? T("HyperDrive.Automation.GroupOff")
		      : !working_.automationEnabled ? T("HyperDrive.Automation.Paused")
						    : QString();
	// In the list from the start, so it's styled when it's measured
	QWidget *row = new QWidget(rules_);
	QHBoxLayout *layout = new QHBoxLayout(row);
	layout->setContentsMargins(10, 9, 10, 9);
	QVBoxLayout *text = new QVBoxLayout();
	text->setSpacing(3);
	QHBoxLayout *title = new QHBoxLayout();
	QLabel *name = label(r.name.empty() ? kindText(r.trigger) : q(r.name), "hdRuleTitle", row);
	QLabel *what = label(summary(r), "hdMuted", row);
	for (QLabel *l : {name, what}) {
		l->setWordWrap(false);
		l->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
		l->setProperty("dim", !off.isEmpty());
	}
	title->addWidget(name, 1);
	if (!off.isEmpty())
		title->addWidget(tag(off, "off", row));
	text->addLayout(title);
	text->addWidget(what);
	layout->addLayout(text, 1);
	style::Switch *on = new style::Switch(row);
	on->setChecked(r.enabled);
	on->setToolTip(T("HyperDrive.Automation.RuleOn"));
	connect(on, &QAbstractButton::toggled, this, [this, i](bool enabled) {
		working_.rules[i].enabled = enabled;
		later([this, i]() { refreshRuleItem(i); });
	});
	layout->addWidget(on);
	return row;
}

void SettingsDialog::refreshRules()
{
	{
		QSignalBlocker block(rules_);
		rules_->clear();
		int first = -1;
		bool currentShown = false;
		for (size_t i = 0; i < working_.rules.size(); i++) {
			if (!allGroups_ && working_.rules[i].group != group_)
				continue;
			QListWidgetItem *item = new QListWidgetItem(rules_);
			item->setData(Qt::UserRole, static_cast<int>(i));
			setRow(rules_, item, ruleRow(i));
			if (first < 0)
				first = static_cast<int>(i);
			if (static_cast<int>(i) == current_) {
				rules_->setCurrentItem(item);
				currentShown = true;
			}
		}
		if (!currentShown) {
			current_ = first;
			if (rules_->count() > 0)
				rules_->setCurrentRow(0);
		}
	}
	buildEditor();
}

void SettingsDialog::refreshRuleItem(size_t i)
{
	for (int row = 0; row < rules_->count(); row++) {
		QListWidgetItem *item = rules_->item(row);
		if (item->data(Qt::UserRole).toInt() == static_cast<int>(i) && i < working_.rules.size())
			setRow(rules_, item, ruleRow(i));
	}
}

void SettingsDialog::moveRule(int delta)
{
	int target = current_ + delta;
	if (!rule() || target < 0 || static_cast<size_t>(target) >= working_.rules.size())
		return;
	std::swap(working_.rules[static_cast<size_t>(current_)], working_.rules[static_cast<size_t>(target)]);
	current_ = target;
	refreshRules();
}

void SettingsDialog::refreshLastRun()
{
	Companion *companion = Companion::instance();
	lastRun_->setText(
		(!companion || companion->automationLog().isEmpty()
			 ? T("HyperDrive.Automation.NoActivity")
			 : T("HyperDrive.Automation.LastRan").arg(companion->automationLog().last().toHtmlEscaped())) +
		QStringLiteral(" &nbsp;<a href=\"#\">%1</a>").arg(T("HyperDrive.Automation.SeeActivity")));
}

void SettingsDialog::buildEditor()
{
	using K = hd::ActionKind;
	using C = hd::ConditionKind;

	QWidget *page = new QWidget();
	QVBoxLayout *layout = new QVBoxLayout(page);
	layout->setContentsMargins(16, 0, 4, 12);
	layout->setSpacing(14);
	hd::Rule *r = rule();
	if (!r) {
		layout->addWidget(label(T("HyperDrive.Automation.NoRule"), "hdMuted", page));
		layout->addStretch(1);
		editor_->setWidget(page);
		return;
	}
	size_t index = static_cast<size_t>(current_);
	auto edited = [this, index]() {
		refreshRuleItem(index);
	};

	// The name, and what to do with the rule
	QHBoxLayout *top = new QHBoxLayout();
	QLineEdit *name = new QLineEdit(q(r->name), page);
	name->setObjectName(QStringLiteral("hdRuleName"));
	name->setPlaceholderText(kindText(r->trigger));
	connect(name, &QLineEdit::textEdited, this, [this, edited](const QString &text) {
		rule()->name = text.toStdString();
		edited();
	});
	top->addWidget(name, 1);
	QPushButton *test = push("HyperDrive.Automation.Test", page, [this]() {
		if (Companion *companion = Companion::instance())
			companion->testRule(*rule());
	});
	test->setIcon(style::icon(kPlay, QColor(0x3d, 0xd6, 0x8c)));
	top->addWidget(test);
	top->addWidget(iconTool(kCopy, "HyperDrive.Automation.Duplicate", page, [this]() {
		hd::Rule copy = *rule();
		copy.name = T("HyperDrive.Automation.Copy")
				    .arg(q(copy.name.empty() ? "" : copy.name))
				    .trimmed()
				    .toStdString();
		working_.rules.insert(working_.rules.begin() + current_ + 1, copy);
		current_++;
		later([this]() { refreshGroups(); });
	}));
	top->addWidget(iconTool(kTrash, "HyperDrive.Automation.Delete", page, [this]() {
		working_.rules.erase(working_.rules.begin() + current_);
		current_ = std::min(current_, static_cast<int>(working_.rules.size()) - 1);
		later([this]() { refreshGroups(); });
	}));
	layout->addLayout(top);
	QHBoxLayout *groupRow = new QHBoxLayout();
	groupRow->addWidget(label(T("HyperDrive.Automation.InGroup"), "hdMuted", page));
	Items groups{qMakePair(T("HyperDrive.Automation.NoGroup"), QString())};
	for (const hd::RuleGroup &g : working_.groups)
		groups << qMakePair(q(g.name), q(g.id));
	QComboBox *group = choice(groups, r->group, false, [this](const std::string &v) {
		if (rule()->group != v) {
			rule()->group = v;
			later([this]() { refreshGroups(); });
		}
	});
	group->setMinimumContentsLength(14);
	groupRow->addWidget(group);
	groupRow->addStretch(1);
	layout->addLayout(groupRow);

	// When
	QVBoxLayout *when = card(layout, page, "HyperDrive.Automation.When", "when", "HyperDrive.Automation.When.Help");
	Items triggers;
	for (int k = 0; k < static_cast<int>(hd::TriggerKind::Count); k++)
		triggers << qMakePair(kindText(hd::TriggerKind(k)), QString(hd::idOf(hd::TriggerKind(k))));
	QComboBox *trigger = choice(triggers, hd::idOf(r->trigger), false, [this](const std::string &v) {
		hd::TriggerKind kind;
		if (hd::parseId(v, kind) && kind != rule()->trigger) {
			rule()->trigger = kind;
			rule()->param.clear();
			later([this]() { refreshRules(); });
		}
	});
	trigger->setObjectName(QStringLiteral("hdBig"));
	when->addWidget(trigger);
	QGridLayout *fields = new QGridLayout();
	fields->setHorizontalSpacing(10);
	when->addLayout(fields);
	int fieldCount = 0;
	auto field = [&](const QString &text, QWidget *widget) {
		QVBoxLayout *f = new QVBoxLayout();
		f->setSpacing(4);
		f->addWidget(label(text, "hdMuted", page));
		f->addWidget(widget);
		fields->addLayout(f, fieldCount / 2, fieldCount % 2);
		fieldCount++;
	};
	field(T("HyperDrive.Instance"), choice(instanceItems(T("HyperDrive.Automation.AnyInstance")), r->instance,
					       false, [this](const std::string &v) { rule()->instance = v; }));
	if (hd::triggerHasScoreboard(r->trigger)) {
		Items boards{qMakePair(T("HyperDrive.Settings.AnyScoreboard"), QStringLiteral("0"))};
		for (int n = 1; n <= std::max(4, r->scoreboard); n++)
			boards << qMakePair(QString::number(n), QString::number(n));
		field(T("HyperDrive.Settings.Scoreboard"),
		      choice(boards, std::to_string(r->scoreboard), false,
			     [this](const std::string &v) { rule()->scoreboard = std::atoi(v.c_str()); }));
	}
	auto setParam = [this, edited](const std::string &v) {
		rule()->param = v;
		edited();
	};
	switch (r->trigger) {
	case hd::TriggerKind::SceneLive:
		field(T("HyperDrive.Settings.Scene"),
		      choice(named(scenes_, T("HyperDrive.Settings.AnyScene")), r->param, true, setParam));
		break;
	case hd::TriggerKind::Hotkey: {
		Items keys{qMakePair(T("HyperDrive.Automation.AnyHotkey"), QString())};
		for (int n = 1; n <= 10; n++)
			keys << qMakePair(T("HyperDrive.Hotkey.Automation").arg(n), QString::number(n));
		field(T("HyperDrive.Automation.Hotkey"), choice(keys, r->param, false, setParam));
		break;
	}
	case hd::TriggerKind::Timer:
		if (r->param.empty())
			r->param = "10";
		field(T("HyperDrive.Automation.Minutes"),
		      choice(named({"1", "5", "10", "15", "30", "60"}), r->param, true, setParam));
		break;
	case hd::TriggerKind::BracketFocusChanged:
		field(T("HyperDrive.Layout.Channel"),
		      choice(named(channels_, T("HyperDrive.Automation.AnyChannel")), r->param, true, setParam));
		break;
	case hd::TriggerKind::GameChanged:
		field(T("HyperDrive.Automation.Game"),
		      choice(Items{qMakePair(T("HyperDrive.Automation.AnyGame"), QString())} + games_, r->param, false,
			     setParam));
		break;
	default:
		break;
	}

	// Only if
	QVBoxLayout *onlyIf =
		card(layout, page, "HyperDrive.Automation.OnlyIf", "if", "HyperDrive.Automation.OnlyIf.Help");
	Items conditionKinds;
	for (int k = 0; k < static_cast<int>(C::Count); k++)
		conditionKinds << qMakePair(kindText(C(k)), QString(hd::idOf(C(k))));
	for (size_t i = 0; i < r->conditions.size(); i++) {
		const hd::Condition &c = r->conditions[i];
		QHBoxLayout *row = new QHBoxLayout();
		row->addWidget(choice(conditionKinds, hd::idOf(c.kind), false,
				      [this, i](const std::string &v) {
					      hd::Condition &c = rule()->conditions[i];
					      C kind;
					      if (hd::parseId(v, kind) && kind != c.kind) {
						      c = {kind, ""};
						      later([this]() { buildEditor(); });
					      }
				      }),
			       1);
		auto set = [this, i](const std::string &v) {
			rule()->conditions[i].value = v;
		};
		switch (c.kind) {
		case C::SceneIs:
		case C::SceneIsNot:
			row->addWidget(choice(named(scenes_), c.value, true, set), 1);
			break;
		case C::BestOf:
			row->addWidget(choice(named({"1", "3", "5", "7"}), c.value, true, set), 1);
			break;
		case C::TeamHasGames:
			row->addWidget(choice(named({"0", "1", "2", "3", "4"}), c.value, true, set), 1);
			break;
		case C::RoundContains:
			row->addWidget(choice(named({"Grand Final", "Final", "Top 8"}), c.value, true, set), 1);
			break;
		case C::InstanceConnected:
			row->addWidget(
				choice(instanceItems(T("HyperDrive.Instance.Default")).mid(1), c.value, false, set), 1);
			break;
		case C::GameIs:
		case C::GameIsNot:
			row->addWidget(choice(games_, c.value, true, set), 1);
			break;
		default:
			row->addStretch(1);
			break;
		}
		row->addWidget(tool(QStringLiteral("✕"), T("HyperDrive.Settings.Remove"), page, [this, i]() {
			rule()->conditions.erase(rule()->conditions.begin() + static_cast<long>(i));
			later([this]() { buildEditor(); });
		}));
		onlyIf->addLayout(row);
	}
	if (r->conditions.empty())
		onlyIf->addWidget(label(T("HyperDrive.Automation.NoConditions"), "hdMuted", page));
	onlyIf->addWidget(push(
				  "HyperDrive.Automation.AddCondition", page,
				  [this]() {
					  rule()->conditions.push_back({});
					  later([this]() { buildEditor(); });
				  },
				  "hdLink", kPlus),
			  0, Qt::AlignLeft);

	// Then
	QVBoxLayout *then = card(layout, page, "HyperDrive.Automation.Then", "then", "HyperDrive.Automation.Then.Help");
	Items actionKinds;
	for (int k = 0; k < static_cast<int>(K::Count); k++)
		actionKinds << qMakePair(kindText(K(k)), QString(hd::idOf(K(k))));
	Items commands;
	for (const hd::NamedCommand &command : hd::namedCommands())
		commands << qMakePair(T(command.textKey).section(QStringLiteral(": "), -1), QString(command.id));
	Items boards{qMakePair(T("HyperDrive.Automation.EventScoreboard"), QString())};
	for (int n = 1; n <= 4; n++)
		boards << qMakePair(T("HyperDrive.Dock.ScoreboardN").arg(n), QString::number(n));
	for (size_t i = 0; i < r->actions.size(); i++) {
		const hd::Action &a = r->actions[i];
		QHBoxLayout *row = new QHBoxLayout();
		QLabel *step = label(QString::number(i + 1), "hdStep", page);
		step->setFixedSize(22, 22);
		step->setAlignment(Qt::AlignCenter);
		row->addWidget(step, 0, Qt::AlignTop);
		row->addWidget(choice(actionKinds, hd::idOf(a.kind), false,
				      [this, i](const std::string &v) {
					      hd::Action &a = rule()->actions[i];
					      K kind;
					      if (hd::parseId(v, kind) && kind != a.kind) {
						      a = {kind, "", kind == K::Wait ? "1000" : ""};
						      later([this]() { buildEditor(); });
					      }
				      }),
			       1);
		auto target = [this, i, edited](const std::string &v) {
			rule()->actions[i].target = v;
			edited();
		};
		auto value = [this, i](const std::string &v) {
			rule()->actions[i].value = v;
		};
		switch (a.kind) {
		case K::SwitchScene:
			row->addWidget(choice(named(scenes_), a.target, true, target), 2);
			break;
		case K::ShowLayouts:
		case K::HideLayouts: {
			// One target, or several joined by '|'
			QVBoxLayout *list = new QVBoxLayout();
			QStringList parts = q(a.target).split('|');
			for (int p = 0; p < parts.size(); p++)
				list->addWidget(choice(named(displayTargets_), parts[p].toStdString(), true,
						       [this, i, p, edited](const std::string &v) {
							       QStringList all =
								       q(rule()->actions[i].target).split('|');
							       all[p] = q(v);
							       rule()->actions[i].target = all.join('|').toStdString();
							       edited();
						       }));
			row->addLayout(list, 2);
			row->addWidget(tool(QStringLiteral("+"), T("HyperDrive.Automation.AddTarget"), page,
					    [this, i]() {
						    rule()->actions[i].target += "|all";
						    later([this]() { buildEditor(); });
					    }),
				       0, Qt::AlignTop);
			if (parts.size() > 1)
				row->addWidget(tool(QStringLiteral("−"), T("HyperDrive.Automation.RemoveTarget"), page,
						    [this, i]() {
							    std::string &t = rule()->actions[i].target;
							    t.erase(t.rfind('|'));
							    later([this]() { buildEditor(); });
						    }),
					       0, Qt::AlignTop);
			break;
		}
		case K::ShowSource:
		case K::HideSource:
			row->addWidget(choice(named(sources_), a.target, true, target), 1);
			row->addWidget(choice(named(scenes_, T("HyperDrive.Automation.ProgramScene")), a.value, true,
					      value),
				       1);
			break;
		case K::ToggleFilter: {
			row->addWidget(choice(named(sources_), a.target, true, target), 1);
			QComboBox *filter = choice({}, a.value, true, value);
			filter->lineEdit()->setPlaceholderText(T("HyperDrive.Automation.Filter"));
			row->addWidget(filter, 1);
			break;
		}
		case K::Command:
			row->addWidget(choice(commands, a.target, false, target), 1);
			row->addWidget(choice(boards, a.value, false, value), 1);
			break;
		case K::Wait: {
			QDoubleSpinBox *seconds = new QDoubleSpinBox(page);
			seconds->setRange(0, 600);
			seconds->setDecimals(1);
			seconds->setSingleStep(0.5);
			seconds->setSuffix(QStringLiteral(" s"));
			seconds->setValue(std::atoi(a.value.c_str()) / 1000.0);
			connect(seconds, &QDoubleSpinBox::valueChanged, this, [this, i](double v) {
				rule()->actions[i].value = std::to_string(static_cast<int>(v * 1000 + 0.5));
			});
			row->addWidget(seconds, 2);
			break;
		}
		default:
			row->addStretch(2);
			break;
		}
		auto move = [this, i, edited](int delta) {
			auto &actions = rule()->actions;
			size_t target = i + static_cast<size_t>(delta);
			if (target < actions.size()) {
				std::swap(actions[i], actions[target]);
				later([this, edited]() {
					edited();
					buildEditor();
				});
			}
		};
		row->addWidget(tool(QStringLiteral("▲"), T("HyperDrive.Settings.Up"), page, [move]() { move(-1); }), 0,
			       Qt::AlignTop);
		row->addWidget(tool(QStringLiteral("▼"), T("HyperDrive.Settings.Down"), page, [move]() { move(1); }), 0,
			       Qt::AlignTop);
		row->addWidget(tool(QStringLiteral("✕"), T("HyperDrive.Settings.Remove"), page,
				    [this, i, edited]() {
					    rule()->actions.erase(rule()->actions.begin() + static_cast<long>(i));
					    later([this, edited]() {
						    edited();
						    buildEditor();
					    });
				    }),
			       0, Qt::AlignTop);
		then->addLayout(row);
	}
	then->addWidget(push(
				"HyperDrive.Automation.AddAction", page,
				[this, edited]() {
					rule()->actions.push_back({});
					later([this, edited]() {
						edited();
						buildEditor();
					});
				},
				"hdLink", kPlus),
			0, Qt::AlignLeft);

	layout->addStretch(1);
	editor_->setWidget(page);
}

void SettingsDialog::exportRules()
{
	QString path = QFileDialog::getSaveFileName(this, T("HyperDrive.Automation.Export.Tip"),
						    QStringLiteral("hyperdrive-rules.json"),
						    QStringLiteral("JSON (*.json)"));
	if (path.isEmpty())
		return;
	// The group shown, or everything
	hd::CollectionConfig part;
	for (const hd::RuleGroup &g : working_.groups)
		if (allGroups_ || g.id == group_)
			part.groups.push_back(g);
	for (const hd::Rule &r : working_.rules)
		if (allGroups_ || r.group == group_)
			part.rules.push_back(r);
	QFile file(path);
	if (file.open(QIODevice::WriteOnly))
		file.write(QByteArray::fromStdString(hd::toJson(part)["automation"].dump(2)));
}

void SettingsDialog::importRules()
{
	QString path = QFileDialog::getOpenFileName(this, T("HyperDrive.Automation.Import.Tip"), QString(),
						    QStringLiteral("JSON (*.json)"));
	QFile file(path);
	if (path.isEmpty() || !file.open(QIODevice::ReadOnly))
		return;
	nlohmann::json automation = nlohmann::json::parse(file.readAll().toStdString(), nullptr, false);
	hd::CollectionConfig part = hd::collectionConfigFromJson({{"automation", automation}});
	for (const hd::RuleGroup &g : part.groups)
		if (!findGroup(working_.groups, g.id))
			working_.groups.push_back(g);
	working_.rules.insert(working_.rules.end(), part.rules.begin(), part.rules.end());
	refreshGroups();
}

// ---------------------------------------------------------------------
// Activity

QWidget *SettingsDialog::buildActivityPage()
{
	QWidget *page = new QWidget(this);
	QVBoxLayout *layout = pageLayout(page);
	QHBoxLayout *top =
		header(layout, page, "HyperDrive.Automation.Activity", "HyperDrive.Automation.Activity.Help");
	top->addWidget(push("HyperDrive.Automation.Clear", page, [this]() {
		if (Companion *companion = Companion::instance())
			companion->clearAutomationLog();
		log_->clear();
		refreshLastRun();
	}));
	log_ = new QListWidget(page);
	log_->setWordWrap(true);
	log_->setSpacing(4);
	layout->addWidget(log_, 1);
	return page;
}

// ---------------------------------------------------------------------
// Instances

QWidget *SettingsDialog::buildInstancesPage()
{
	QWidget *page = new QWidget(this);
	QVBoxLayout *layout = pageLayout(page);
	QHBoxLayout *top =
		header(layout, page, "HyperDrive.Settings.Tab.Instances", "HyperDrive.Settings.Instances.Help");
	top->addWidget(push(
		"HyperDrive.Settings.AddInstance", page,
		[this]() {
			size_t n = instances_.size();
			instances_.push_back({"", T("HyperDrive.Settings.NewInstance").arg(n + 1).toStdString(),
					      "localhost", 5500, kTagColors[n % std::size(kTagColors)]});
			instance_ = static_cast<int>(n);
			refreshInstances();
			showInstance();
			instanceName_->setFocus();
			instanceName_->selectAll();
		},
		"hdPrimary", kPlus));

	QHBoxLayout *split = new QHBoxLayout();
	split->setSpacing(24);
	instanceList_ = new QListWidget(page);
	instanceList_->setObjectName(QStringLiteral("hdList"));
	instanceList_->setFixedWidth(330);
	connect(instanceList_, &QListWidget::currentRowChanged, this, [this](int row) {
		if (row >= 0) {
			instance_ = row;
			showInstance();
		}
	});
	split->addWidget(instanceList_);

	QWidget *details = new QWidget(page);
	details->setMaximumWidth(560);
	QVBoxLayout *form = new QVBoxLayout(details);
	form->setContentsMargins(0, 0, 0, 0);
	form->setSpacing(6);
	QFrame *statusCard = new QFrame(details);
	statusCard->setObjectName(QStringLiteral("hdCard"));
	QHBoxLayout *statusLayout = new QHBoxLayout(statusCard);
	statusLayout->setContentsMargins(14, 12, 14, 12);
	statusLayout->setSpacing(12);
	instanceDot_ = new QLabel(statusCard);
	statusLayout->addWidget(instanceDot_);
	QVBoxLayout *statusText = new QVBoxLayout();
	statusText->setSpacing(2);
	instanceStatus_ = label(QString(), "hdCardTitle", statusCard);
	instanceDetail_ = label(QString(), "hdMuted", statusCard);
	statusText->addWidget(instanceStatus_);
	statusText->addWidget(instanceDetail_);
	statusLayout->addLayout(statusText, 1);
	form->addWidget(statusCard);
	form->addSpacing(12);

	form->addWidget(label(T("HyperDrive.Settings.Name"), "hdCardTitle", details));
	instanceName_ = new QLineEdit(details);
	connect(instanceName_, &QLineEdit::textEdited, this, [this](const QString &text) {
		if (hd::InstanceConfig *c = instance())
			c->name = text.toStdString();
		refreshInstances();
	});
	form->addWidget(instanceName_);
	form->addSpacing(10);
	form->addWidget(label(T("HyperDrive.Settings.Address"), "hdCardTitle", details));
	instanceAddress_ = new QLineEdit(details);
	instanceAddress_->setPlaceholderText(QStringLiteral("localhost:5500"));
	connect(instanceAddress_, &QLineEdit::textEdited, this, [this](const QString &text) {
		if (hd::InstanceConfig *c = instance()) {
			hd::Address address = hd::parseAddress(text.trimmed().toStdString(), 5500);
			c->host = address.host;
			c->port = address.port;
		}
		refreshInstances();
	});
	form->addWidget(instanceAddress_);
	form->addWidget(label(T("HyperDrive.Settings.Host.Help"), "hdMuted", details));
	form->addSpacing(10);

	form->addWidget(label(T("HyperDrive.Settings.Color"), "hdCardTitle", details));
	QHBoxLayout *colors = new QHBoxLayout();
	auto setColor = [this](const QString &color) {
		if (hd::InstanceConfig *c = instance())
			c->color = color.toStdString();
		refreshInstances();
		showInstance();
	};
	for (const char *color : kTagColors) {
		QToolButton *swatch = tool(QString(), QString(), details,
					   [setColor, color]() { setColor(QString::fromLatin1(color)); });
		swatch->setObjectName(QStringLiteral("hdSwatch"));
		swatch->setProperty("hdColor", QString::fromLatin1(color));
		swatch->setCheckable(true);
		swatch->setIcon(style::swatch(QString::fromLatin1(color), 24));
		swatch->setIconSize(QSize(24, 24));
		swatches_ << swatch;
		colors->addWidget(swatch);
	}
	colors->addWidget(
		tool(T("HyperDrive.Settings.CustomColor"), T("HyperDrive.Settings.Color"), details, [this, setColor]() {
			QColor c = QColorDialog::getColor(QColor(q(instance()->color)), this,
							  T("HyperDrive.Settings.Color"));
			if (c.isValid())
				setColor(c.name());
		}));
	colors->addStretch(1);
	form->addLayout(colors);
	form->addSpacing(16);

	QHBoxLayout *actions = new QHBoxLayout();
	makeDefault_ = push("HyperDrive.Settings.MakeDefault", details, [this]() {
		auto at = instances_.begin() + instance_;
		std::rotate(instances_.begin(), at, at + 1);
		instance_ = 0;
		refreshInstances();
		showInstance();
	});
	actions->addWidget(makeDefault_);
	actions->addStretch(1);
	removeInstance_ = push("HyperDrive.Settings.RemoveInstance", details, [this]() {
		if (instances_.size() < 2)
			return;
		instances_.erase(instances_.begin() + instance_);
		instance_ = std::min(instance_, static_cast<int>(instances_.size()) - 1);
		refreshInstances();
		showInstance();
	});
	actions->addWidget(removeInstance_);
	form->addLayout(actions);
	form->addStretch(1);
	split->addWidget(details, 1);
	layout->addLayout(split, 1);
	return page;
}

hd::InstanceConfig *SettingsDialog::instance()
{
	return instance_ >= 0 && static_cast<size_t>(instance_) < instances_.size()
		       ? &instances_[static_cast<size_t>(instance_)]
		       : nullptr;
}

void SettingsDialog::refreshInstances()
{
	QSignalBlocker block(instanceList_);
	instanceList_->clear();
	for (size_t i = 0; i < instances_.size(); i++) {
		const hd::InstanceConfig &c = instances_[i];
		QWidget *row = new QWidget(instanceList_);
		QHBoxLayout *layout = new QHBoxLayout(row);
		layout->setContentsMargins(10, 8, 10, 8);
		layout->setSpacing(10);
		QLabel *swatch = new QLabel(row);
		swatch->setPixmap(style::swatch(q(c.color), 14).pixmap(14, 14));
		layout->addWidget(swatch);
		QVBoxLayout *text = new QVBoxLayout();
		text->setSpacing(2);
		QHBoxLayout *title = new QHBoxLayout();
		QLabel *name = label(q(c.name), "hdRuleTitle", row);
		name->setWordWrap(false);
		title->addWidget(name);
		if (i == 0)
			title->addWidget(tag(T("HyperDrive.Settings.Default").toUpper(), "default", row));
		title->addStretch(1);
		text->addLayout(title);
		text->addWidget(label(q(c.host) + ":" + QString::number(c.port), "hdMuted", row));
		layout->addLayout(text, 1);
		hd::ConnectionStatus status;
		bool saved = statusOf(c.id, status);
		const char *key = !saved                                       ? "HyperDrive.Settings.NotSaved"
				  : status == hd::ConnectionStatus::Connected  ? "HyperDrive.Settings.Online"
				  : status == hd::ConnectionStatus::Connecting ? "HyperDrive.Settings.Connecting"
									       : "HyperDrive.Settings.Offline";
		layout->addWidget(new QLabel((saved ? dot(style::statusColor(status)) : QStringLiteral("○")) +
						     QStringLiteral(" ") + T(key),
					     row));
		setRow(instanceList_, new QListWidgetItem(instanceList_), row);
	}
	instanceList_->setCurrentRow(instance_);
}

void SettingsDialog::showInstance()
{
	hd::InstanceConfig *c = instance();
	if (!c)
		return;
	auto setText = [](QLineEdit *edit, const QString &text) {
		if (edit->text() != text)
			edit->setText(text);
	};
	QString address = q(c->host) + ":" + QString::number(c->port);
	// Not while it's typed in
	if (!instanceName_->hasFocus())
		setText(instanceName_, q(c->name));
	if (!instanceAddress_->hasFocus())
		setText(instanceAddress_, address);
	hd::ConnectionStatus status;
	bool saved = statusOf(c->id, status);
	instanceDot_->setText(saved ? dot(style::statusColor(status)) : QStringLiteral("○"));
	instanceStatus_->setText(saved ? style::statusText(status).arg(address.toHtmlEscaped())
				       : T("HyperDrive.Settings.NotSaved"));
	instanceDetail_->setText(instance_ == 0 ? T("HyperDrive.Settings.Default.Help")
						: T("HyperDrive.Settings.Other.Help"));
	for (QToolButton *swatch : swatches_)
		swatch->setChecked(swatch->property("hdColor").toString().compare(q(c->color), Qt::CaseInsensitive) ==
				   0);
	makeDefault_->setEnabled(instance_ > 0);
	removeInstance_->setEnabled(instances_.size() > 1);
}

void SettingsDialog::refreshStatus()
{
	Companion *companion = Companion::instance();
	if (!companion || !instanceList_)
		return;
	refreshInstances();
	showInstance();
	QStringList lines;
	for (const auto &drive : companion->hyperdrives())
		lines << dot(style::statusColor(drive->client->status())) + QStringLiteral("&nbsp;") +
				 dot(q(drive->config.color), "■") + QStringLiteral("&nbsp;") +
				 q(drive->config.name).toHtmlEscaped();
	connections_->setText(lines.join(QStringLiteral("<br>")));
}

// ---------------------------------------------------------------------
// Hotkeys & general

QWidget *SettingsDialog::buildGeneralPage()
{
	QWidget *page = new QWidget(this);
	QVBoxLayout *outer = pageLayout(page);
	header(outer, page, "HyperDrive.Settings.Tab.General", "HyperDrive.Settings.General.Help");
	QWidget *column = new QWidget(page);
	column->setMaximumWidth(720);
	QVBoxLayout *layout = new QVBoxLayout(column);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(14);

	QFormLayout *hotkeys = new QFormLayout();
	card(layout, column, "HyperDrive.Settings.Tab.Hotkeys", nullptr, "HyperDrive.Settings.Hotkeys.Help")
		->addLayout(hotkeys);
	hotkeyInstance_ = new QComboBox(column);
	hotkeys->addRow(T("HyperDrive.Settings.HotkeyInstance"), hotkeyInstance_);
	hotkeyScoreboard_ = new QSpinBox(column);
	hotkeyScoreboard_->setRange(1, 32);
	hotkeys->addRow(T("HyperDrive.Settings.HotkeyScoreboard"), hotkeyScoreboard_);

	QHBoxLayout *alertsRow = new QHBoxLayout();
	card(layout, column, "HyperDrive.Settings.Dock", nullptr, nullptr)->addLayout(alertsRow);
	QVBoxLayout *alertsText = new QVBoxLayout();
	alertsText->setSpacing(2);
	alertsText->addWidget(new QLabel(T("HyperDrive.Settings.ShowAlerts"), column));
	alertsText->addWidget(label(T("HyperDrive.Settings.ShowAlerts.Help"), "hdMuted", column));
	alertsRow->addLayout(alertsText, 1);
	alerts_ = new style::Switch(column);
	alerts_->setToolTip(T("HyperDrive.Settings.ShowAlerts"));
	alertsRow->addWidget(alerts_);

	QHBoxLayout *folderRow = new QHBoxLayout();
	card(layout, column, "HyperDrive.Settings.Older", nullptr, "HyperDrive.Settings.Folder.Help")
		->addLayout(folderRow);
	folder_ = new QLineEdit(column);
	folder_->setPlaceholderText(T("HyperDrive.Settings.Folder"));
	folderRow->addWidget(folder_, 1);
	folderRow->addWidget(push("HyperDrive.Settings.Browse", column, [this]() {
		QString dir = QFileDialog::getExistingDirectory(this, T("HyperDrive.Settings.Folder"), folder_->text());
		if (!dir.isEmpty())
			folder_->setText(dir);
	}));

	QHBoxLayout *row = new QHBoxLayout();
	row->addWidget(column, 1);
	row->addStretch(0);
	outer->addLayout(row);
	outer->addStretch(1);
	return page;
}

// ---------------------------------------------------------------------

void SettingsDialog::load()
{
	Companion *companion = Companion::instance();
	if (!companion)
		return;

	scenes_.clear();
	for (const std::string &scene : Companion::sceneNames())
		scenes_ << q(scene);
	sources_.clear();
	obs_enum_sources(
		[](void *list, obs_source_t *source) {
			static_cast<QStringList *>(list)->append(QString::fromUtf8(obs_source_get_name(source)));
			return true;
		},
		&sources_);
	sources_.sort(Qt::CaseInsensitive);
	displayTargets_ = QStringList{QStringLiteral("all")};
	hd::DisplayState display;
	companion->hyperdrive()->client->withState([&](const nlohmann::json &state) {
		display = hd::displayState(state);
		channels_.clear();
		for (const std::string &channel : hd::bracketChannels(state))
			channels_ << q(channel);
	});
	games_.clear();
	std::string game, gameName;
	companion->hyperdrive()->client->withState([&](const nlohmann::json &state) {
		game = hd::currentGame(state);
		gameName = hd::text(hd::get(state, "game.name"));
	});
	if (companion->hyperdrive()->client->status() == hd::ConnectionStatus::Connected) {
		hd::CommandResult result = companion->hyperdrive()->client->commandSync(hd::games(), 2);
		if (result.ok)
			for (const auto &[codename, name] :
			     hd::parseGames(nlohmann::json::parse(result.body, nullptr, false)))
				games_ << qMakePair(q(name), q(codename));
	}
	// An older HyperDrive without GET /games: at least the game picked
	if (!game.empty() &&
	    std::none_of(games_.begin(), games_.end(), [&](const auto &g) { return g.second == q(game); }))
		games_ << qMakePair(q(gameName.empty() ? game : gameName), q(game));
	for (const auto &folder : display.folders)
		displayTargets_ << QStringLiteral("folder:") + q(folder.first);
	for (const auto &group : display.groups)
		displayTargets_ << QStringLiteral("group:") + q(group.first);
	// Layout folders HyperDrive hasn't seen open yet
	for (const hd::LayoutFolder &folder : companion->layouts()) {
		QString target = QStringLiteral("folder:") + q(folder.folder);
		if (!displayTargets_.contains(target))
			displayTargets_ << target;
	}

	const hd::GlobalConfig &settings = companion->settings();
	instances_ = settings.instances;
	instance_ = 0;
	folder_->setText(q(settings.hyperdriveDir));
	alerts_->setChecked(settings.showAlerts);
	refreshStatus();

	working_ = companion->config();
	{
		QSignalBlocker block(automationEnabled_);
		automationEnabled_->setChecked(working_.automationEnabled);
	}
	current_ = working_.rules.empty() ? -1 : 0;
	allGroups_ = true;
	refreshGroups();
	log_->clear();
	for (const QString &line : companion->automationLog())
		log_->insertItem(0, line);
	refreshLastRun();

	hotkeyInstance_->clear();
	for (const auto &item : instanceItems(T("HyperDrive.Settings.FollowDock")))
		hotkeyInstance_->addItem(item.first, item.second);
	hotkeyInstance_->setCurrentIndex(std::max(0, hotkeyInstance_->findData(q(working_.hotkeyInstance))));
	hotkeyScoreboard_->setValue(working_.hotkeyScoreboard);
}

bool SettingsDialog::dirty() const
{
	Companion *companion = Companion::instance();
	if (!companion)
		return false;
	const hd::GlobalConfig &settings = companion->settings();
	auto same = [](const hd::InstanceConfig &a, const hd::InstanceConfig &b) {
		return a.id == b.id && a.name == b.name && a.host == b.host && a.port == b.port && a.color == b.color;
	};
	hd::CollectionConfig config = working_;
	config.hotkeyInstance = hotkeyInstance_->currentData().toString().toStdString();
	config.hotkeyScoreboard = hotkeyScoreboard_->value();
	return !std::equal(instances_.begin(), instances_.end(), settings.instances.begin(), settings.instances.end(),
			   same) ||
	       folder_->text().trimmed().toStdString() != settings.hyperdriveDir ||
	       alerts_->isChecked() != settings.showAlerts || hd::toJson(config) != hd::toJson(companion->config());
}

void SettingsDialog::save()
{
	Companion *companion = Companion::instance();
	if (!companion)
		return;
	hd::GlobalConfig settings = companion->settings();
	settings.instances = instances_;
	for (hd::InstanceConfig &c : settings.instances)
		c.name = q(c.name).trimmed().toStdString();
	settings.hyperdriveDir = folder_->text().trimmed().toStdString();
	settings.showAlerts = alerts_->isChecked();
	companion->setSettings(settings);
	// New instances got their ids
	instances_ = companion->settings().instances;
	refreshStatus();

	working_.hotkeyInstance = hotkeyInstance_->currentData().toString().toStdString();
	working_.hotkeyScoreboard = hotkeyScoreboard_->value();
	companion->setConfig(working_);
	unsaved_->setVisible(dirty());
}
