/* GameData.cpp
Copyright (c) 2014 by Michael Zahniser

Endless Sky is free software: you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later version.

Endless Sky is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
PARTICULAR PURPOSE. See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with
this program. If not, see <https://www.gnu.org/licenses/>.
*/

#include "GameData.h"

#include "audio/Audio.h"
#include "shader/BatchShader.h"
#include "Color.h"
#include "Command.h"
#include "ConditionsStore.h"
#include "Conversation.h"
#include "DataNode.h"
#include "DataWriter.h"
#include "Depreciation.h"
#include "Effect.h"
#include "Files.h"
#include "shader/FillShader.h"
#include "Fleet.h"
#include "shader/FogShader.h"
#include "text/FontSet.h"
#include "FormationPattern.h"
#include "Galaxy.h"
#include "GameEvent.h"
#include "Government.h"
#include "Hazard.h"
#include "image/ImageFileData.h"
#include "image/ImageSet.h"
#include "Interface.h"
#include "shader/LineShader.h"
#include "image/MaskManager.h"
#include "Minable.h"
#include "Mission.h"
#include "audio/Music.h"
#include "News.h"
#include "Outfit.h"
#include "shader/OutlineShader.h"
#include "Person.h"
#include "Phrase.h"
#include "Planet.h"
#include "Plugin.h"
#include "PluginManager.h"
#include "shader/PointerShader.h"
#include "Politics.h"
#include "RenderBuffer.h"
#include "shader/RingShader.h"
#include "Ship.h"
#include "image/SpriteLoadManager.h"
#include "shader/SpriteShader.h"
#include "shader/StarField.h"
#include "StartConditions.h"
#include "StellarObjectSpriteData.h"
#include "System.h"
#include "TaskQueue.h"
#include "test/Test.h"
#include "test/TestData.h"
#include "UniverseObjects.h"

#include <algorithm>
#include <cassert>
#include <filesystem>
#include <memory>
#include <queue>
#include <ranges>
#include <utility>
#include <vector>

using namespace std;

namespace {
	UniverseObjects *objects;

	const Gamerules *activeGamerules = nullptr;

	Politics politics;

	StarField background;

	vector<filesystem::path> sources;

	MaskManager maskManager;

	const Government *playerGovernment = nullptr;
	map<const System *, map<string, int>> purchases;

	ConditionsStore globalConditions;

	void LoadPlugin(TaskQueue &queue, const filesystem::path &path)
	{
		const auto *plugin = PluginManager::Load(path);
		if(!plugin)
			return;

		if(plugin->InUse())
			sources.push_back(path);

		// Load the icon for the plugin, if any.
		auto icon = make_shared<ImageSet>(plugin->GetIconName());

		// Try adding all the possible icon variants.
		for(const string &extension : ImageBuffer::ImageExtensions())
		{
			filesystem::path iconPath = path / ("icon" + extension);
			if(Files::Exists(iconPath))
			{
				icon->Add(ImageFileData(iconPath));
				break;
			}
		}
		for(const string &extension : ImageBuffer::ImageExtensions())
		{
			filesystem::path iconPath = path / ("icon@2x" + extension);
			if(Files::Exists(iconPath))
			{
				icon->Add(ImageFileData(iconPath));
				break;
			}
		}

		if(!icon->IsEmpty())
		{
			icon->ValidateFrames();
			SpriteLoadManager::LoadSprite(queue, icon);
		}
	}

	const char *const FONT_14_NAME = "font/ubuntu14r.png";
	const char *const FONT_18_NAME = "font/ubuntu18r.png";
}



shared_future<void> GameData::BeginLoad(TaskQueue &queue, const PlayerInfo &player,
		bool onlyLoadData, bool debugMode, bool preventUpload)
{
	if(preventUpload)
		SpriteLoadManager::PreventSpriteUpload();
	SpriteLoadManager::FindDeferredFolders();

	// Initialize the list of "source" folders based on any active plugins.
	LoadSources(queue);

	if(!onlyLoadData)
	{
		queue.Run([&queue] {
			SpriteLoadManager::Init(queue, FindImages());
			// Generate a catalog of music files.
			Music::Init(sources);
		});
	}

	return objects->Load(queue, sources, player, &globalConditions, debugMode);
}



void GameData::FinishLoading()
{
	activeGamerules = objects->gamerulesPresets.Get("Default");
	playerGovernment = objects->governments.Get("Escort");

	politics.Reset();
	background.FinishLoading();
}



void GameData::CheckReferences()
{
	objects->CheckReferences();
}



