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
 * Tools > HyperDrive Companion: a side menu of pages. Automation (the rules
 * and their groups), Activity (what they did), Instances (every HyperDrive
 * to connect to) and Hotkeys & general. The instances and the general
 * settings are saved for all scene collections, the rest with the scene
 * collection.
 */

#include <functional>
#include <string>
#include <vector>

#include <QDialog>

#include "core/config.hpp"

class QAbstractButton;
class QButtonGroup;
class QComboBox;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QScrollArea;
class QSpinBox;
class QStackedWidget;
class QToolButton;
class QWidget;

class SettingsDialog : public QDialog {
	Q_OBJECT

public:
	enum Page { Automation, Activity, Instances, General };

	explicit SettingsDialog(QWidget *parent = nullptr);

	/** Opens the one dialog on a page, or brings it up */
	static void showDialog(Page page = Automation);

protected:
	void showEvent(QShowEvent *event) override;

private:
	QWidget *buildAutomationPage();
	QWidget *buildActivityPage();
	QWidget *buildInstancesPage();
	QWidget *buildGeneralPage();

	void load();
	void save();
	/** Settings or rules differ from what's saved */
	bool dirty() const;
	void refreshStatus();

	/** The instance list, then the one picked's details */
	void refreshInstances();
	void showInstance();
	hd::InstanceConfig *instance();

	/** The rule being edited, or null */
	hd::Rule *rule();
	/** The group chips and bar, then the rules */
	void refreshGroups();
	/** The rule list, then the editor */
	void refreshRules();
	/** A rule's row in the list: name, what it does, why it won't run, its switch */
	QWidget *ruleRow(size_t i);
	void refreshRuleItem(size_t i);
	void buildEditor();
	/** Runs once the signal that asked for it is done (it may rebuild its sender) */
	void later(std::function<void()> fn);
	void moveRule(int delta);
	void exportRules();
	void importRules();
	void refreshLastRun();

	QListWidget *nav_ = nullptr;
	QStackedWidget *pages_ = nullptr;
	QLabel *connections_ = nullptr;
	QLabel *unsaved_ = nullptr;

	std::vector<hd::InstanceConfig> instances_;
	int instance_ = 0;
	QListWidget *instanceList_ = nullptr;
	QLabel *instanceDot_ = nullptr;
	QLabel *instanceStatus_ = nullptr;
	QLabel *instanceDetail_ = nullptr;
	QLineEdit *instanceName_ = nullptr;
	QLineEdit *instanceAddress_ = nullptr;
	QList<QToolButton *> swatches_;
	QAbstractButton *makeDefault_ = nullptr;
	QAbstractButton *removeInstance_ = nullptr;

	QLineEdit *folder_ = nullptr;
	QAbstractButton *alerts_ = nullptr;

	QAbstractButton *automationEnabled_ = nullptr;
	QHBoxLayout *chips_ = nullptr;
	QButtonGroup *chipGroup_ = nullptr;
	QWidget *groupBar_ = nullptr;
	QLineEdit *groupName_ = nullptr;
	QAbstractButton *groupEnabled_ = nullptr;
	QListWidget *rules_ = nullptr;
	QScrollArea *editor_ = nullptr;
	QLabel *lastRun_ = nullptr;
	QListWidget *log_ = nullptr;
	hd::CollectionConfig working_;
	int current_ = -1;
	/** The group shown, or all rules */
	bool allGroups_ = true;
	std::string group_;

	QComboBox *hotkeyInstance_ = nullptr;
	QSpinBox *hotkeyScoreboard_ = nullptr;

	QStringList scenes_;
	QStringList sources_;
	QStringList displayTargets_;
	QStringList channels_;
	/** HyperDrive's games: {name, codename} */
	QList<QPair<QString, QString>> games_;
	/** HyperDrive's layout themes: {name, id}, after next and previous */
	QList<QPair<QString, QString>> themes_;
	/** The HyperDrive Layout sources, and the layout pages: {"folder › page", path} */
	QStringList layoutSources_;
	QList<QPair<QString, QString>> layoutPages_;
};
