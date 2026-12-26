/* PreferencesPanel.cpp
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

// TODO: we don't do anything about a zip that won't load -- no notification to the user in the plugins panel.

#include "PreferencesPanel.h"

#include "text/Alignment.h"
#include "audio/Audio.h"
#include "Color.h"
#include "Command.h"
#include "DialogPanel.h"
#include "Files.h"
#include "text/Font.h"
#include "text/FontSet.h"
#include "GameData.h"
#include "image/ImageFileData.h"
#include "image/ImageSet.h"
#include "Information.h"
#include "Interface.h"
#include "text/Layout.h"
#include "ListDialogPanel.h"
#include "PlayerInfo.h"
#include "Plugin.h"
#include "PluginManager.h"
#include "shader/PointerShader.h"
#include "Preferences.h"
#include "RenderBuffer.h"
#include "image/Sprite.h"
#include "image/SpriteLoadManager.h"
#include "image/SpriteSet.h"
#include "shader/SpriteShader.h"
#include "shader/StarField.h"
#include "text/Table.h"
#include "text/Truncate.h"
#include "UI.h"
#include "text/WrappedText.h"

#include "opengl.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <utility>


using namespace std;

namespace {
	enum Page : char {
		CONTROLS = 'c',
		SETTINGS = 's',
		AUDIO = 'a',
		PLUGINS = 'p',
		LIBRARY = 'l'
	};

	// How many pages of controls and settings there are.
	constexpr int CONTROLS_PAGE_COUNT = 2;
	constexpr int SETTINGS_PAGE_COUNT = 3;

	const map<string, SoundCategory> volumeBars = {
		{"volume", SoundCategory::MASTER},
		{"music volume", SoundCategory::MUSIC},
		{"ui volume", SoundCategory::UI},
		{"anti-missile volume", SoundCategory::ANTI_MISSILE},
		{"weapon volume", SoundCategory::WEAPON},
		{"engine volume", SoundCategory::ENGINE},
		{"afterburner volume", SoundCategory::AFTERBURNER},
		{"jump volume", SoundCategory::JUMP},
		{"explosion volume", SoundCategory::EXPLOSION},
		{"scan volume", SoundCategory::SCAN},
		{"environment volume", SoundCategory::ENVIRONMENT},
		{"alert volume", SoundCategory::ALERT}
	};
}



PreferencesPanel::PreferencesPanel(PlayerInfo &player)
	: player(player),
	tooltip(270, Alignment::LEFT, Tooltip::Direction::DOWN_LEFT, Tooltip::Corner::TOP_LEFT,
		GameData::Colors().Get("tooltip background"), GameData::Colors().Get("medium"))
{
	SetIsFullScreen(true);

	// Set the initial plugin list and description scroll ranges.
	const Interface *pluginUi = GameData::Interfaces().Get("plugins");
	Rectangle pluginListBox = pluginUi->GetBox("plugin list");

	// Note: SetDisplaySize is called here, once, but SetMaxValue will be recalculated as list sizes may change.
	pluginListScroll.SetDisplaySize(pluginListBox.Height());
	Rectangle pluginDescriptionBox = pluginUi->GetBox("plugin description");
	pluginDescriptionScroll.SetDisplaySize(pluginDescriptionBox.Height());

	// Read the list from disk, don't download anything yet.
	PluginManager::LoadUrlList();
}



// Draw this panel.
void PreferencesPanel::Draw()
{
	glClear(GL_COLOR_BUFFER_BIT);
	GameData::Background().Draw(Point());

	Information info;

	for(const auto &[bar, category] : volumeBars)
	{
		double volume = Audio::Volume(category);
		info.SetBar(bar, volume);
		if(volume > .75)
			info.SetCondition(bar + " max");
		else if(volume > .5)
			info.SetCondition(bar + " medium");
		else if(volume > .25)
			info.SetCondition(bar + " low");
		else
			info.SetCondition(bar + " none");
	}

	if(PluginManager::HasChanged())
		info.SetCondition("show plugins changed");
	if(CONTROLS_PAGE_COUNT > 1)
		info.SetCondition("multiple controls pages");
	if(currentControlsPage > 0)
		info.SetCondition("show previous controls");
	if(currentControlsPage + 1 < CONTROLS_PAGE_COUNT)
		info.SetCondition("show next controls");
	if(page == CONTROLS)
	{
		info.SetString("selected controls profile", Command::Name());
		if(Command::HasUnsavedChanges())
			info.SetCondition("show controls changed");
	}
	if(SETTINGS_PAGE_COUNT > 1)
		info.SetCondition("multiple settings pages");
	if(currentSettingsPage > 0)
		info.SetCondition("show previous settings");
	if(currentSettingsPage + 1 < SETTINGS_PAGE_COUNT)
		info.SetCondition("show next settings");
	if(hoverFind)
		info.SetCondition("hover find");
	if(page == PLUGINS || page == LIBRARY)
	{
		// Note: to avoid deadlock, the order of locking the installed and available plugins
		// needs to be consistent (installed before available) to avoid future deadlocks.
		auto iPlugins = PluginManager::GetInstalledPluginsLocked();
		auto aPlugins = PluginManager::GetOnlinePluginsLocked();
		auto *iPlugin = iPlugins->Find(selectedPlugin);
		if(iPlugin && !iPlugin->removed)
			info.SetCondition("plugin installed");
		auto *aPlugin = aPlugins->Find(selectedPlugin);
		if(aPlugin)
		{
			if(iPlugin && !iPlugin->removed && aPlugin->outdated)
				info.SetCondition("can update");
			else if(!iPlugin || iPlugin->removed)
				info.SetCondition("can install");
		}
	}

	GameData::Interfaces().Get("menu background")->Draw(info, this);
	string pageName = (page == CONTROLS ? "controls" : page == SETTINGS ? "settings" : page == AUDIO ? "audio" :
		page == PLUGINS ? "plugins" : "install plugins");
	info.SetCondition("page: " + pageName);
	GameData::Interfaces().Get("preferences")->Draw(info, this);
	GameData::Interfaces().Get(pageName)->Draw(info, this);

	zones.clear();
	prefZones.clear();
	pluginZones.clear();

	if(page == CONTROLS)
	{
		DrawControls();
		DrawTooltips();
	}
	else if(page == SETTINGS)
	{
		DrawSettings();
		DrawTooltips();
	}
	else if(page == AUDIO)
	{
		// The entire audio panel is defined in interfaces, so this is a dummy.
	}
	else if(page == PLUGINS)
		DrawPlugins();
	else if(page == LIBRARY)
		DrawPluginInstalls();
}



void PreferencesPanel::Step()
{
	++step;
	if(step >= 100)
		step = 0;
	queue.ProcessSyncTasks();

	string message = "";
	string failedDownloads = "";
	string finishedDownloads = "";

	// Loop over each future, find completed tasks, and if the string is non-empty pop a Dialog to alert the user.
	auto it = installFeedbacks.begin();
	while(it != installFeedbacks.end())
	{
		if(it->wait_for(chrono::seconds(0)) == future_status::ready)
		{
			string error = it->get();

			if(!error.empty())
			{
				// Update internal states based on special error codes; Then process error codes.
				// Since there can be a race condition between fast fail and ongoing download; when second download
				//  is complete the dialog that it pops will be on top; would like to avoid that.
				if(error.starts_with("redownload:") || error.starts_with("downloaded:"))
				{
					string url = error.substr(error.find(':') + 1);
					if(error.starts_with("redownload:"))
					{
						PluginManager::UpdateUrlStatus(url, PluginManager::Status::FAILED_DOWNLOAD);
						failedDownloads += '\n' + url;
					}
					else if(error.starts_with("downloaded:"))
					{
						finishedDownloads += '\n' + url;
						// If any of the urls are downloaded, then we have a library to show.
						downloadedPluginIndex = true;
						PluginManager::UpdateUrlStatus(url, PluginManager::Status::DOWNLOADED);
						{
							// Upon completion of downloading the plugins (and icons) for a given plugin library,
							// load the plugin icons into memory:
							auto aPlugins = PluginManager::GetOnlinePluginsLocked();
							for(const auto &namePlugin : *aPlugins)
							{
								auto plugin = namePlugin.second;
								if(!plugin.IsValid())
									continue;
								// Load the icon for the plugin, if any.
								auto icon = make_shared<ImageSet>(plugin.GetIconName());
								string iconPath = (Files::Config() / "icons" / (plugin.name + ".png")).string();
								if(Files::Exists(iconPath))
								{
									icon->Add(ImageFileData(iconPath));
									if(!icon->IsEmpty())
									{
										icon->ValidateFrames();
										SpriteLoadManager::LoadSprite(GetUI().AsyncQueue(), icon);
									}
								}
							}
						}
						Resize();
					}
				}
				else
					message += "Error: " + error + '\n';
			}
			else
			{
				if(page == PLUGINS)
					PluginManager::Save();
				else if(page == LIBRARY)
				{
					// After downloading the list, we will need to update the name of the selectedPlugin and redraw.
					selectedPlugin = GetPluginNameByIndex(selected);
					Resize();
				}
			}
			it = installFeedbacks.erase(it);
		}
		else
			++it;
	}

	// Dialog Panel Pop-up strategy:
	//  - If "Downloading..." dialog has not been dismissed by the user, and there is a change,
	//    it will be updated to reflect the remaining in-progress downloads.
	//  - When a plugin library index is successful, display all successful downloads that have
	//    not yet been acknowledged
	//  - If there are any failed downloads, offer a dialog to re-attempt failed downloads.

	// There exist a path, above, which may capture other errors, display those as they happen:
	if(!message.empty())
	{
		GetUI().Push(DialogPanel::Info(message));
		message = "";
	}

	// When the in-progress dialog hasn't already been dismissed, update it when changes are detected.
	// Note: this serves to auto-dismiss as the urls are processed as well.
	if(downloadsInProgressDialog && (!failedDownloads.empty() || !finishedDownloads.empty()))
		ShowDownloadingMessage();

	// Update the success message with any new finished downloads.
	if(!finishedDownloads.empty())
		ShowDownloadSuccessMessage(finishedDownloads);

	// Update the failed download retry with any new failed downloads.
	if(!failedDownloads.empty())
		ShowDownloadRetryOffer(failedDownloads);
}



void PreferencesPanel::UpdateTooltipActivation()
{
	tooltip.UpdateActivationCount();
}



void PreferencesPanel::UpdateTextDisplay()
{
	tooltip.UpdateFontSize();
}



bool PreferencesPanel::KeyDown(SDL_Keycode key, Uint16 mod, const Command &command, bool isNewPress)
{
	postDialogAction = '\0';

	if(static_cast<unsigned>(editing) < zones.size())
	{
		Command::SetKey(zones[editing].Value(), key);
		EndEditing();
		return true;
	}

	if(key == SDLK_DOWN)
		HandleDown(mod);
	else if(key == SDLK_UP)
		HandleUp(mod);
	else if(key == SDLK_RETURN || ((key == 'i' || key == 'u') && page == LIBRARY))
		HandleConfirm();
	else if(key == 'b' || command.Has(Command::MENU) || (key == 'w' && (mod & (KMOD_CTRL | KMOD_GUI))))
	{
		if(page != CONTROLS || CheckExit('b'))
		{
			if(PluginManager::DownloadingInBackground())
				GetUI().Push(DialogPanel::CallFunctionIfOk(this, &PreferencesPanel::Exit,
					"There are active downloads still in progress, exiting to the menu will abort them!"));
			else
				Exit();
		}
	}
	else if(key == CONTROLS || key == SETTINGS || key == AUDIO)
	{
		if(page != CONTROLS || CheckExit(key))
			page = key;

		hoverItem.clear();
		selected = 0;

		// Make sure the render buffers are initialized and are aware of the current UI scale.
		Resize();
	}
	else if(key == 'o' && page == PLUGINS)
		Files::OpenUserPluginFolder();
	else if((key == 'd' || key == SDLK_DELETE) && (page == PLUGINS || page == LIBRARY))
		GetUI().Push(DialogPanel::CallFunctionIfOk(this, &PreferencesPanel::DeletePlugin,
			"Do you really want to delete this plugin?"));
	else if((key == 'n' || key == SDLK_PAGEUP)
		&& ((page == CONTROLS && currentControlsPage < CONTROLS_PAGE_COUNT - 1)
		|| (page == SETTINGS && currentSettingsPage < SETTINGS_PAGE_COUNT - 1)))
	{
		if(page == CONTROLS)
			++currentControlsPage;
		else
			++currentSettingsPage;
		selected = 0;
		selectedItem.clear();
	}
	else if((key == 'r' || key == SDLK_PAGEDOWN)
		&& ((page == CONTROLS && currentControlsPage > 0) || (page == SETTINGS && currentSettingsPage > 0)))
	{
		if(page == CONTROLS)
			--currentControlsPage;
		else
			--currentSettingsPage;
		selected = 0;
		selectedItem.clear();
	}
	else if((key == 'x' || key == SDLK_DELETE) && (page == CONTROLS || page == SETTINGS))
	{
		if(page == CONTROLS && !zones[latest].Value().Has(Command::MENU))
			Command::SetKey(zones[latest].Value(), 0);
		else if(page == SETTINGS && !hoverItem.empty())
			Preferences::Reset(hoverItem);
	}
	else if(key == 'e' && page == CONTROLS)
		SelectProfile();
	else if(key == SDLK_PAGEUP && (page == PLUGINS || page == LIBRARY))
	{
		selected = max(0, selected - 20);
		selectedPlugin = GetPluginNameByIndex(selected);
		Resize();
	}
	else if(key == SDLK_PAGEDOWN && (page == PLUGINS || page == LIBRARY))
	{
		{
			auto plugins = (page == PLUGINS) ? PluginManager::GetInstalledPluginsLocked() :
				PluginManager::GetOnlinePluginsLocked();
			selected = min(plugins->size() - 1, selected + 20);
		}
		selectedPlugin = GetPluginNameByIndex(selected);
		Resize();
	}
	else if(key == 'f' && (page == PLUGINS || page == LIBRARY))
		GetUI().Push(DialogPanel::RequestString(this, &PreferencesPanel::DoSearch, "Search for:", searchFor,
			Truncate::NONE, true));
	else if(key == LIBRARY || key == PLUGINS)
	{
		page = key;
		hoverItem.clear();
		selected = 0;
		// Draw has not been called yet, so we cannot use the pluginZones to determine what is at index 0.
		// Also, we might just now have downloaded the index for the available plugins.
		selectedPlugin = GetPluginNameByIndex(selected);

		if(page == LIBRARY && !downloadedPluginIndex)
			AskToDownloadPluginLists({});

		// Make sure the render buffers are initialized and are aware of the current UI scale.
		Resize();
	}
	else if(key == 'r' && page == LIBRARY)
		ShowPluginLibraryUrls();
	else
		return false;

	return true;
}



bool PreferencesPanel::Click(int x, int y, MouseButton button, int clicks)
{
	if(button != MouseButton::LEFT)
		return false;
	EndEditing();

	Point point(x, y);
	const Interface *preferencesUI = GameData::Interfaces().Get("preferences");
	Rectangle volumeBox = preferencesUI->GetBox("volume box");
	if(volumeBox.Contains(point))
	{
		double barSize = preferencesUI->GetValue("master volume bar size");
		double volume = (volumeBox.Center().Y() - point.Y()) / barSize + .5;

		Audio::SetVolume(volume, SoundCategory::MASTER);
		Audio::Play(Audio::Get("warder"), SoundCategory::MASTER);
		return true;
	}

	if(page == CONTROLS)
	{
		for(unsigned index = 0; index < zones.size(); ++index)
			if(zones[index].Contains(point))
			{
				if(zones[index].Value().Has(Command::MENU))
					GetUI().Push(DialogPanel::CallFunctionIfOk([this, index]()
						{
							this->editing = this->selected = index;
							GetUI().SetCaptureAllKeyboardInput(true);
						},
						"Rebinding this key will change the keypress you need to access this menu. "
						"You really shouldn't rebind this unless needed.", true));
				else
				{
					editing = selected = index;
					GetUI().SetCaptureAllKeyboardInput(true);
				}
			}
	}
	else if(page == SETTINGS)
	{
		for(const auto &zone : prefZones)
			if(zone.Contains(point))
			{
				HandleSettingsString(zone.Value());
				break;
			}
	}
	else if(page == PLUGINS || page == LIBRARY)
	{
		// Don't handle clicks outside of the clipped area.
		const Interface *pluginUi = GameData::Interfaces().Get("plugins");
		Rectangle pluginListBox = pluginUi->GetBox("plugin list");
		if(pluginListBox.Contains(point))
		{
			int index = 0;
			for(const auto &zone : pluginZones)
			{
				if(zone.Contains(point) && selectedPlugin != zone.Value())
				{
					selectedPlugin = zone.Value();
					selected = index;
					RenderSelectedPluginDescription();
					break;
				}
				index++;
			}
		}
	}
	else if(page == AUDIO)
	{
		const Interface *audioUI = GameData::Interfaces().Get("audio");
		double barSize = audioUI->GetValue("volume bar size");
		for(const auto &[name, category] : volumeBars)
		{
			if(category != SoundCategory::MASTER)
			{
				Rectangle barZone = audioUI->GetBox(name + " box");
				if(barZone.Contains(point))
				{
					double volume = (point.X() - barZone.Center().X()) / barSize + .5;
					Audio::SetVolume(volume, category);
					Audio::Play(Audio::Get("warder"), category);
					return true;
				}
			}
		}
	}

	return true;
}



bool PreferencesPanel::Hover(int x, int y)
{
	hoverItem.clear();
	tooltip.Clear();

	hover = -1;
	for(unsigned index = 0; index < zones.size(); ++index)
	{
		const auto &zone = zones[index];
		if(zone.Contains(hoverPoint))
		{
			hover = index;
			tooltip.SetZone(zone);
		}
	}

	for(const auto &zone : prefZones)
		if(zone.Contains(hoverPoint))
		{
			hoverItem = zone.Value();
			tooltip.SetZone(zone);
		}

	for(const auto &zone : pluginZones)
		if(zone.Contains(hoverPoint))
		{
			hoverItem = zone.Value();
			tooltip.SetZone(zone);
		}

	if(page == PLUGINS || page == LIBRARY)
	{
		const Interface *preferencesUI = GameData::Interfaces().Get("install plugins");
		Rectangle findIcon = preferencesUI->GetBox("find button");
		if(findIcon.Contains(hoverPoint))
			hoverFind = true;
		else
			hoverFind = false;
	}

	return true;
}



// Change the value being hovered over in the direction of the scroll.
bool PreferencesPanel::Scroll(double dx, double dy)
{
	if(!dy)
		return false;

	if(page == SETTINGS && !hoverItem.empty())
	{
		Preferences::Scroll(hoverItem, dy);
		return true;
	}
	else if(page == PLUGINS || page == LIBRARY)
	{
		const Interface *ui = GameData::Interfaces().Get("plugins");
		const Rectangle &pluginBox = ui->GetBox("plugin list");
		const Rectangle &descriptionBox = ui->GetBox("plugin description");

		if(pluginBox.Contains(hoverPoint))
		{
			pluginListScroll.Scroll(-dy * Preferences::ScrollSpeed());
			return true;
		}
		else if(descriptionBox.Contains(hoverPoint) && pluginDescriptionBuffer)
		{
			pluginDescriptionScroll.Scroll(-dy * Preferences::ScrollSpeed());
			return true;
		}
	}
	return false;
}



bool PreferencesPanel::Drag(double dx, double dy)
{
	if(page == PLUGINS || page == LIBRARY)
	{
		const Interface *ui = GameData::Interfaces().Get("plugins");
		const Rectangle &pluginBox = ui->GetBox("plugin list");
		const Rectangle &descriptionBox = ui->GetBox("plugin description");

		if(pluginBox.Contains(hoverPoint))
		{
			// Steps is zero so that we don't animate mouse drags.
			pluginListScroll.Scroll(-dy, 0);
			return true;
		}
		else if(descriptionBox.Contains(hoverPoint))
		{
			// Steps is zero so that we don't animate mouse drags.
			pluginDescriptionScroll.Scroll(-dy, 0);
			return true;
		}
	}
	return false;
}



void PreferencesPanel::Resize()
{
	if(page == PLUGINS || page == LIBRARY)
	{
		const Interface *pluginUi = GameData::Interfaces().Get("plugins");
		Rectangle pluginListBox = pluginUi->GetBox("plugin list");
		pluginListClip = make_unique<RenderBuffer>(pluginListBox.Dimensions());
		Draw();
		RenderSelectedPluginDescription();
		ScrollSelectedPlugin();
	}
}



void PreferencesPanel::EndEditing()
{
	editing = -1;
	GetUI().SetCaptureAllKeyboardInput(false);
}



void PreferencesPanel::DrawControls()
{
	const Color &back = *GameData::Colors().Get("faint");
	const Color &dim = *GameData::Colors().Get("dim");
	const Color &medium = *GameData::Colors().Get("medium");
	const Color &bright = *GameData::Colors().Get("bright");

	// Colors for highlighting.
	const Color &warning = *GameData::Colors().Get("warning conflict");
	const Color &noCommand = *GameData::Colors().Get("warning no command");

	if(selected != oldSelected)
		latest = selected;
	if(hover != oldHover)
		latest = hover;

	oldSelected = selected;
	oldHover = hover;

	Table table;
	table.AddColumn(-115, {230, Alignment::LEFT});
	table.AddColumn(115, {230, Alignment::RIGHT});
	table.SetUnderline(-120, 120);

	int firstY = -248;
	table.DrawAt(Point(-130, firstY));

	// About CONTROLS pagination
	// * A NONE command means that a string from CATEGORIES should be drawn
	//   instead of a command.
	// * A '\t' category string indicates that the first column on this page has
	//   ended, and the next line should be drawn at the start of the next
	//   column.
	// * A '\n' category string indicates that this page is complete, no further
	//   lines should be drawn on this page.
	// * The namespace variable CONTROLS_PAGE_COUNT should be updated to the max
	//   page count (count of '\n' characters plus one).
	static const string CATEGORIES[] = {
		"Keyboard Navigation",
		"Fleet",
		"\t",
		"Targeting",
		"Weapons",
		"\n",
		"Interface"
	};
	const string *category = CATEGORIES;
	static const Command COMMANDS[] = {
		Command::NONE,
		Command::FORWARD,
		Command::LEFT,
		Command::RIGHT,
		Command::BACK,
		Command::AFTERBURNER,
		Command::AUTOSTEER,
		Command::LAND,
		Command::JUMP,
		Command::NONE,
		Command::DEPLOY,
		Command::FIGHT,
		Command::HOLD_FIRE,
		Command::GATHER,
		Command::HOLD_POSITION,
		Command::AMMO,
		Command::HARVEST,
		Command::SCAN_ORDER,
		Command::NONE,
		Command::NONE,
		Command::NEAREST,
		Command::TARGET,
		Command::HAIL,
		Command::BOARD,
		Command::NEAREST_ASTEROID,
		Command::SCAN,
		Command::NONE,
		Command::PRIMARY,
		Command::TURRET_TRACKING,
		Command::SELECT,
		Command::SECONDARY,
		Command::CLOAK,
		Command::MOUSE_TURNING_HOLD,
		Command::AIM_TURRET_HOLD,
		Command::NONE,
		Command::NONE,
		Command::MENU,
		Command::MAP,
		Command::INFO,
		Command::FULLSCREEN,
		Command::FASTFORWARD,
		Command::PAUSE,
		Command::HELP,
		Command::MESSAGE_LOG,
		Command::PERFORMANCE_DISPLAY
	};

	int page = 0;
	for(const Command &command : COMMANDS)
	{
		string categoryString;
		if(!command)
		{
			if(category != end(CATEGORIES))
				categoryString = *category++;
			else
				table.Advance();
			// Check if this is a page break.
			if(categoryString == "\n")
			{
				++page;
				continue;
			}
		}
		// Check if this command is on the page being displayed.
		// If this command isn't on the page being displayed, check if it is on an earlier page.
		// If it is, continue to the next command.
		// Otherwise, this command is on a later page,
		// do not continue as no further commands are to be displayed.
		if(page < currentControlsPage)
			continue;
		else if(page > currentControlsPage)
			break;
		if(!command)
		{
			// Check if this is a column break.
			if(categoryString == "\t")
			{
				table.DrawAt(Point(130, firstY));
				continue;
			}
			table.DrawGap(10);
			table.DrawUnderline(medium);
			table.Draw(categoryString, bright);
			table.Draw("Key", bright);
			table.DrawGap(5);
		}
		else
		{
			int index = zones.size();
			// Mark conflicts.
			bool isFastForwardSyncToCapsLock = command.Has(Command::FASTFORWARD)
				&& Preferences::GetFastForwardCapsLockSync() == Preferences::FastForwardCapsLockSync::ALWAYS;
			bool isConflicted = command.HasConflict() && !isFastForwardSyncToCapsLock;
			bool isEmpty = !command.HasBinding() && !isFastForwardSyncToCapsLock;
			bool isEditing = (index == editing);
			if(isConflicted || isEditing || isEmpty)
			{
				table.SetHighlight(56, 120);
				table.DrawHighlight(isEditing ? dim : isEmpty ? noCommand : warning);
			}

			// Mark the selected row.
			bool isHovering = (index == hover && !isEditing);
			if(!isHovering && index == selected)
			{
				auto textWidth = FontSet::Get(14).Width(command.Description());
				table.SetHighlight(-120, textWidth - 110);
				table.DrawHighlight(back);
			}

			// Highlight whichever row the mouse hovers over.
			table.SetHighlight(-120, 120);
			if(isHovering)
			{
				table.DrawHighlight(back);
				hoverItem = command.Description();
			}

			zones.emplace_back(table.GetCenterPoint(), table.GetRowSize(), command);

			const Color &keyColor = isFastForwardSyncToCapsLock ? dim : medium;
			const Color &descColor = isFastForwardSyncToCapsLock ? dim : medium;
			table.Draw(command.Description(), descColor);
			table.Draw(command.KeyName(), isEditing ? bright : keyColor);
		}
	}
}



void PreferencesPanel::DrawSettings()
{
	const Color &back = *GameData::Colors().Get("faint");
	const Color &dim = *GameData::Colors().Get("dim");
	const Color &medium = *GameData::Colors().Get("medium");
	const Color &bright = *GameData::Colors().Get("bright");

	Table table;
	table.AddColumn(-115, {230, Alignment::LEFT});
	table.AddColumn(115, {230, Alignment::RIGHT});
	table.SetUnderline(-120, 120);

	int firstY = -248;
	table.DrawAt(Point(-130, firstY));

	// About SETTINGS pagination
	// * An empty string indicates that a category has ended.
	// * A '\t' character indicates that the first column on this page has
	//   ended, and the next line should be drawn at the start of the next
	//   column.
	// * A '\n' character indicates that this page is complete, no further lines
	//   should be drawn on this page.
	// * In all three cases, the first non-special string will be considered the
	//   category heading and will be drawn differently to normal setting
	//   entries.
	// * The namespace variable SETTINGS_PAGE_COUNT should be updated to the max
	//   page count (count of '\n' characters plus one).
	static const string SETTINGS[] = {
		"Display",
		Preferences::ZOOM_FACTOR_MAIN,
		Preferences::ZOOM_FACTOR_VIEW,
		Preferences::FONT_SIZE,
		Preferences::TEXT_ALIGNMENT,
		Preferences::FULLSCREEN,
		Preferences::BLOCK_SCREEN_SAVER,
		Preferences::VSYNC,
		"",
		"Graphics",
		Preferences::CAMERA_ACCELERATION,
		Preferences::MOTION_BLUR,
		Preferences::DRAW_BACKGROUND_HAZE,
		Preferences::DRAW_STARFIELD,
		Preferences::FIXED_STARFIELD_ZOOM,
		Preferences::PARALLAX,
		Preferences::ANIMATE_MENU_BACKGROUND,
		Preferences::SHOW_HYPERSPACE_FLASH,
		Preferences::EXTENDED_JUMP_EFFECTS,
		Preferences::SHIP_OUTLINES_CLOAKED,
		Preferences::TEXTURE_FILTERING,
		"\t",
		"Performance",
		Preferences::SHOW_PERFORMANCE_METRICS,
		Preferences::REDUCE_LARGE_GRAPHICS,
		Preferences::SHIP_OUTLINES_SHOP,
		Preferences::SHIP_OUTLINES_HUD,
		"",
		"Map",
		Preferences::MAP_DEADLINE_BLINK_BY_DISTANCE,
		Preferences::MAP_HIDE_UNEXPLORED,
		Preferences::MAP_SHOW_ESCORTS,
		Preferences::MAP_SHOW_OUTFITS,
		Preferences::MAP_PARENTHESIZE_PROFIT,
		"",
		"Trading",
		Preferences::TRADE_SELL_OUTFITS_WITHOUT_SHOP,
		Preferences::TRADE_CONFIRM_OUTFITS,
		Preferences::TRADE_CONFIRM_MINABLES,
		"",
		"Gameplay",
		Preferences::TRIBUTE_CONFIRMATION,
		"\n",
		"Flagship Behavior",
		Preferences::MOUSE_CONTROL_FLAGSHIP,
		Preferences::CONTROL_FLAGSHIP_WITH_ORDERS,
		Preferences::MOUSE_CONTROL_TURRETS,
		Preferences::AUTO_AIM,
		Preferences::AUTO_FIRE,
		Preferences::ASTEROID_TARGETING,
		Preferences::BOARDING_TARGET_PRIORITY,
		Preferences::REHIRE_LOST_CREW,
		Preferences::AUTO_UNPARK_FLAGSHIP,
		Preferences::FLAGSHIP_SPACE_PRIORITY,
		"",
		"Fleet Behavior",
		Preferences::TURRETS_FOCUS_FIRE,
		Preferences::ESCORT_AMMO_USAGE,
		Preferences::ESCORT_REGENERATING_AMMO_USAGE,
		Preferences::FLOTSAM_COLLECTION,
		Preferences::FIGHTERS_REPAIR_IN,
		Preferences::DAMAGED_FIGHTERS_RETREAT,
		Preferences::FIGHTERS_TRANSFER_CARGO,
		Preferences::AMMO_REFILL,
		"\t",
		"HUD",
		Preferences::STATUS_OVERLAYS_ALL,
		Preferences::STATUS_OVERLAYS_FLAGSHIP,
		Preferences::STATUS_OVERLAYS_ESCORT,
		Preferences::STATUS_OVERLAYS_ENEMY,
		Preferences::STATUS_OVERLAYS_NEUTRAL,
		Preferences::HUD_MISSILE_OVERLAY,
		Preferences::HUD_TURRET_OVERLAY,
		Preferences::HUD_ASTEROID_OVERLAY,
		Preferences::SHIP_HIGHLIGHTS,
		Preferences::HUD_ROTATE_FLAGSHIP,
		Preferences::HUD_PLANET_LABELS,
		Preferences::MINIMAP_DISPLAY,
		Preferences::HUD_CLICKABLE_RADAR,
		Preferences::ALERT_INDICATOR,
		Preferences::HUD_EXTRA_STATUS_MSGS,
		"\n",
		"Other",
		Preferences::UNDERLINE_SHORTCUTS,
		Preferences::REACTIVATE_HELP,
		Preferences::INTERRUPT_FAST_FORWARD,
		Preferences::FF_CAPSLOCK_SYNC,
		Preferences::LANDING_ZOOM,
		Preferences::SCROLL_SPEED,
		Preferences::TOOLTIP_ACTIVATION_TIME,
		Preferences::DATE_FORMAT,
		Preferences::DESTINATION_NOTIFICATION,
		Preferences::SAVE_MSG_LOGS,
#ifdef _WIN32
		"\t",
		"Windows Options",
		Preferences::TITLE_BAR_THEME,
		Preferences::WINDOW_ROUNDING
#endif
	};

	bool isCategory = true;
	int page = 0;
	for(const string &setting : SETTINGS)
	{
		// Check if this is a page break.
		if(setting == "\n")
		{
			++page;
			continue;
		}
		// Check if this setting is on the page being displayed.
		// If this setting isn't on the page being displayed, check if it is on an earlier page.
		// If it is, continue to the next setting.
		// Otherwise, this setting is on a later page,
		// do not continue as no further settings are to be displayed.
		if(page < currentSettingsPage)
			continue;
		if(page > currentSettingsPage)
			break;
		// Check if this is a category break or column break.
		if(setting.empty() || setting == "\t")
		{
			isCategory = true;
			if(!setting.empty())
				table.DrawAt(Point(130, firstY));
			continue;
		}

		if(isCategory)
		{
			isCategory = false;
			table.DrawGap(10);
			table.DrawUnderline(medium);
			table.Draw(setting, bright);
			table.Advance();
			table.DrawGap(5);
			continue;
		}

		// Record where this setting is displayed, so the user can click on it.
		// Temporarily reset the row's size so the click zone can cover the entire preference.
		table.SetHighlight(-120, 120);
		prefZones.emplace_back(table.GetCenterPoint(), table.GetRowSize(), setting);

		const string &displayName = Preferences::DisplayName(setting);
		if(setting == hoverItem)
		{
			table.SetHighlight(-120, 120);
			table.DrawHighlight(back);
		}
		else if(setting == selectedItem)
		{
			auto width = FontSet::Get(14).Width(displayName);
			table.SetHighlight(-120, width - 110);
			table.DrawHighlight(back);
		}

		// Get the text for this setting. Setting "isOn"
		// draws the setting "bright" (i.e. the setting is active).
		auto [text, isOn] = Preferences::DisplayValue(setting);
		table.Draw(displayName, isOn ? medium : dim);
		table.Draw(text, isOn ? bright : medium);
	}

	// Sync the currently selected item after the preferences map has been populated.
	if(selectedItem.empty())
		selectedItem = prefZones.at(selected).Value();
}



void PreferencesPanel::DrawPlugins()
{
	const Color &back = *GameData::Colors().Get("faint");
	const Color &medium = *GameData::Colors().Get("medium");
	const Color &bright = *GameData::Colors().Get("bright");
	const Color &restart = *GameData::Colors().Get("plugin reload required");
	const Interface *pluginUI = GameData::Interfaces().Get("plugins");

	const Sprite *box[2] = { SpriteSet::Get("ui/unchecked"), SpriteSet::Get("ui/checked") };
	const Sprite *spriteDown = SpriteSet::Get("ui/sort descending");
	const Sprite *spriteUp = SpriteSet::Get("ui/sort ascending");

	// Animate scrolling.
	pluginListScroll.Step();

	// Switch render target to pluginListClip. Until target is destroyed or
	// deactivated, all opengl commands will be drawn there instead.
	auto target = pluginListClip->SetTarget();
	Rectangle pluginListBox = pluginUI->GetBox("plugin list");

	Table table;
	table.AddColumn(
		pluginListClip->Left() + 20,
		Layout(pluginListBox.Width() - 60, Truncate::MIDDLE)
	);
	table.SetUnderline(pluginListClip->Left() + 20, pluginListClip->Right());

	int firstY = pluginListClip->Top();
	table.DrawAt(Point(0, firstY - static_cast<int>(pluginListScroll.AnimatedValue())));

	auto iPlugins = PluginManager::GetInstalledPluginsLocked();
	pluginListScroll.SetMaxValue(iPlugins->size() * 20);
	int i = 0;
	for(const auto &it : *iPlugins)
	{
		const auto &plugin = it.second;
		if(!plugin.IsValid())
			continue;

		pluginZones.emplace_back(pluginListBox.Center() + table.GetCenterPoint(), table.GetRowSize(), plugin.name);

		Point corner;
		Rectangle boundsUp;
		Rectangle boundsDown;
		bool isSelected = (plugin.name == selectedPlugin);
		if(isSelected || plugin.name == hoverItem)
		{
			table.DrawHighlight(back);

			// For the selected Plugin, draw the sprites for the Up/Down buttons for re-ordering the Plugin load order.
			corner = table.GetRowBounds().TopRight() - Point(40., 0.);
			boundsUp = Rectangle::FromCorner(corner, Point(20., 20.));
			SpriteShader::Draw(spriteUp, boundsUp.Center());

			corner = table.GetRowBounds().TopRight() - Point(20., 0.);
			boundsDown = Rectangle::FromCorner(corner, Point(20., 20.));
			SpriteShader::Draw(spriteDown, boundsDown.Center());
		}

		const Sprite *sprite = plugin.removed ? (plugin.inUse ? SpriteSet::Get("ui/error") : box[0]) :
			box[plugin.desiredState];
		// Draw the sprite. Not all these sprites are 20x20, but we will center them all as if they were.
		corner = table.GetRowBounds().TopLeft() - Point(20., 0.);
		Rectangle spriteBounds = Rectangle::FromCorner(corner, Point(20., 20.));
		SpriteShader::Draw(sprite, spriteBounds.Center());

		if(plugin.HasChanged())
		{
			table.Draw(plugin.name, isSelected ? Color::Multiply(1.2, restart) : restart);
			// Plugins that are inUse and have been removed will stay in the list because a restart is required.
			if(plugin.removed)
				table.DrawStrikethrough(isSelected ? Color::Multiply(1.2, restart) : restart);
		}
		else
			table.Draw(plugin.name, isSelected ? bright : medium);

		// Only include the zone as clickable if it's within the drawing area.
		bool displayed = table.GetPoint().Y() > pluginListClip->Top() - 20 &&
			table.GetPoint().Y() < pluginListClip->Bottom() - table.GetRowBounds().Height() + 20;

		if(displayed)
		{
			Rectangle zoneBounds = spriteBounds + pluginListBox.Center();
			AddZone(zoneBounds, [name = plugin.name](){ PluginManager::TogglePlugin(name); });
			if(isSelected || plugin.name == hoverItem)
			{
				AddZone(boundsUp + pluginListBox.Center(), [this, i]
				{
					selected = PluginManager::Move(i, -1);
					selectedPlugin = GetPluginNameByIndex(selected);
					RenderSelectedPluginDescription();
				});
				AddZone(boundsDown + pluginListBox.Center(), [this, i]
				{
					selected = PluginManager::Move(i, 1);
					selectedPlugin = GetPluginNameByIndex(selected);
					RenderSelectedPluginDescription();
				});
			}
		}

		++i;
	}

	// Switch back to normal opengl operations.
	target.Deactivate();

	pluginListClip->SetFadePadding(
		pluginListScroll.IsScrollAtMin() ? 0 : 20,
		pluginListScroll.IsScrollAtMax() ? 0 : 20
	);

	// Draw the scrolled and clipped plugin list to the screen.
	pluginListClip->Draw(pluginListBox.Center());
	const Point UP{0, -1};
	const Point DOWN{0, 1};
	const Point POINTER_OFFSET{0, 5};
	if(pluginListScroll.Scrollable())
	{
		// Draw up and down pointers, mostly to indicate when scrolling
		// is possible, but might as well make them clickable too.
		Rectangle topRight({pluginListBox.Right(), pluginListBox.Top() + POINTER_OFFSET.Y()}, {20.0, 20.0});
		PointerShader::Draw(topRight.Center(), UP,
			10.f, 10.f, 5.f, Color(pluginListScroll.IsScrollAtMin() ? .2f : .8f, 0.f));
		AddZone(topRight, [&]() { pluginListScroll.Scroll(-Preferences::ScrollSpeed()); });

		Rectangle bottomRight(pluginListBox.BottomRight() - POINTER_OFFSET, {20.0, 20.0});
		PointerShader::Draw(bottomRight.Center(), DOWN,
			10.f, 10.f, 5.f, Color(pluginListScroll.IsScrollAtMax() ? .2f : .8f, 0.f));
		AddZone(bottomRight, [&]() { pluginListScroll.Scroll(Preferences::ScrollSpeed()); });
	}

	// Draw the pre-rendered plugin description, if applicable.
	if(pluginDescriptionBuffer)
	{
		pluginDescriptionScroll.Step();

		pluginDescriptionBuffer->SetFadePadding(
			pluginDescriptionScroll.IsScrollAtMin() ? 0 : 20,
			pluginDescriptionScroll.IsScrollAtMax() ? 0 : 20
		);

		Rectangle descriptionBox = pluginUI->GetBox("plugin description");
		pluginDescriptionBuffer->Draw(
			descriptionBox.Center(),
			descriptionBox.Dimensions(),
			Point(0, static_cast<int>(pluginDescriptionScroll.AnimatedValue()))
		);

		if(pluginDescriptionScroll.Scrollable())
		{
			// Draw up and down pointers, mostly to indicate when
			// scrolling is possible, but might as well make them
			// clickable too.
			Rectangle topRight({descriptionBox.Right(), descriptionBox.Top() + POINTER_OFFSET.Y()}, {20.0, 20.0});
			PointerShader::Draw(topRight.Center(), UP,
				10.f, 10.f, 5.f, Color(pluginDescriptionScroll.IsScrollAtMin() ? .2f : .8f, 0.f));
			AddZone(topRight, [&]() { pluginDescriptionScroll.Scroll(-Preferences::ScrollSpeed()); });

			Rectangle bottomRight(descriptionBox.BottomRight() - POINTER_OFFSET, {20.0, 20.0});
			PointerShader::Draw(bottomRight.Center(), DOWN,
				10.f, 10.f, 5.f, Color(pluginDescriptionScroll.IsScrollAtMax() ? .2f : .8f, 0.f));
			AddZone(bottomRight, [&]() { pluginDescriptionScroll.Scroll(Preferences::ScrollSpeed()); });
		}
	}
}



void PreferencesPanel::DrawPluginInstalls()
{
	if(!downloadedPluginIndex)
		return;

	const Color &back = *GameData::Colors().Get("faint");
	const Color &medium = *GameData::Colors().Get("medium");
	const Color &bright = *GameData::Colors().Get("bright");
	const Color &outdated = *GameData::Colors().Get("plugin outdated");
	const Color &restart = *GameData::Colors().Get("plugin reload required");
	const Interface *pluginUI = GameData::Interfaces().Get("plugins");

	// Animate scrolling.
	pluginListScroll.Step();

	// Switch render target to pluginListClip. Until target is destroyed or
	// deactivated, all opengl commands will be drawn there instead.
	auto target = pluginListClip->SetTarget();
	Rectangle pluginListBox = pluginUI->GetBox("plugin list");

	Table table;
	table.AddColumn(
		pluginListClip->Left() + 20,
		Layout(pluginListBox.Width() - 20, Truncate::MIDDLE)
	);
	table.SetUnderline(pluginListClip->Left() + 20, pluginListClip->Right());

	int firstY = pluginListClip->Top();
	table.DrawAt(Point(0, firstY - static_cast<int>(pluginListScroll.AnimatedValue())));

	int i = 0;

	// Note: to avoid deadlock, the order of locking the installed and available plugins
	// needs to be consistent (installed before available) to avoid future deadlocks.
	auto iPlugins = PluginManager::GetInstalledPluginsLocked();
	auto aPlugins = PluginManager::GetOnlinePluginsLocked();
	pluginListScroll.SetMaxValue(aPlugins->size() * 20);
	for(const auto &it : *aPlugins)
	{
		const auto &plugin = it.second;
		if(!plugin.IsValid())
			continue;

		pluginZones.emplace_back(pluginListBox.Center() + table.GetCenterPoint(), table.GetRowSize(), plugin.name);

		bool isSelected = (plugin.name == selectedPlugin);
		if(isSelected || plugin.name == hoverItem)
			table.DrawHighlight(back);

		auto *installedPlugin = iPlugins->Find(plugin.name);

		// When selected, we typically increase the brightness of the text, however we are using text color
		// to represent various states results in a need to do things a little differently here.
		Color color;

		const Sprite *sprite;
		if(PluginManager::IsDownloading(plugin.name))
		{
			color = Color::Multiply(step / 50. + .25, bright);
			sprite = SpriteSet::Get("ui/expanded");
		}
		else if(plugin.outdated)
		{
			color = isSelected ? Color::Multiply(1.2, outdated) : outdated;
			sprite = SpriteSet::Get("ui/tactical/turn");
		}
		else if(installedPlugin && !installedPlugin->removed)
		{
			color = installedPlugin->HasChanged() ? restart : bright;
			sprite = SpriteSet::Get("ui/checked");
		}
		else
		{
			color = isSelected ? bright : medium;
			sprite = SpriteSet::Get("ui/unchecked");
		}

		// Draw the sprite. Not all these sprites are 20x20, but we will center them all as if they were.
		const Point topLeft = table.GetRowBounds().TopLeft() - Point(20., 0.);
		Rectangle spriteBounds = Rectangle::FromCorner(topLeft, Point(20., 20.));
		SpriteShader::Draw(sprite, spriteBounds.Center());

		table.Draw(plugin.name, color);

		// Only include the zone as clickable if it's within the drawing area.
		bool displayed = table.GetPoint().Y() > pluginListClip->Top() - 20 &&
			table.GetPoint().Y() < pluginListClip->Bottom() - table.GetRowBounds().Height() + 20;
		if(displayed && !PluginManager::IsDownloading(plugin.name))
		{
			if(plugin.outdated || !installedPlugin)
			{
				// Can install - clicking the icon will do so.
				AddZone(spriteBounds + pluginListBox.Center(), [this, i]()
				{
					selected = i;
					selectedPlugin = GetPluginNameByIndex(selected);
					RenderSelectedPluginDescription();
					HandleConfirm();
				});
			}
			else
			{
				AddZone(spriteBounds + pluginListBox.Center(), [this, i]()
				{
					selected = i;
					selectedPlugin = GetPluginNameByIndex(selected);
					RenderSelectedPluginDescription();
				});
			}
		}
		++i;
	}

	// Switch back to normal opengl operations.
	target.Deactivate();

	pluginListClip->SetFadePadding(
		pluginListScroll.IsScrollAtMin() ? 0 : 20,
		pluginListScroll.IsScrollAtMax() ? 0 : 20
	);

	// Draw the scrolled and clipped plugin list to the screen.
	pluginListClip->Draw(pluginListBox.Center());
	const Point UP{0, -1};
	const Point DOWN{0, 1};
	const Point POINTER_OFFSET{0, 5};
	if(pluginListScroll.Scrollable())
	{
		// Draw up and down pointers, mostly to indicate when scrolling
		// is possible, but might as well make them clickable too.
		Rectangle topRight({pluginListBox.Right(), pluginListBox.Top() + POINTER_OFFSET.Y()}, {20.0, 20.0});
		PointerShader::Draw(topRight.Center(), UP,
			10.f, 10.f, 5.f, Color(pluginListScroll.IsScrollAtMin() ? .2f : .8f, 0.f));
		AddZone(topRight, [&]() { pluginListScroll.Scroll(-Preferences::ScrollSpeed()); });

		Rectangle bottomRight(pluginListBox.BottomRight() - POINTER_OFFSET, {20.0, 20.0});
		PointerShader::Draw(bottomRight.Center(), DOWN,
			10.f, 10.f, 5.f, Color(pluginListScroll.IsScrollAtMax() ? .2f : .8f, 0.f));
		AddZone(bottomRight, [&]() { pluginListScroll.Scroll(Preferences::ScrollSpeed()); });
	}

	// Draw the pre-rendered plugin description, if applicable.
	if(pluginDescriptionBuffer)
	{
		pluginDescriptionScroll.Step();

		pluginDescriptionBuffer->SetFadePadding(
			pluginDescriptionScroll.IsScrollAtMin() ? 0 : 20,
			pluginDescriptionScroll.IsScrollAtMax() ? 0 : 20
		);

		Rectangle descriptionBox = pluginUI->GetBox("plugin description");
		pluginDescriptionBuffer->Draw(
			descriptionBox.Center(),
			descriptionBox.Dimensions(),
			Point(0, static_cast<int>(pluginDescriptionScroll.AnimatedValue()))
		);

		if(pluginDescriptionScroll.Scrollable())
		{
			// Draw up and down pointers, mostly to indicate when
			// scrolling is possible, but might as well make them
			// clickable too.
			Rectangle topRight({descriptionBox.Right(), descriptionBox.Top() + POINTER_OFFSET.Y()}, {20.0, 20.0});
			PointerShader::Draw(topRight.Center(), UP,
				10.f, 10.f, 5.f, Color(pluginDescriptionScroll.IsScrollAtMin() ? .2f : .8f, 0.f));
			AddZone(topRight, [&]() { pluginDescriptionScroll.Scroll(-Preferences::ScrollSpeed()); });

			Rectangle bottomRight(descriptionBox.BottomRight() - POINTER_OFFSET, {20.0, 20.0});
			PointerShader::Draw(bottomRight.Center(), DOWN,
				10.f, 10.f, 5.f, Color(pluginDescriptionScroll.IsScrollAtMax() ? .2f : .8f, 0.f));
			AddZone(bottomRight, [&]() { pluginDescriptionScroll.Scroll(Preferences::ScrollSpeed()); });
		}
	}
}



// Render the selected plugin's description into the pluginDescriptionBuffer.
void PreferencesPanel::RenderSelectedPluginDescription()
{
	auto plugins = (page == PLUGINS) ? PluginManager::GetInstalledPluginsLocked() :
		PluginManager::GetOnlinePluginsLocked();
	if(auto *plugin = plugins->Find(selectedPlugin))
		RenderPluginDescription(*plugin);
	else
		pluginDescriptionBuffer.reset();
}



// Render the provided plugin's description into the pluginDescriptionBuffer.
void PreferencesPanel::RenderPluginDescription(const Plugin &plugin)
{
	const Color &medium = *GameData::Colors().Get("medium");
	const Font &font = FontSet::Get(Preferences::GetFontSize());
	Rectangle box = GameData::Interfaces().Get("plugins")->GetBox("plugin description");

	// We are resizing and redrawing the description buffer. Reset the scroll
	// back to zero.
	pluginDescriptionScroll.Set(0, 0);

	// Compute the height before drawing, so that we know the scroll bounds.
	const Sprite *sprite = SpriteSet::Get(plugin.GetIconName());
	int descriptionHeight = 0;

	// Title.
	WrappedText wrapTitle(font);
	wrapTitle.SetWrapWidth(box.Width());
	wrapTitle.Wrap(plugin.name);
	descriptionHeight += wrapTitle.Height() + 5;

	// Image.
	float zoom = 1.f;
	if(sprite)
	{
		if(sprite->Width() > box.Width())
			zoom = box.Width() / sprite->Width();
		descriptionHeight += sprite->Height() * zoom + 10;
	}

	// Details.
	WrappedText wrap(font);
	wrap.SetWrapWidth(box.Width());
	// TODO: Make the plugin homepage link clickable for easier bug reporting and feedback.
	wrap.Wrap(plugin.CreateDescription());
	descriptionHeight += wrap.Height();

	// Now that we know the size of the rendered description, resize the buffer
	// to fit, and activate it as a render target.
	if(descriptionHeight < box.Height())
		descriptionHeight = box.Height();
	pluginDescriptionScroll.SetMaxValue(descriptionHeight);
	pluginDescriptionBuffer = make_unique<RenderBuffer>(Point(box.Width(), descriptionHeight));
	// Redirect all drawing commands into the offscreen buffer.
	auto target = pluginDescriptionBuffer->SetTarget();
	Point top(pluginDescriptionBuffer->Left(), pluginDescriptionBuffer->Top());

	wrapTitle.Draw(top, medium);
	top.Y() += wrapTitle.Height() + 5;

	if(sprite)
	{
		Point center(0., top.Y() + .5 * sprite->Height());
		SpriteShader::Draw(sprite, center, zoom);
		top.Y() += sprite->Height() + 10.;
	}

	wrap.Draw(top, medium);
	target.Deactivate();
}



void PreferencesPanel::DrawTooltips()
{
	if(hoverItem.empty())
	{
		tooltip.DecrementCount();
		return;
	}
	tooltip.IncrementCount();
	if(!tooltip.ShouldDraw())
		return;

	if(!tooltip.HasText())
		tooltip.SetText(GameData::Tooltip(page == 's' ? Preferences::DisplayName(hoverItem) : hoverItem));

	tooltip.Draw();
}


void PreferencesPanel::Exit()
{
	GetUI().SetCaptureAllKeyboardInput(false);

	if(recacheDeadlines)
		player.CacheMissionInformation(true);

	if(PluginManager::DownloadingInBackground())
		PluginManager::AbortActiveDownloads();

	GetUI().Pop(this);
}



bool PreferencesPanel::CheckExit(SDL_Keycode nextAction)
{
	if(Command::HasUnsavedChanges())
	{
		string message;
		if(Command::MENU.HasConflict() || !Command::MENU.HasBinding())
			message = "The \"Show main menu\" keybind is not bound or has conflicts. "
				"A profile cannot be saved without a valid menu keybind.\n";
		else
			message = "Select \"Save\" to save your changes. "
				"A custom profile may not have the same name as a default profile.\n";

		GetUI().Push(DialogPanel::MultiButtonDialog(this, message +
			"Select \"Discard\" to revert all unsaved changes.\n" +
			"Select \"Cancel\" to close this dialog and make further changes.",
			Command::Name(),
			DialogPanel::FunctionButton(this, "Save", 's', &PreferencesPanel::RequestSaveControls,
				&PreferencesPanel::CanSave),
			DialogPanel::FunctionButton("Discard", 'd',
				[this](const string &profileName) -> bool { return DiscardControlChanges(profileName); },
				// You cannot discard and leave if you don't have an active copy.
				// This can happen if you delete the profile that was your active copy.
				[](const string &profileName) -> bool { return Command::HasActiveCopy(); })
			));

		// Note: While this dialog is modal, this code is non-blocking, so we need to prime the next action.
		postDialogAction = nextAction;
		return false;
	}
	return true;
}



void PreferencesPanel::HandleSettingsString(const string &str)
{
	Preferences::Toggle(str, &GetUI());

	// If the deadline blink preference was toggled and the player is in flight,
	// then we need to recache the remaining mission deadlines. This doesn't need
	// to be done when the player is landed since the MapPanel already recalculates
	// the remaining deadlines when it is opened in that case.
	if(str == Preferences::MAP_DEADLINE_BLINK_BY_DISTANCE && !player.GetPlanet())
		recacheDeadlines = !recacheDeadlines;
}



void PreferencesPanel::HandleUp(Uint16 mod)
{
	switch(page)
	{
	case SETTINGS:
		selected = max(0, selected - 1);
		selectedItem = prefZones.at(selected).Value();
		break;
	case PLUGINS:
	case LIBRARY:
		if(page == PLUGINS && mod & KMOD_SHIFT)
			// Installed plugin order can be changed on the plugin page, only.
			selected = PluginManager::Move(selected, -1);
		else
			selected = max(0, selected - 1);
		selectedPlugin = GetPluginNameByIndex(selected);
		RenderSelectedPluginDescription();
		ScrollSelectedPlugin();
		break;
	default:
		selected = max(0, selected - 1);
		break;
	}
}



void PreferencesPanel::HandleDown(Uint16 mod)
{
	switch(page)
	{
	case CONTROLS:
		if(selected + 1 < static_cast<int>(zones.size()))
			selected++;
		break;
	case SETTINGS:
		selected = min(selected + 1, static_cast<int>(prefZones.size() - 1));
		selectedItem = prefZones.at(selected).Value();
		break;
	case PLUGINS:
	case LIBRARY:
		if(page == PLUGINS && mod & KMOD_SHIFT)
			// Installed plugin order can be changed on the plugin page, only.
			selected = PluginManager::Move(selected, 1);
		else
			selected = min(selected + 1, static_cast<int>(pluginZones.size() - 1));
		selectedPlugin = GetPluginNameByIndex(selected);
		RenderSelectedPluginDescription();
		ScrollSelectedPlugin();
		break;
	default:
		break;
	}
}



void PreferencesPanel::HandleConfirm()
{
	switch(page)
	{
	case CONTROLS:
		editing = selected;
		GetUI().SetCaptureAllKeyboardInput(true);
		break;
	case SETTINGS:
		HandleSettingsString(selectedItem);
		break;
	case PLUGINS:
		PluginManager::TogglePlugin(selectedPlugin);
		break;
	case LIBRARY:
		installFeedbacks.emplace_back(PluginManager::InstallOrUpdate(selectedPlugin));
		break;
	default:
		break;
	}
}




void PreferencesPanel::SaveControls(const string &profileName)
{
	Command::RenameProfile(profileName);
	Command::ActivateWorkingCopy();
	GameData::SaveCommands();
	DoKey(postDialogAction);
	postDialogAction = '\0';
}



bool PreferencesPanel::CanSave(const string &profileName)
{
	// Return false if the profileName isn't a valid file name.
	// Default profile names contain a : which is an invalid character, so we automatically
	// prevent players from saving profiles matching a default name with this method.
	if(profileName.empty() || !Files::IsValid(profileName))
		return false;
	// Prevent saving control profile with a conflict or missing binding for the MENU key.
	if(Command::MENU.HasConflict() || !Command::MENU.HasBinding())
		return false;
	return true;
}



bool PreferencesPanel::RequestSaveControls(const string &profileName)
{
	if(!CanSave(profileName))
		return false;

	// Double-check if the file already exist before overwriting.
	if(Files::Exists(Files::Config() / "controls" / (profileName + ".txt")))
	{
		GetUI().Push(DialogPanel::CallFunctionOnExit(
			[this, profileName](bool yes) -> void
			{
				if(yes)
					SaveControls(profileName);
			},
			"Are you sure you want to save over top of the selected controls profile file, \""
			+ profileName + "\"?", Truncate::NONE, true));
		return false;
	}
	else
	{
		SaveControls(profileName);
		// Close dialog.
		return true;
	}
}



bool PreferencesPanel::DiscardControlChanges(const string &profileName)
{
	Command::DiscardWorkingCopy();
	DoKey(postDialogAction);
	postDialogAction = '\0';

	// Close dialog.
	return true;
}



void PreferencesPanel::UpdateAvailableProfiles()
{
	immutableProfiles.clear();
	availableProfiles.clear();
	profilePaths.clear();

	for(const auto &path : Files::List(Files::Resources() / "controls"))
	{
		// Skip any files that aren't text files.
		if(path.extension() != ".txt")
			continue;

		string profileName = "Default: " + Files::NameNoExtension(path);
		immutableProfiles.emplace_back(profileName);
		availableProfiles.emplace_back(profileName);
		profilePaths.emplace(profileName, path);
	}
	for(const auto &path : Files::List(Files::Config() / "controls"))
	{
		// Skip any files that aren't text files.
		if(path.extension() != ".txt")
			continue;

		string profileName = Files::NameNoExtension(path);
		availableProfiles.emplace_back(profileName);
		profilePaths.emplace(profileName, path);
	}
}



void PreferencesPanel::SelectProfile()
{
	UpdateAvailableProfiles();
	modalListDialog.reset(ListDialogPanel::ShowList(
		"Select a saved controls profile:",
		availableProfiles,
		Command::Name(),
		DialogPanel::FunctionButton(this, "Load", 'l', &PreferencesPanel::LoadProfile),
		DialogPanel::FunctionButton(this, "Delete", SDLK_DELETE,
			&PreferencesPanel::DeleteProfile, &PreferencesPanel::IsUserProfile)
	));
	GetUI().Push(modalListDialog);
}



bool PreferencesPanel::LoadProfile(const string &profileName)
{
	auto search = profilePaths.find(profileName);
	if(search != profilePaths.end())
	{
		// Load this profile, then save it as your most recent controls.
		Command::LoadSettings(search->second, profileName);
		GameData::SaveCommands();
	}
	else
		// Unable to load, leave dialog open.
		return false;

	// Close the dialog.
	return true;
}



bool PreferencesPanel::IsUserProfile(const string &profileName)
{
	for(const string &name : immutableProfiles)
		if(name == profileName)
			return false;
	return true;
}



bool PreferencesPanel::DeleteProfile(const string &profileName)
{
	selectedItem = profileName;
	GetUI().Push(DialogPanel::CallFunctionIfOk([this]() -> void {
			// Delete user profile:
			auto search = profilePaths.find(selectedItem);
			if(search != profilePaths.end())
			{
				// If the current active profile is deleted, make it a working copy
				// so that a prompt to save is issued.
				if(selectedItem == Command::Name())
					Command::DiscardActiveCopy();

				bool failed = false;
				Files::Delete(search->second);
				failed |= Files::Exists(search->second);

				if(failed)
					GetUI().Push(DialogPanel::Info("Deleting pilot files failed."));

				UpdateAvailableProfiles();
				modalListDialog->UpdateList(availableProfiles);
			}
		},
		"Are you sure you want to delete the selected controls profile file, \""
		+ profileName + "\"?", 1, Truncate::NONE, true));

	// Keep the dialog open.
	return false;

}



bool PreferencesPanel::IsUserPluginIndex(const string &selectedUrl)
{
	auto pluginUrls = PluginManager::GetPluginLibraryUrls();
	int count = 0;
	for(const auto &[url, props] : pluginUrls)
	{
		if(url == selectedUrl && props.first == PluginManager::Source::GAME_RESOURCE)
			return false;
		if(props.second != PluginManager::Status::DELETED)
			++count;
	}
	return count ? true : false;
}



bool PreferencesPanel::CanDeletePluginIndexUrl(const string &)
{
	for(const auto &[url, props] : PluginManager::GetPluginLibraryUrls())
		if(props.second != PluginManager::Status::DELETED)
			return true;
	return false;
}



string PreferencesPanel::HoverPluginIndex(const string &url)
{
	return (IsUserPluginIndex(url) ? "User profile" : "Game resource") + ('\n' + url);
}



void PreferencesPanel::ShowPluginLibraryUrls()
{
	vector<string> pluginLibraryList;
	for(const auto &[url, props] : PluginManager::GetPluginLibraryUrls())
		if(props.second != PluginManager::Status::DELETED)
			pluginLibraryList.emplace_back(url);
	// In order to leave this dialog open and update the list, we need to keep a handle for it in memory
	// and also make sure that we don't try to open more than one of it.
	string defaultSelection = pluginLibraryList.empty() ? "" : pluginLibraryList.front();
	editUrlListDialog = ListDialogPanel::ShowList(this,
		"Plugin Library URLs:", pluginLibraryList, defaultSelection,
		DialogPanel::FunctionButton(this, "Done", 's', &PreferencesPanel::AskToDownloadPluginLists),
		DialogPanel::FunctionButton(this, "Add", 'a', &PreferencesPanel::AskAddPluginIndexUrl),
		DialogPanel::FunctionButton(this, "Edit", 'e',
			&PreferencesPanel::AskEditPluginIndexUrl, &PreferencesPanel::IsUserPluginIndex),
		DialogPanel::FunctionButton(this, "Delete", 'd',
			&PreferencesPanel::AskDeletePluginIndexUrl, &PreferencesPanel::CanDeletePluginIndexUrl),
		&PreferencesPanel::HoverPluginIndex, 100, true);
	GetUI().Push(editUrlListDialog);
}



void PreferencesPanel::RefreshPluginIndexUrls() const
{
	vector<string> pluginLibraryList;
	for(const auto &[u, props] : PluginManager::GetPluginLibraryUrls())
		if(props.second != PluginManager::Status::DELETED)
			pluginLibraryList.emplace_back(u);
	editUrlListDialog->UpdateList(pluginLibraryList);
}



void PreferencesPanel::DeleteSelectedPluginIndexUrl()
{
	if(PluginManager::DeleteLibraryUrl(selectedItem))
		RefreshPluginIndexUrls();
	else
		UI::PlaySound(UI::UISound::FAILURE);
}



bool PreferencesPanel::AddPluginIndexUrl(const string &url)
{
	PluginManager::Source src = PluginManager::Source::USER;
	// handle the case of re-adding game resource by retaining the source type for existng urls:
	for(const auto &[u, props] : PluginManager::GetPluginLibraryUrls())
		if(u == url)
		{
			src = props.first;
			break;
		}
	PluginManager::AddLibraryUrl(url, src);
	selectedItem = url;
	RefreshPluginIndexUrls();
	return true;
}


bool PreferencesPanel::UpdatePluginIndexUrl(const string &url)
{
	// delete selected (different from the new value: url) and then add the url (new url, new status)
	// Note: don't call DeleteLibraryUrl on a GameResource and expect this to work!
	if(PluginManager::DeleteLibraryUrl(selectedItem))
	{
		AddPluginIndexUrl(url);

		selectedItem = url;
		RefreshPluginIndexUrls();
	}
	return true;
}



bool PreferencesPanel::AskDeletePluginIndexUrl(const string &url)
{
	selectedItem = url;  // we will need this in a moment and it's not otherwise used
	GetUI().Push(DialogPanel::CallFunctionIfOk(this, &PreferencesPanel::DeleteSelectedPluginIndexUrl,
		"Do you really want to delete this url?\n" + url,
		Truncate::NONE, false, 60, true // wide
	));
	return false;
}



bool PreferencesPanel::AskAddPluginIndexUrl(const string & /* notUsed */)
{
	string editUrl = "";
	// Suggest the first DELETED Game Resource if applicable:
	for(const auto &[u, props] : PluginManager::GetPluginLibraryUrls())
		if(props.second == PluginManager::Status::DELETED)
		{
			editUrl = u;
			break;
		}
	return AskForPluginIndexUrl(editUrl, [&](const string &s) -> bool {return AddPluginIndexUrl(s);});
}