void GameData::SaveCommands()
{
	// Default control profiles are located in the resources folder and should not be overwritten,
	// while custom profiles are located in the config folder and should save any changes.
	const string &name = Command::Name();
	filesystem::path currentProfilePath;
	static const string DEFAULT = "Default: ";
	if(name.starts_with(DEFAULT))
		currentProfilePath = Files::Resources() / "controls" / (name.substr(DEFAULT.length()) + ".txt");
	else
	{
		currentProfilePath = Files::Config() / "controls" / (name + ".txt");
		Command::SaveSettings(currentProfilePath);
	}
	Files::Write(Files::Config() / "controls profile.txt", currentProfilePath.string());
}



void GameData::LoadCommands()
{
	// Identify current settings profile.
	string currentProfilePath = Files::Read(Files::Config() / "controls profile.txt");
	// Trim trailing whitespace (including newlines) from the profile name.
	while(!currentProfilePath.empty() && currentProfilePath.back() <= ' ')
		currentProfilePath.pop_back();

	if(currentProfilePath.empty() || !Files::Exists(currentProfilePath))
	{
		// Consider if this is a migration from the old keys.txt or a fresh installation.
		if(Files::Exists(Files::Config() / "keys.txt"))
		{
			// Migrate old settings to new.
			// The old keys.txt file stored commands by keycode instead of by scancode.
			Command::LoadSettings(Files::Config() / "keys.txt", "Migrated Profile", false);
			// Save a copy of the old settings with the new location and format.
			SaveCommands();
			// Don't delete the old file in case the user goes back to an older version.
		}
		// If this is a fresh install, then use one of the default profiles.
		else
			Command::LoadSettings(Files::Resources() / "controls" / "Modern (WASD).txt", "Default: Modern (WASD)");
	}
	else
	{
		// Load current user settings.
		string name = Files::NameNoExtension(currentProfilePath);
		if(currentProfilePath.starts_with(Files::Resources().string()))
			name = "Default: " + name;
		Command::LoadSettings(currentProfilePath, name);
	}
}



void GameData::LoadShaders()
{
	// The found shader files. The first element is the vertex shader,
	// the second is the fragment shader.
	map<string, pair<string, string>> loaded;
	// The paths to standard fonts, possibly overridden by plugins.
	filesystem::path font14Path = Files::Images() / FONT_14_NAME;
	filesystem::path font18Path = Files::Images() / FONT_18_NAME;
	for(const filesystem::path &source : sources)
	{
		filesystem::path base = source / "shaders";
		if(Files::Exists(base))
			for(const filesystem::path &shaderFile : Files::RecursiveList(base))
			{
				filesystem::path shader = shaderFile;
#ifdef ES_GLES
				// Allow specifying different shaders for GL and GLES.
				// In this case, only the appropriate shader is loaded.
				if(shaderFile.extension() == ".gles")
					shader = shader.parent_path() / shader.stem();
#else
				if(shaderFile.extension() == ".gl")
					shader = shader.parent_path() / shader.stem();
#endif
				string name = (shader.parent_path() / shader.stem()).lexically_relative(base).generic_string();
				if(shader.extension() == ".vert")
					loaded[name].first = shaderFile.string();
				else if(shader.extension() == ".frag")
					loaded[name].second = shaderFile.string();
			}
		filesystem::path fontCandidate = source / "images" / FONT_14_NAME;
		if(Files::Exists(fontCandidate))
			font14Path = fontCandidate;
		fontCandidate = source / "images" / FONT_18_NAME;
		if(Files::Exists(fontCandidate))
			font18Path = fontCandidate;
	}

	// If there is both a fragment and a vertex shader available,
	// it can be turned into a shader object.
	for(const auto &[key, s] : loaded)
		if(!s.first.empty() && !s.second.empty())
			objects->shaders.Get(key)->Load(Files::Read(s.first).c_str(), Files::Read(s.second).c_str());

	FillShader::Init();
	FogShader::Init();
	LineShader::Init();
	OutlineShader::Init();
	PointerShader::Init();
	RingShader::Init();
	SpriteShader::Init();
	BatchShader::Init();
	RenderBuffer::Init();

	FontSet::Add(font14Path, 14);
	FontSet::Add(font18Path, 18);

	background.Init(16384, 4096);
}



double GameData::GetProgress()
{
	return min({SpriteLoadManager::Progress(), Audio::GetProgress(), objects->GetProgress()});
}



bool GameData::IsLoaded()
{
	return GetProgress() == 1.;
}



