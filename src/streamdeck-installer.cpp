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
#include "streamdeck-installer.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/config-file.h>
#include <util/platform.h>

#include <QDesktopServices>
#include <QMessageBox>
#include <QUrl>

#include <string>

#include "plugin-support.h"
#include "text.hpp"

namespace {

// Put in data/ by CI from the HyperDrive release named in buildspec.json
constexpr const char *kBundle = "HyperDrive.streamDeckPlugin";
// Under the user's config folder: %APPDATA% on Windows, ~/Library/Application Support on macOS
#ifdef _WIN32
const std::string kStreamDeckDir = "Elgato/StreamDeck";
#else
const std::string kStreamDeckDir = "com.elgato.StreamDeck";
#endif
constexpr const char *kSection = "HyperDriveCompanion";
constexpr const char *kDeclined = "DeclinedStreamDeckInstall";

bool configPathExists(const std::string &name)
{
	char *path = os_get_config_path_ptr(name.c_str());
	bool exists = path && os_file_exists(path);
	bfree(path);
	return exists;
}

// Opening the file hands it to Stream Deck, which installs or updates the plugin
void install(void *)
{
	char *bundle = obs_module_file(kBundle);
	if (!bundle)
		return;
	obs_log(LOG_INFO, "opening %s to install the Stream Deck plugin", bundle);
	QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromUtf8(bundle)));
	bfree(bundle);
}

// Once OBS is up: offer the plugin when Stream Deck is there without it, unless declined before
void onFrontendEvent(enum obs_frontend_event event, void *)
{
	if (event != OBS_FRONTEND_EVENT_FINISHED_LOADING)
		return;
	obs_frontend_remove_event_callback(onFrontendEvent, nullptr);

	config_t *config = obs_frontend_get_user_config();
	if (config_get_bool(config, kSection, kDeclined) || !configPathExists(kStreamDeckDir) ||
	    configPathExists(kStreamDeckDir + "/Plugins/com.voidscape.hyperdrive.sdPlugin"))
		return;

	auto *main = static_cast<QWidget *>(obs_frontend_get_main_window());
	if (QMessageBox::question(main, T("HyperDrive.Name"), T("HyperDrive.StreamDeck.Prompt")) == QMessageBox::Yes)
		install(nullptr);
	else
		config_set_bool(config, kSection, kDeclined, true);
}

} // namespace

void streamdeck_installer_init()
{
	char *bundle = obs_module_file(kBundle);
	if (!bundle)
		return; // Local and Linux builds have no bundled plugin
	bfree(bundle);
	obs_frontend_add_tools_menu_item(obs_module_text("HyperDrive.StreamDeck.Tools"), install, nullptr);
	obs_frontend_add_event_callback(onFrontendEvent, nullptr);
}

void streamdeck_installer_free()
{
	obs_frontend_remove_event_callback(onFrontendEvent, nullptr);
}