bool PreferencesPanel::AskEditPluginIndexUrl(const string &url)
{
	selectedItem = url;
	return AskForPluginIndexUrl(url, [&](const string &s) -> bool {return UpdatePluginIndexUrl(s);});
}



bool PreferencesPanel::AskForPluginIndexUrl(const string &url, std::function<bool(const std::string &)> buttonAction)
{
	string editUrl = url;
	GetUI().Push(DialogPanel::MultiButtonDialog(this,
		"This must start with \"http\" and end with \".json\"", editUrl,
		DialogPanel::FunctionButton("OK", 's', buttonAction,
			// Validate: http ... .json
			[](const string &s) -> bool
			{
				return s.starts_with("http") && s.ends_with(".json");
			}),
		DialogPanel::CANCEL_BUTTON,
		nullopt, // DialogPanel::CLEAR_BUTTON,
		nullopt, -1, true
	));
	return false;
}



// This accepts a string so that the function's signature matches that of a FunctionButton.buttonAction
bool PreferencesPanel::AskToDownloadPluginLists(const string &)
{
	GetUI().Push(DialogPanel::MultiButtonDialog(this,
		"Press \"Download\" to retrieve the plugin library URLs.\n\n" \
		"Or \"Review\" to review the list.\n\n" \
		"Or \"Skip\" to avoid downloading the plugin data altogether.", "",
		DialogPanel::FunctionButton("_Skip", 's',
			[](const std::string &) -> bool{return true;}),
		DialogPanel::FunctionButton("_Review", 'r',
			[this](const std::string &) -> bool { ShowPluginLibraryUrls(); return true; }),
		DialogPanel::FunctionButton("_Download", 'd',
			[this](const std::string &) -> bool { ProcessPluginIndex(); return true; }),
		nullopt, -1, false, DialogPanel::InputType::NO_INPUT, 1
	));
	return true;
}