// Get the list of resource sources (i.e. plugin folders).
const vector<filesystem::path> &GameData::Sources()
{
	return sources;
}



void GameData::SetUniverse(UniverseObjects &universe)
{
	objects = &universe;
}



// Revert any changes that have been made to the universe.
void GameData::Revert()
{
	objects->Revert();

	activeGamerules = objects->gamerulesPresets.Get("Default");

	politics.Reset();
	purchases.clear();
}



void GameData::SetDate(const Date &date)
{
	objects->SetDate(date);
	politics.ResetDaily();
}



void GameData::ReadEconomy(const DataNode &node)
{
	if(!node.Size() || node.Token(0) != "economy")
		return;

	vector<string> headings;
	for(const DataNode &child : node)
	{
		const string &key = child.Token(0);
		if(key == "purchases")
		{
			for(const DataNode &grand : child)
				if(grand.Size() >= 3 && grand.Value(2))
					purchases[Systems().Get(grand.Token(0))][grand.Token(1)] += grand.Value(2);
		}
		else if(key == "system")
		{
			headings.clear();
			for(int index = 1; index < child.Size(); ++index)
				headings.push_back(child.Token(index));
		}
		else
		{
			System &system = *objects->systems.Get(key);

			int index = 0;
			for(const string &commodity : headings)
				system.SetSupply(commodity, child.Value(++index));
		}
	}
}



void GameData::WriteEconomy(DataWriter &out)
{
	out.Write("economy");
	out.BeginChild();
	{
		// Write each system and the commodity quantities purchased there.
		if(!purchases.empty())
		{
			out.Write("purchases");
			out.BeginChild();
			using Purchase = pair<const System *const, map<string, int>>;
			WriteSorted(purchases,
				[](const Purchase *lhs, const Purchase *rhs)
					{ return lhs->first->TrueName() < rhs->first->TrueName(); },
				[&out](const Purchase &pit)
				{
					// Write purchases for all systems, even ones from removed plugins.
					for(const auto &[commodity, count] : pit.second)
						out.Write(pit.first->TrueName(), commodity, count);
				});
			out.EndChild();
		}
		// Write the "header" row.
		out.WriteToken("system");
		for(const auto &cit : GameData::Commodities())
			out.WriteToken(cit.name);
		out.Write();

		// Write the per-system data for all systems that are either known-valid, or non-empty.
		for(const auto &system : GameData::Systems() | views::values)
		{
			if(!system.IsValid() && !system.HasTrade())
				continue;

			out.WriteToken(system.TrueName());
			for(const auto &cit : GameData::Commodities())
				out.WriteToken(static_cast<int>(system.Supply(cit.name)));
			out.Write();
		}
	}
	out.EndChild();
}



void GameData::StepEconomy()
{
	// First, apply any purchases the player made. These are deferred until now
	// so that prices will not change as you are buying or selling goods.
	for(const auto &[s, purchaseData] : purchases)
	{
		System &system = const_cast<System &>(*s);
		for(const auto &[commodity, count] : purchaseData)
			system.SetSupply(commodity, system.Supply(commodity) - count);
	}
	purchases.clear();

	// Then, have each system generate new goods for local use and trade.
	for(auto &system : objects->systems | views::values)
		system.StepEconomy();

	// Finally, send out the trade goods. This has to be done in a separate step
	// because otherwise whichever systems trade last would already have gotten
	// supplied by the other systems.
	for(auto &system : objects->systems | views::values)
	{
		if(!system.Links().empty())
			for(const Trade::Commodity &commodity : Commodities())
			{
				double supply = system.Supply(commodity.name);
				for(const System *neighbor : system.Links())
				{
					double scale = neighbor->Links().size();
					if(scale)
						supply += neighbor->Exports(commodity.name) / scale;
				}
				system.SetSupply(commodity.name, supply);
			}
	}
}



void GameData::AddPurchase(const System &system, const string &commodity, int tons)
{
	if(tons < 0)
		purchases[&system][commodity] += tons;
}



// Apply the given change to the universe.
void GameData::Change(const DataNode &node, PlayerInfo &player)
{
	objects->Change(node, player);
}



// Update the neighbor lists and other information for all the systems.
// This must be done any time that a change creates or moves a system.
void GameData::UpdateSystems()
{
	objects->UpdateSystems();
}



void GameData::RecomputeWormholeRequirements()
{
	objects->RecomputeWormholeRequirements();
}



void GameData::AddJumpRange(double neighborDistance)
{
	objects->AddJumpRange(neighborDistance);
}



