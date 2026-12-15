/* PluginManager.cpp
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

#include "PluginManager.h"

#include "DataFile.h"
#include "DataNode.h"
#include "DataWriter.h"
#include "Files.h"
#include "text/Format.h"
#include "Logger.h"
#include "Plugin.h"
#include "Set.h"
#include "TaskQueue.h"

#include <curl/curl.h>
#include <nlohmann/json.hpp>

<<<<<<< HEAD:source/Plugins.cpp
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <mutex>
#include <set>
#include <sys/stat.h>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#undef ERROR
#undef NORMAL
#undef PlaySound
#else
#include <unistd.h>
#endif
=======
#include <ranges>
>>>>>>> 73355fa8633aa427707724df0207b9e05c282998:source/PluginManager.cpp

using namespace std;

namespace {
	OrderedSet<pair<Plugins::Source, Plugins::Status>> pluginListUrls;

	// These are the installed and available plugins, not all of which will be enabled for use.
	mutex pluginsMutex;
	OrderedSet<Plugin> plugins;

	// A list of plugins that can be installed from the online library.
	mutex availablePluginsMutex;
	OrderedSet<Plugin> availablePlugins;

	void LoadSettingsFromFile(const filesystem::path &path)
	{
		DataFile prefs(path);
		for(const DataNode &node : prefs)
		{
			if(node.Token(0) != "state")
				continue;

			for(const DataNode &child : node)
				if(child.Size() >= 2)
				{
					auto iPlugins = Plugins::GetPluginsLocked();
					auto *plugin = iPlugins->Get(child.Token(0));
					plugin->SetInUse(child.Value(1));
					plugin->SetDesiredState(child.Value(1));
					plugin->SetVersion(child.Size() > 2 ? child.Token(2) : "???");
				}
		}
	}

	// Keep track of plugins that are undergoing download/file operations to avoid doubling up on activity.
	mutex busyPluginsMutex;
	set<string> busyPlugins;

	// Shorthand method for returning future<string> values.
	future<string> FutureString(const string &value)
	{
		promise<string> p;
		p.set_value(std::move(value));
		return p.get_future();
	}

	// The maximum size of a plugin in bytes, this will be 1 Gigabyte.
	constexpr size_t MAX_DOWNLOAD_SIZE = 1 << 30;
}



<<<<<<< HEAD:source/Plugins.cpp
// Checks if there are any dependencies of any kind.
bool Plugin::PluginDependencies::IsEmpty() const
{
	return required.empty() && optional.empty() && conflicted.empty();
}



// Checks if there are any duplicate dependencies. E.g. the same dependency in both required and conflicted.
bool Plugin::PluginDependencies::IsValid() const
{
	// We will check every dependency before returning to allow the
	// plugin developer to see all errors and not just the first.
	bool isValid = true;

	string dependencyCollisions;

	// Required dependencies will already be valid due to sets not
	// allowing duplicate values. Therefore we only need to check optional
	// and conflicts.

	// Check and log collisions between optional and required dependencies.
	for(const string &dependency : optional)
	{
		if(required.contains(dependency))
			dependencyCollisions += dependency + ", ";
	}
	if(!dependencyCollisions.empty())
	{
		dependencyCollisions.pop_back();
		dependencyCollisions.pop_back();
		Logger::Log("Dependencies named " + dependencyCollisions
			+ " were found in both the required dependencies list and the optional dependencies list.",
			Logger::Level::WARNING);
		dependencyCollisions.clear();
	}

	// Check and log collisions between conflicted and required dependencies.
	for(const string &dependency : conflicted)
	{
		if(required.contains(dependency))
		{
			isValid = false;
			dependencyCollisions += dependency + ", ";
		}
	}
	if(!dependencyCollisions.empty())
	{
		dependencyCollisions.pop_back();
		dependencyCollisions.pop_back();
		Logger::Log("Dependencies named " + dependencyCollisions
			+ " were found in both the conflicting dependencies list and the required dependencies list.",
			Logger::Level::WARNING);
		dependencyCollisions.clear();
	}

	// Check and log collisions between optional and conflicted dependencies.
	for(const string &dependency : conflicted)
	{
		if(optional.contains(dependency))
		{
			isValid = false;
			dependencyCollisions += dependency + ", ";
		}
	}
	if(!dependencyCollisions.empty())
	{
		dependencyCollisions.pop_back();
		dependencyCollisions.pop_back();
		Logger::Log("Dependencies named " + dependencyCollisions
			+ " were found in both the optional dependencies list and the conflicting dependencies list.",
			Logger::Level::WARNING);
		dependencyCollisions.clear();
	}

	return isValid;
}



// Constructs a description of the plugin from its name, tags, dependencies, etc.
string Plugin::CreateDescription() const
{
	string text;
	if(!version.empty())
		text += "Version: " + version + '\n';
	if(!installedVersion.empty() && installedVersion != version)
		text += "Installed Version: " + installedVersion + '\n';
	if(!authors.empty())
	{
		text += "Authors: ";
		for(const string &author : authors)
			text += author + ", ";
		text.pop_back();
		text.pop_back();
		text += '\n';
	}
	if(!license.empty())
		text += "License: " + license + '\n';
	if(!description.empty())
		text += description + '\n';
	if(!homepage.empty())
		text += "Homepage: " + homepage + '\n';
	if(!tags.empty())
	{
		text += "Tags: ";
		for(const string &tag : tags)
			text += tag + ", ";
		text.pop_back();
		text.pop_back();
		text += '\n';
	}
	if(!dependencies.IsEmpty())
	{
		text += "Dependencies:\n";
		if(!dependencies.gameVersion.empty())
			text += "  Game Version: " + dependencies.gameVersion + '\n';
		if(!dependencies.required.empty())
		{
			text += "  Requires:\n";
			for(const string &dependency : dependencies.required)
				text += "  - " + dependency + '\n';
		}
		if(!dependencies.optional.empty())
		{
			text += "  Optional:\n";
			for(const string &dependency : dependencies.optional)
				text += "  - " + dependency + '\n';
		}
		if(!dependencies.conflicted.empty())
		{
			text += "  Conflicts:\n";
			for(const string &dependency : dependencies.conflicted)
				text += "  - " + dependency + '\n';
		}
		text += '\n';
	}

	return text;
}



string Plugin::GetIconName() const
{
	return name + "-libicon";
}



bool Plugin::InUse() const
{
	return inUse;
}



const string &Plugin::Name() const
{
	return name;
}



// Checks whether this plugin is valid, i.e. whether it exists.
bool Plugin::IsValid() const
{
	return !name.empty();
}



bool Plugin::IsDownloading() const
=======
// Attempt to load a plugin at the given path.
const Plugin *PluginManager::Load(const filesystem::path &path)
>>>>>>> 73355fa8633aa427707724df0207b9e05c282998:source/PluginManager.cpp
{
	lock_guard<mutex> guard(busyPluginsMutex);
	return busyPlugins.contains(name);
}



bool Plugin::HasChanged() const
{
	return inUse != desiredState || (inUse && (removed || updated));
}



bool Plugin::Search(const string &search) const
{
	for(auto &it : tags)
		if(Format::Search(it, search) > 0)
			return true;
	for(auto &it : authors)
		if(Format::Search(it, search) > 0)
			return true;
	if(Format::Search(description, search) > 0)
		return true;
	if(Format::Search(name, search) > 0)
		return true;
	if(Format::Search(version, search) > 0)
		return true;
	if(Format::Search(homepage, search) > 0)
		return true;
	if(Format::Search(license, search) > 0)
		return true;

	if(Format::Search(dependencies.gameVersion, search) > 0)
		return true;
	for(auto &it : dependencies.conflicted)
		if(Format::Search(it, search) > 0)
			return true;
	for(auto &it : dependencies.optional)
		if(Format::Search(it, search) > 0)
			return true;
	for(auto &it : dependencies.required)
		if(Format::Search(it, search) > 0)
			return true;

	return false;
}



void Plugin::SetInUse(const bool useState)
{
	inUse = useState;
}



void Plugin::SetDesiredState(const bool newDesiredState)
{
	desiredState = newDesiredState;
}



void Plugin::SetVersion(const string &newVersion)
{
	version = newVersion;
}



// Attempt to load a plugin at the given path.
string Plugins::Load(const filesystem::path &path)
{
	// For consistency between the plugin library and the installed plugins,
	// we will strip the zip extension off any zip files, or else the folder name.
	// Get the name of the folder/zip-file containing the plugin.
	string name = path.stem().string();
	if(name != "integration-tests")
		// TODO: this was a hack to get things working, why does this break integration tests?
		Logger::Log("Reading Plugin: '" + name + "'...", Logger::Level::INFO);

	filesystem::path pluginFile = path / "plugin.txt";
	string description;
	string version;
	vector<string> authors;
	set<string> tags;
	Plugin::PluginDependencies dependencies;

	// Load plugin metadata from plugin.txt.
	bool hasName = false;
	string advertisedName;
	for(const DataNode &child : DataFile(pluginFile))
	{
		const string &key = child.Token(0);
		bool hasValue = child.Size() >= 2;
		if(key == "name" && hasValue)
		{
			advertisedName = child.Token(1);
			hasName = true;
		}
		else if(key == "about" && hasValue)
			description += child.Token(1) + '\n';
		else if(key == "version" && hasValue)
			version = child.Token(1);
		else if(key == "authors")
			for(const DataNode &grand : child)
				authors.emplace_back(grand.Token(0));
		else if(key == "tags")
			for(const DataNode &grand : child)
				tags.insert(grand.Token(0));
		else if(key == "dependencies")
		{
			for(const DataNode &grand : child)
			{
				const string &grandKey = grand.Token(0);
				bool grandHasValue = grand.Size() >= 2;
				if(grandKey == "game version" && grandHasValue)
					dependencies.gameVersion = grand.Token(1);
				else if(grandKey == "requires")
					for(const DataNode &great : grand)
						dependencies.required.insert(great.Token(0));
				else if(grandKey == "optional")
					for(const DataNode &great : grand)
						dependencies.optional.insert(great.Token(0));
				else if(grandKey == "conflicts")
					for(const DataNode &great : grand)
						dependencies.conflicted.insert(great.Token(0));
				else
					grand.PrintTrace("Skipping unrecognized attribute:");
			}
		}
		else
			child.PrintTrace("Skipping unrecognized attribute:");
	}

	// 'name' is a required field for plugins with a plugin description file.
	if(Files::Exists(pluginFile) && !hasName)
		Logger::Log("Missing required \"name\" field inside plugin.txt.", Logger::Level::WARNING);
	else if(name != advertisedName && !advertisedName.empty())
		Logger::Log("Plugin \"name\" (" + advertisedName + ") field inside plugin.txt does not match plugin folder/zip "
			"file name stem (" + name + ").", Logger::Level::WARNING);

	// Plugin names should be unique.
	auto iPlugins = GetPluginsLocked();
	auto *plugin = iPlugins->Get(name);
	if(plugin->IsValid())
	{
		Logger::Log("Skipping plugin located at \"" + path.string()
			+ "\", because another plugin with the same name has already been loaded from: \""
			+ plugin->path.string() + "\".", Logger::Level::WARNING);
		return nullptr;
	}

	// Skip the plugin if the dependencies aren't valid.
	if(!dependencies.IsValid())
	{
		Logger::Log("Skipping plugin located at \"" + path.string() + "\", because it has errors in its dependencies.",
			Logger::Level::WARNING);
		return nullptr;
	}

	plugin->name = std::move(name);
	plugin->path = path;
<<<<<<< HEAD:source/Plugins.cpp
	// Read the deprecated about.txt content if no about text was specified in plugin.txt.
	plugin->description = description.empty() ? Files::Read(path / "about.txt") : std::move(description);
	// We will use the version that we have in our plugin management `plugins.txt` file if no version is specified.
	if(!version.empty())
		plugin->version = std::move(version);
=======
	// Read the deprecated about.txt content if no about text was specified.
	if(aboutText.empty())
	{
		plugin->aboutText = Files::Read(path / "about.txt");
		if(!plugin->aboutText.empty())
			Logger::Log("about.txt is deprecated. Use plugin.txt instead.", Logger::Level::WARNING);
	}
	else
		plugin->aboutText = std::move(aboutText);
	plugin->version = std::move(version);
>>>>>>> 73355fa8633aa427707724df0207b9e05c282998:source/PluginManager.cpp
	plugin->authors = std::move(authors);
	plugin->tags = std::move(tags);
	plugin->dependencies = std::move(dependencies);

	return plugin->name;
}



void Plugins::LoadAvailablePlugins(TaskQueue &queue, const filesystem::path &pluginsJsonPath)
{
	ifstream pluginlistFile(pluginsJsonPath);
	nlohmann::json pluginInstallList = nlohmann::json::parse(pluginlistFile);
	for(const auto &pluginInstall : pluginInstallList)
	{
		string pluginName = pluginInstall.value("name", "");
		auto iPlugins = GetPluginsLocked();
		auto *installedPlugin = iPlugins->Find(pluginName);
		bool isInstalled = installedPlugin && !installedPlugin->removed;
		string pluginVersion = pluginInstall.value("version", "");
		vector<string> authors;
		if(pluginInstall.contains("authors"))
			for(const auto &author : pluginInstall["authors"])
				authors.emplace_back(author);
		auto aPlugins = GetAvailablePluginsLocked();
		Plugin *plugin = aPlugins->Get(pluginName);
		plugin->name = pluginName;
		plugin->url = pluginInstall.value("url", "");
		plugin->version = pluginVersion;
		plugin->description = pluginInstall.value("description", "");
		plugin->authors = authors;
		plugin->homepage = pluginInstall.value("homepage", "");
		plugin->license = pluginInstall.value("license", "");
		bool isOutdated = isInstalled && installedPlugin->version != pluginVersion;
		plugin->outdated = isOutdated;
		plugin->installedVersion = installedPlugin ? installedPlugin->version : "";

		Files::CreateFolder(Files::Config() / "icons");
		string iconPath = (Files::Config() / "icons" / (pluginName + ".png")).string();

		if((!Files::Exists(iconPath) || isOutdated) && pluginInstall.contains("iconUrl"))
			Download(pluginInstall.value("iconUrl", ""), iconPath);
	}
	// And finally, because we are using the same (sorted) OrderedSet to better share common code, we must sort.
	{
		auto aPlugins = GetAvailablePluginsLocked();
		aPlugins->Sort();
	}
}



void PluginManager::LoadSettings()
{
	// Global plugin settings
	LoadSettingsFromFile(Files::Resources() / "plugins.txt");
	// Local plugin settings
	LoadSettingsFromFile(Files::Config() / "plugins.txt");
}



void PluginManager::Save()
{
	auto iPlugins = GetPluginsLocked();
	if(iPlugins->empty())
		return;
	DataWriter out(Files::Config() / "plugins.txt");

	out.Write("state");
	out.BeginChild();
	{
<<<<<<< HEAD:source/Plugins.cpp
		for(const auto &it : *iPlugins)
			if(it.second.IsValid() && !it.second.removed)
				out.Write(it.first, it.second.desiredState, it.second.version);
=======
		for(const auto &[name, plugin] : plugins)
			if(plugin.IsValid())
				out.Write(name, plugin.currentState);
>>>>>>> 73355fa8633aa427707724df0207b9e05c282998:source/PluginManager.cpp
	}
	out.EndChild();
}



void Plugins::LoadUrlList()
{
	DataFile urls(Files::Resources() / "plugin libraries.txt");
	for(const DataNode &node : urls)
		if(node.Size() == 1)
			AddLibraryUrl(node.Token(0), Source::GAME_RESOURCE);

	DataFile urlsUser(Files::Config() / "plugin libraries.txt");
	for(const DataNode &node : urlsUser)
		if(node.Size() == 1)
			AddLibraryUrl(node.Token(0), Source::USER);
}



void Plugins::SaveUrlList()
{
	// Only user urls can be modified (and thus saved)
	DataWriter urls(Files::Config() / "plugin libraries.txt");
	for(const auto &[url, props] : pluginListUrls)
		if(props.first == Source::USER)
			urls.Write(url);
}



void Plugins::UpdateUrlStatus(const std::string & url, const Status installed)
{
	if(pluginListUrls.Has(url)) {
		auto *x = pluginListUrls.Get(url);
		x->second = installed;
	}
}



void Plugins::AddLibraryUrl(const string & url, const Source source, const Status installed)
{
	auto *x = pluginListUrls.Get(url);
	x->first = source;
	x->second = installed;
}



OrderedSet<pair<Plugins::Source, Plugins::Status>> Plugins::GetPluginLibraryUrls()
{
	return pluginListUrls;
}



// Whether the path points to a valid plugin.
bool PluginManager::IsPlugin(const filesystem::path &path)
{
	// A folder is a valid plugin if it contains one (or more) of the assets folders.
	// (They can be empty too).
	return Files::Exists(path / "data") || Files::Exists(path / "images")
		|| Files::Exists(path / "shaders") || Files::Exists(path / "sounds");
}



<<<<<<< HEAD:source/Plugins.cpp
// Returns true if the next start-up will have different plugins inUse than this one.
bool Plugins::HasChanged()
{
	// This compares current state [the set of all installed plugins] to [the set which are .inUse].
	auto iPlugins = GetPluginsLocked();
	for(const auto &it : *iPlugins)
		if(it.second.HasChanged())
=======
// Returns true if any plugin enabled or disabled setting has changed since
// launched via user preferences.
bool PluginManager::HasChanged()
{
	for(const auto &plugin : plugins | views::values)
		if(plugin.enabled != plugin.currentState)
>>>>>>> 73355fa8633aa427707724df0207b9e05c282998:source/PluginManager.cpp
			return true;
	return false;
}



<<<<<<< HEAD:source/Plugins.cpp
bool Plugins::DownloadingInBackground()
=======
// Returns the list of plugins that have been identified by the game.
const Set<Plugin> &PluginManager::Get()
>>>>>>> 73355fa8633aa427707724df0207b9e05c282998:source/PluginManager.cpp
{
	lock_guard<mutex> guard(busyPluginsMutex);
	return !busyPlugins.empty();
}



LockedOrderedSet<Plugin> Plugins::GetAvailablePluginsLocked()
{
	return {availablePluginsMutex, &availablePlugins};
}



LockedOrderedSet<Plugin> Plugins::GetPluginsLocked()
{
	return {pluginsMutex, &plugins};
}



// Negative to move toward list start, positive toward end, returns new index;
int Plugins::Move(int index, int offset)
{
	int otherIndex = -1;
	{
		auto iPlugins = GetPluginsLocked();
		otherIndex = clamp(index + offset, 0, iPlugins->size() - 1);
		iPlugins->swap(index, otherIndex);
	}
	Save();
	return otherIndex;
}



// Toggles enabling or disabling a plugin for the next game restart.
void PluginManager::TogglePlugin(const string &name)
{
	bool changed = false;
	{
		auto iPlugins = GetPluginsLocked();
		auto *plugin = iPlugins->Get(name);
		if(!plugin->removed)
		{
			plugin->desiredState = !plugin->desiredState;
			changed = true;
		}
		else
			plugin->desiredState = false;
	}
	// And write the current state to disk so that it's in effect on the next start. Crashes be damned.
	if(changed)
		Save();
}


future<string> Plugins::InstallOrUpdate(const string &name)
{
	{
		auto aPlugins = GetAvailablePluginsLocked();
		if(!aPlugins->Has(name))
		{
			Logger::Log("Plugin was selected, but then not found.", Logger::Level::ERROR);
			return FutureString("");
		}
	}

	return async(launch::async, [name]() noexcept -> string
	{
		{
			lock_guard<mutex> guard(busyPluginsMutex);
			if(!busyPlugins.insert(name).second)
				return "File operations already in progress for " + name;
		}
		bool alreadyInstalled = false;
		{
			auto iPlugins = GetPluginsLocked();
			if(iPlugins->Has(name))
				alreadyInstalled = true;
		}
		string url;
		{
			auto aPlugins = GetAvailablePluginsLocked();
			const Plugin *installData = aPlugins->Find(name);

			// Check for malicous paths and bail out if there is one.
			if(installData->name.find("..") != string::npos || installData->name.find('/') != string::npos ||
					installData->name.find('\\') != string::npos)
			{
				lock_guard<mutex> guard(busyPluginsMutex);
				busyPlugins.erase(name);
				return "This plugin cannot be installed because the name contains unsafe path characters.";
			}
			url = installData->url;
		}

		string zipLocation = (Files::UserPlugins() / (name + ".zip")).string();
		// Don't hold the lock during the download.
		bool success = Download(url, zipLocation);
		string message;
		if(success)
		{
			auto aPlugins = GetAvailablePluginsLocked();
			Plugin *installData = aPlugins->Get(name);
			// Create a new entry for the plugin.
			Plugin *newPlugin;
			auto iPlugins = GetPluginsLocked();
			newPlugin = iPlugins->Get(installData->name);
			newPlugin->name = installData->name;
			newPlugin->authors = installData->authors;
			newPlugin->homepage = installData->homepage;
			newPlugin->license = installData->license;
			newPlugin->description = installData->description;
			newPlugin->path = zipLocation;
			newPlugin->version = installData->version;
			// Even if this is an update, this new version is not yet in use, as will be indicated by `updated`:
			newPlugin->inUse = alreadyInstalled;
			newPlugin->updated = true;
			newPlugin->desiredState = true;
			// Delete and install need to clearly reset the information in the list of available plugins appropriately.
			installData->outdated = false;
			installData->installedVersion = installData->version;
		}
		else
			message = "Could not download and install/update '" + name + "' plugin.";

		{
			lock_guard<mutex> guard(busyPluginsMutex);
			busyPlugins.erase(name);
		}

		if(success)
			Save();
		return message;
	});
}



string Plugins::DeletePlugin(const string &name)
{
	{
		lock_guard<mutex> guard(busyPluginsMutex);
		if(!busyPlugins.insert(name).second)
			return "Cannot delete '" + name + "' while file operations are in progress.";
	}

	string path;
	{
		auto iPlugins = GetPluginsLocked();
		auto *plugin = iPlugins->Find(name);
		if(plugin && plugin->IsValid())
			path = plugin->path.string();
	}

	if(path.empty())
	{
		lock_guard<mutex> guard(busyPluginsMutex);
		busyPlugins.erase(name);
		return "Cannot delete a plugin which has not finished installing.";
	}

	Files::Delete(path);

	auto iPlugins = GetPluginsLocked();
	if(iPlugins->Has(name))
	{
		auto *plugin = iPlugins->Get(name);
		// Note, we will set the desired state to false as this makes HasChanged indicate restart required if inUse.
		plugin->desiredState = false;

		if(Files::Exists(path))
		{
			lock_guard<mutex> guard(busyPluginsMutex);
			busyPlugins.erase(name);
			return "Could not delete the '" + name + "' plugin.";
		}

		// There is no need to keep around plugins that are not in use, their deletion does not require a restart.
		if(!plugin->InUse())
			iPlugins->erase(name);
		else
			// Otherwise mark them as removed so that we notify that a restart is required.
			plugin->removed = true;

		// Clean up the state of the available plugins list, deleted plugins are no longer to be marked outdated.
		auto aPlugins = GetAvailablePluginsLocked();
		if(aPlugins->Has(name))
		{
			auto *aPlugin = aPlugins->Get(name);
			aPlugin->outdated = false;
		}
	}

	{
		lock_guard<mutex> guard(busyPluginsMutex);
		busyPlugins.erase(name);
	}

	return {};
}



bool Plugins::Download(const string &url, const filesystem::path &location)
{
	CURL *curl = curl_easy_init();
	if(!curl)
		return false;
#ifdef _MSC_VER
	FILE *out = nullptr;
	fopen_s(&out, location.string().c_str(), "wb");
#else
	FILE *out = fopen(location.string().c_str(), "wb");
#endif
	if(!out)
	{
		Logger::Log("Unable to write to " + location.string(), Logger::Level::ERROR);
		return false;
	}

	// Set the url that gets downloaded.
	curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
	// Follow redirects.
	curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1l);
	// What is the maximum filesize in bytes.
	curl_easy_setopt(curl, CURLOPT_MAXFILESIZE, MAX_DOWNLOAD_SIZE);
	// Set the write function and the output file used in the write function.
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, fwrite);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, out);
	bool keep = true;

	CURLcode result = curl_easy_perform(curl);
	if(result != CURLE_OK)
		Logger::Log(string("curl_easy_perform() failed: ") + curl_easy_strerror(result),
			Logger::Level::ERROR);
	else
	{
		// Get the HTTP Response Code, if not 200 we will need to delete the file that we just wrote.
		long code = 0;
		result = curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
		if(result != CURLE_OK)
			Logger::Log(string("curl_easy_getinfo() failed: ") + curl_easy_strerror(result),
				Logger::Level::ERROR);
		else if(code != 200)
		{
			Logger::Log("The url " + url + " returned HTTP Response Code " + to_string(code), Logger::Level::WARNING);
			// In the case where there is bad response, it is likely that there was still a document body that has
			// been downloaded by curl that we need to clean up.
			keep = false;
		}
	}

	curl_easy_cleanup(curl);
	fclose(out);
	if(!keep)
		Files::Delete(location);
	return keep;
}



// consider the urls as an object unto itlse,f so face has been a map, but we cna't write to game resoursecxs... can we...
// ugh. // TODO

// [                  ]
// [                  ]  (double-click is also Edit)
// [                  ]
// Delete / Edit / Done

// add Library enable to prefrences