void PreferencesPanel::ShowDownloadingMessage()
{
	string message;
	for(const auto &[url, props] : PluginManager::GetPluginLibraryUrls())
	{
		if(props.second == PluginManager::Status::NOT_DOWNLOADED)
			message += "\n" + url + "...";
	}

	if(downloadsInProgressDialog)
		GetUI().Pop(downloadsInProgressDialog);

	if(!message.empty())
	{
		// Generate an OK dialog box that will clear the state properly.
		downloadsInProgressDialog = DialogPanel::MultiButtonDialog(this,
			"Downloading plugin index:" + message + "\nPlease wait...", "",
			DialogPanel::FunctionButton("OK", 'k', [this](const string &s) -> bool
				{
					this->downloadsInProgressDialog = nullptr;
					return true; // close the DialogPanel
				}),
			nullopt, nullopt, nullopt, -1, true, DialogPanel::InputType::NO_INPUT, 1);
		GetUI().Push(downloadsInProgressDialog);
	}
	else
		downloadsInProgressDialog = nullptr;
}



void PreferencesPanel::ShowDownloadSuccessMessage(const string &finishedDownloads)
{
	if(downloadsSuccessDialog)
		GetUI().Pop(downloadsSuccessDialog);

	unacknowledgedSuccessfulDownloads += finishedDownloads;
	if(!unacknowledgedSuccessfulDownloads.empty())
	{
		// Generate an OK dialog box that will clear the state properly.
		downloadsSuccessDialog = DialogPanel::MultiButtonDialog(this,
			"The following plugin index(es) have been downloaded successfully:" + unacknowledgedSuccessfulDownloads, "",
			DialogPanel::FunctionButton("OK", 'k', [this](const string &s) -> bool
				{
					this->downloadsSuccessDialog = nullptr;
					this->unacknowledgedSuccessfulDownloads = ""; // acknowledge these urls have been handled
					return true; // close the DialogPanel
				}),
			nullopt, nullopt, nullopt, -1, true, DialogPanel::InputType::NO_INPUT, 1);
		GetUI().Push(downloadsSuccessDialog);
	}
	else
		downloadsSuccessDialog = nullptr;
}