// Re-activate any special persons that were created previously but that are
// still alive.
void GameData::ResetPersons()
{
	objects->ResetPersons();
}



// Mark all persons in the given list as dead.
void GameData::DestroyPersons(const vector<string> &names)
{
	objects->DestroyPersons(names);
}



void GameData::HandleEvent(const ShipEvent &event)
{
	objects->HandleEvent(event);
}



const Set<Color> &GameData::Colors()
{
	return objects->Colors();
}



const Set<Swizzle> &GameData::Swizzles()
{
	return objects->Swizzles();
}



const Set<Confusion> &GameData::Confusions()
{
	return objects->Confusions();
}



const Set<Conversation> &GameData::Conversations()
{
	return objects->Conversations();
}



const Set<Effect> &GameData::Effects()
{
	return objects->Effects();
}



const Set<GameEvent> &GameData::Events()
{
	return objects->Events();
}



const Set<Fleet> &GameData::Fleets()
{
	return objects->Fleets();
}



const Set<FormationPattern> &GameData::Formations()
{
	return objects->Formations();
}



const Set<Galaxy> &GameData::Galaxies()
{
	return objects->Galaxies();
}



const Set<Government> &GameData::Governments()
{
	return objects->Governments();
}



const Set<Hazard> &GameData::Hazards()
{
	return objects->Hazards();
}



const Set<Interface> &GameData::Interfaces()
{
	return objects->Interfaces();
}



const Set<Message::Category> &GameData::MessageCategories()
{
	return objects->messageCategories;
}



const Set<Message> &GameData::Messages()
{
	return objects->messages;
}



const Set<Minable> &GameData::Minables()
{
	return objects->Minables();
}



const Set<Mission> &GameData::Missions()
{
	return objects->Missions();
}



const Set<News> &GameData::SpaceportNews()
{
	return objects->SpaceportNews();
}



const Set<Outfit> &GameData::Outfits()
{
	return objects->Outfits();
}



const Set<Shop<Outfit>> &GameData::Outfitters()
{
	return objects->Outfitters();
}



const Set<Person> &GameData::Persons()
{
	return objects->Persons();
}



const Set<Phrase> &GameData::Phrases()
{
	return objects->Phrases();
}



const Set<Planet> &GameData::Planets()
{
	return objects->Planets();
}



const Set<Shader> &GameData::Shaders()
{
	return objects->Shaders();
}



const Set<Ship> &GameData::Ships()
{
	return objects->Ships();
}



const Set<Test> &GameData::Tests()
{
	return objects->Tests();
}



const Set<TestData> &GameData::TestDataSets()
{
	return objects->TestDataSets();
}



ConditionsStore &GameData::GlobalConditions()
{
	return globalConditions;
}



const Set<Shop<Ship>> &GameData::Shipyards()
{
	return objects->Shipyards();
}



const Set<System> &GameData::Systems()
{
	return objects->Systems();
}



const Set<Wormhole> &GameData::Wormholes()
{
	return objects->Wormholes();
}



const Set<Gamerules> &GameData::GamerulesPresets()
{
	return objects->gamerulesPresets;
}



const Set<ConditionAlias> &GameData::ConditionAliases()
{
	return objects->conditionAliases;
}



const set<string> &GameData::UniverseWormholeRequirements()
{
	return objects->universeWormholeRequirements;
}



const Government *GameData::PlayerGovernment()
{
	return playerGovernment;
}



Politics &GameData::GetPolitics()
{
	return politics;
}



const vector<StartConditions> &GameData::StartOptions()
{
	return objects->StartOptions();
}



const vector<Trade::Commodity> &GameData::Commodities()
{
	return objects->Commodities();
}



const vector<Trade::Commodity> &GameData::SpecialCommodities()
{
	return objects->SpecialCommodities();
}



const StellarObjectSpriteData &GameData::ObjectSpriteData(const Sprite *sprite)
{
	return objects->ObjectSpriteData(sprite);
}



// Strings for combat rating levels, etc.
const string &GameData::Rating(const string &type, int level)
{
	return objects->Rating(type, level);
}



// Collections for ship, bay type, outfit, and other categories.
const CategoryList &GameData::GetCategory(CategoryType type)
{
	return objects->GetCategory(type);
}



const CapacityList &GameData::GetCapacities()
{
	return objects->capacities;
}



const StarField &GameData::Background()
{
	return background;
}



void GameData::StepBackground(const Point &vel, double zoom)
{
	background.Step(vel, zoom);
}



