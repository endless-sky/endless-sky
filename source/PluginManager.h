/* PluginManager.h
Copyright (c) 2022 by Sam Gleske (samrocketman on GitHub)

Endless Sky is free software: you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later version.

Endless Sky is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
PARTICULAR PURPOSE. See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with
this program. If not, see <https://www.gnu.org/licenses/>.
*/

#pragma once

#include "data_structures/LockedOrderedSet.h"
#include "Plugin.h"
#include "TaskQueue.h"

#include <filesystem>
#include <string>



// Tracks enabled and disabled plugins for loading plugin data or skipping it.
// This object is updated by toggling plugins in the Preferences UI.
class PluginManager {
public:
	enum class Status {
		DELETED,
		NOT_DOWNLOADED,
		FAILED_DOWNLOAD,
		DOWNLOADED,
	};

	enum class Source {
		GAME_RESOURCE,
		USER,
	};

public:
	// Attempt to load a plugin at the given path.
	static const Plugin *Load(const std::filesystem::path &path);

	static void LoadOnlinePlugins(TaskQueue &queue, const std::filesystem::path &pluginsJsonPath);
	static void LoadSettings();
	static void Save();

	static void LoadUrlList();
	static void SaveUrlList();
	static void UpdateUrlStatus(const std::string & url, Status installed);
	static void AddLibraryUrl(const std::string & url, Source source = Source::GAME_RESOURCE,
		Status installed = Status::NOT_DOWNLOADED);
	static bool DeleteLibraryUrl(const std::string &url);
	// A mapping of plugin URL to properties: source and status
	static OrderedSet<std::pair<Source, Status>> GetPluginLibraryUrls();

	// Whether the path points to a valid plugin.
	static bool IsPlugin(const std::filesystem::path &path);

	// Returns true if any plugin enabled or disabled setting has changed since
	// launched via user preferences.
	static bool HasChanged();

	// Returns true if there is active install/update activity.
	static bool DownloadingInBackground();
	static void AbortActiveDownloads();

	// For consistent handling of mutex locks on the sets of plugins (installed/available)
	// between contexts. Additionally, when BOTH are needed, they must be locked in the same
	// order or risk deadlocks: installed before available (online).
	// Usage:
	//		auto iPlugins = Plugins::GetInstalledPluginsLocked();
	//		iPlugins->Get(...) or iPlugins->Find(...)
	//		auto aPlugins = Plugins::GetOnlinePluginsLocked();
	//		aPlugins->Get(...) or aPlugins->Find(...)
	// Returns the list of plugins that have been identified in the online plugin library.
	static LockedOrderedSet<Plugin> GetOnlinePluginsLocked();
	// Returns the list of local plugins that have been identified by the game.
	static LockedOrderedSet<Plugin> GetInstalledPluginsLocked();

	// Re-order the installed plugins list by moving the Plugin at index `index` by `offset` (positive toward back).
	static int Move(int index, int offset);

	// Toggles enabling or disabling a plugin for the next game restart.
	static void TogglePlugin(const std::string &name);

	// Install, update or delete a plugin.
	static std::future<std::string> InstallOrUpdate(const std::string &name);
	static std::string DeletePlugin(const std::string &name);

	static bool Download(const std::string &url, const std::filesystem::path &location);
	static bool IsDownloading(const std::string &pluginName);
};