void PreferencesPanel::ShowDownloadRetryOffer(const string &failedDownloads)
{
	if(downloadsRetryOfferDialog)
		GetUI().Pop(downloadsRetryOfferDialog);

	unacknowledgedRetryOffer += failedDownloads;
	if(!unacknowledgedRetryOffer.empty())
	{
		// TODO: vert sizing is not right, why? could use 20 * (1 + std::ranges::count(s, '\n'));
		// Generate an OK dialog box that will clear the state properly.
		downloadsRetryOfferDialog = DialogPanel::MultiButtonDialog(this,
			"Failed to download the following plugin index(es). Try downloading again?" + \
			unacknowledgedRetryOffer, "",
			DialogPanel::FunctionButton("No", 'n', [this](const string &s) -> bool
				{
					this->downloadsRetryOfferDialog = nullptr;
					this->unacknowledgedRetryOffer = ""; // acknowledge these urls have been handled
					return true; // close the DialogPanel
				}),
			DialogPanel::FunctionButton("Retry", 'r', [this](const string &s) -> bool
				{
					this->downloadsRetryOfferDialog = nullptr;
					this->unacknowledgedRetryOffer = ""; // acknowledge these urls have been handled
					this->ProcessPluginIndex();
					return true; // close the DialogPanel
				}),
			nullopt, nullopt, -1, true, DialogPanel::InputType::NO_INPUT, 1);
		GetUI().Push(downloadsRetryOfferDialog);
	}
	else
		downloadsRetryOfferDialog = nullptr;
}