const Point &GameData::GetBackgroundPosition()
{
	return background.Position();
}



void GameData::SetBackgroundPosition(const Point &position)
{
	background.SetPosition(position);
}



void GameData::SetHaze(const Sprite *sprite, bool allowAnimation)
{
	background.SetHaze(sprite, allowAnimation);
}



string GameData::Tooltip(const string &label)
{
	return objects->Tooltip(label);
}



string GameData::HelpMessage(const string &name)
{
	return objects->HelpMessage(name);
}



const map<string, Paragraphs> &GameData::HelpTemplates()
{
	return objects->HelpTemplates();
}



MaskManager &GameData::GetMaskManager()
{
	return maskManager;
}



const TextReplacements &GameData::GetTextReplacements()
{
	return objects->GetTextReplacements();
}



const Gamerules &GameData::GetGamerules()
{
	if(!activeGamerules)
		activeGamerules = objects->gamerulesPresets.Get("Default");

	return *activeGamerules;
}



void GameData::SetGamerules(const Gamerules *gamerules)
{
	activeGamerules = gamerules;
	// This pilot may have different depreciation gamerules than whatever was loaded before,
	// so clear the cache to allow calculations with these gamerules to be accurate.
	Depreciation::InvalidateCache();
}



const Gamerules &GameData::DefaultGamerules()
{
	return *(objects->gamerulesPresets.Get("Default"));
}



void GameData::LoadSources(TaskQueue &queue)
{
	sources.clear();
	sources.push_back(Files::Resources());

	// Make a list of all known plugin paths to allow for the plugins to be loaded according to the specified order.
	// For consistency between the plugin library and the installed plugins,
	// we will strip the zip extension off any zip files, or else use the folder name.
	Set<filesystem::path> foundPlugins;

	vector<filesystem::path> globalPlugins = Files::ListDirectories(Files::GlobalPlugins());
	for(const auto &path : globalPlugins)
		if(PluginManager::IsPlugin(path))
			foundPlugins.Get(path.stem().string())->assign(path);
		// TODO" else if not matching the plugin logic from IsPlugin then remove it and give an error
	// Load unzipped plugins first to give them precedence, then load the zipped plugins.
	globalPlugins = Files::List(Files::GlobalPlugins());
	for(const auto &path : globalPlugins)
		if(path.extension() == ".zip" && PluginManager::IsPlugin(path))
			foundPlugins.Get(path.stem().string())->assign(path);

	vector<filesystem::path> localPlugins = Files::ListDirectories(Files::UserPlugins());
	for(const auto &path : localPlugins)
		if(PluginManager::IsPlugin(path))
			foundPlugins.Get(path.stem().string())->assign(path);
	localPlugins = Files::List(Files::UserPlugins());
	for(const auto &path : localPlugins)
		if(path.extension() == ".zip" && PluginManager::IsPlugin(path))
			foundPlugins.Get(path.stem().string())->assign(path);

	// Sort out the paths according to user-prescribed plugin order.
	// TODO: better behavior in the situation where the plugin gets installed but doesn't pass the IsPlugin test...
	vector<filesystem::path> loadOrder;
	{
		auto plugins = PluginManager::GetInstalledPluginsLocked();
		for(const auto &it : *plugins)
		{
			loadOrder.emplace_back(*foundPlugins.Get(it.first));
			foundPlugins.erase(it.first);
		}
		// Any other plugins are loaded last.
		for(const auto &it : foundPlugins)
			loadOrder.emplace_back(it.second);
	}

	// Load plugins in prescribed order:
	for(const auto &path : loadOrder)
		LoadPlugin(queue, path);
}



map<string, shared_ptr<ImageSet>> GameData::FindImages()
{
	map<string, shared_ptr<ImageSet>> images;
	for(const auto &source : sources)
	{
		// All names will only include the portion of the path that comes after
		// this directory prefix.
		filesystem::path directoryPath = source / "images";

		vector<filesystem::path> imageFiles = Files::RecursiveList(directoryPath);
		for(auto &path : imageFiles)
			if(ImageSet::IsImage(path))
			{
				ImageFileData data(path, directoryPath);

				shared_ptr<ImageSet> &imageSet = images[data.name];
				if(!imageSet)
					imageSet = make_shared<ImageSet>(data.name);
				imageSet->Add(std::move(data));
			}
	}
	return images;
}



// Thread-safe way to draw the menu background.
void GameData::DrawMenuBackground(Panel *panel)
{
	objects->DrawMenuBackground(panel);
}