void PreferencesPanel::ProcessPluginIndex()
{
	// This location for this action is opportunistic. Rather than adding another 2-line function.
	PluginManager::SaveUrlList();

	// Reset all the tracking variables and update (close) the unacknowledged dialogs.
	unacknowledgedRetryOffer = "";
	unacknowledgedSuccessfulDownloads = "";
	ShowDownloadRetryOffer("");
	ShowDownloadSuccessMessage("");

	int libraryIdx = 0;
	for(const auto &[url, props] : PluginManager::GetPluginLibraryUrls())
	{
		if(props.second != PluginManager::Status::DELETED)
			// If this index has not already been fetched, download it. This allows us to call
			// ProcessPluginIndex multiple times, e.g. if prompted to redownload
			installFeedbacks.emplace_back(
				// Note: async, cannot work with fonts (or GUI), or the loop variable in a writable fashion
				async(launch::async, [&, url, libraryIdx, installed = props.second]() noexcept -> string
				{
					string filename = "plugins" + to_string(libraryIdx) + ".json";
					auto path = Files::Config() / filename;
					if(installed != PluginManager::Status::DOWNLOADED && installed != PluginManager::Status::DELETED)
						if(!PluginManager::Download(url, path))
							return "redownload:" + url;
					PluginManager::LoadOnlinePlugins(queue, path);
					return "downloaded:" + url;
				})
			);
		++libraryIdx;
	}

	ShowDownloadingMessage();
}



void PreferencesPanel::ScrollSelectedPlugin()
{
	// Note: rather than add a mutex to selected, just work with the current value:
	int scrollTo = selected;
	int dy = scrollTo * 20 - static_cast<int>(pluginListScroll.Value()) - 10;
	if(dy < 0)
		pluginListScroll.Scroll(dy, -Preferences::ScrollSpeed());
	dy = scrollTo * 20 - static_cast<int>(pluginListClip->Height() - 30) - static_cast<int>(pluginListScroll.Value());
	if(dy > 0)
		pluginListScroll.Scroll(dy, Preferences::ScrollSpeed());
}



void PreferencesPanel::DoSearch(const string &search)
{
	// Keep our last search for repeat searching.
	searchFor = search;
	{
		auto plugins = (page == PLUGINS) ? PluginManager::GetInstalledPluginsLocked() :
			PluginManager::GetOnlinePluginsLocked();

		// Handle case of no plugins in list.
		if(plugins->empty())
			return;

		// Start with currently selected plugin plus one, and looping at the end.
		int searchIndex = selected + 1;
		int index = 0;
		for(const auto &it : *plugins)
		{
			if(index == searchIndex)
			{
				if(it.second.Search(search))
				{
					selected = index;
					selectedPlugin = it.first;
					break;
				}
				++searchIndex;
			}
			++index;
		}
		if(searchIndex != selected)
		{
			// Loop around to the start.
			searchIndex = 0;
			for(const auto &it : *plugins)
			{
				if(it.second.Search(search))
				{
					selected = searchIndex;
					selectedPlugin = it.first;
					break;
				}
				++searchIndex;

				// If we looped all the way around, we did not find it.
				if(searchIndex == selected)
					break;
			}
		}
	}

	RenderSelectedPluginDescription();
	ScrollSelectedPlugin();
	Draw();
}



string PreferencesPanel::GetPluginNameByIndex(int findIndex) const
{
	int index = 0;
	auto plugins = (page == PLUGINS) ? PluginManager::GetInstalledPluginsLocked() :
		PluginManager::GetOnlinePluginsLocked();
	for(const auto &it : *plugins)
	{
		if(index == findIndex)
			return it.first;
		++index;
	}
	return {};
}



void PreferencesPanel::DeletePlugin()
{
	if(!selectedPlugin.empty())
	{
		string message = PluginManager::DeletePlugin(selectedPlugin);
		if(message.empty())
			PluginManager::Save();
		else
			GetUI().Push(DialogPanel::Info(message));
		selectedPlugin = GetPluginNameByIndex(selected);
	}
}
