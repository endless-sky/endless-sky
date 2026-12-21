/* PreferencesPanel.h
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

#pragma once

#include "Panel.h"

#include "ClickZone.h"
#include "Command.h"
#include "ListDialogPanel.h"
#include "PluginManager.h"
#include "ScrollVar.h"
#include "TaskQueue.h"
#include "Tooltip.h"

#include <future>
#include <map>
#include <memory>
#include <string>
#include <vector>


class DialogPanel;
class PlayerInfo;
class Plugin;
class RenderBuffer;


// UI panel for editing preferences, especially the key mappings.
class PreferencesPanel : public Panel {
public:
	explicit PreferencesPanel(PlayerInfo &player);

	// Draw this panel.
	virtual void Draw() override;
	virtual void Step() override;

	virtual void UpdateTooltipActivation() override;
	virtual void UpdateTextDisplay() override;


protected:
	// Only override the ones you need; the default action is to return false.
	virtual bool KeyDown(SDL_Keycode key, Uint16 mod, const Command &command, bool isNewPress) override;
	virtual bool Click(int x, int y, MouseButton button, int clicks) override;
	virtual bool Hover(int x, int y) override;
	virtual bool Scroll(double dx, double dy) override;
	virtual bool Drag(double dx, double dy) override;

	virtual void Resize() override;

	virtual void EndEditing() override;


private:
	void DrawControls();
	void DrawSettings();
	void DrawPlugins();
	void DrawPluginInstalls();
	void RenderSelectedPluginDescription();
	void RenderPluginDescription(const Plugin &plugin);

	void DrawTooltips();

	void Exit() const;
	bool CheckExit(SDL_Keycode nextAction);

	void HandleSettingsString(const std::string &str);

	void HandleUp(Uint16 mod);
	void HandleDown(Uint16 mod);
	void HandleConfirm();

	// Callbacks related to managing controls profiles.
	void SaveControls(const std::string &profileName);

	bool CanSave(const std::string &profileName);
	bool RequestSaveControls(const std::string& profileName);
	bool DiscardControlChanges(const std::string &profileName);

	void UpdateAvailableProfiles();
	void SelectProfile();
	bool LoadProfile(const std::string &profileName);
	bool IsUserProfile(const std::string& profileName);
	bool DeleteProfile(const std::string &profileName);

	// Plugin Url Index List functions
	bool IsUserPluginIndex(const std::string &selectedUrl);
	bool CanDeletePluginIndexUrl(const std::string &selectedUrl);
	std::string HoverPluginIndex(const std::string &url);
	void ShowPluginLibraryUrls();

	void RefreshPluginIndexUrls() const;
	void DeleteSelectedPluginIndexUrl();
	bool AddPluginIndexUrl(const std::string &url);
	bool UpdatePluginIndexUrl(const std::string &url);
	bool AskDeletePluginIndexUrl(const std::string &url);
	bool AskAddPluginIndexUrl(const std::string &notUsed);
	bool AskEditPluginIndexUrl(const std::string &url);
	bool AskForPluginIndexUrl(const std::string &url, std::function<bool(const std::string &)> buttonAction);
	bool AskToDownloadPluginLists(const std::string &);
	void ShowDownloadingMessage();
	void ShowDownloadSuccessMessage(const std::string &finishedDownloads);
	void ShowDownloadRetryOffer(const std::string &failedDownloads);
	void ProcessPluginIndex();

	// Scroll the plugin list until the selected plugin is visible.
	void ScrollSelectedPlugin();
	void DoSearch(const std::string &text);
	std::string GetPluginNameByIndex(int findIndex) const;
	// Delete a plugin that has been marked to be removed.
	void DeletePlugin();



private:
	PlayerInfo &player;

	// Determine if the player's mission deadlines need to be recached when
	// this panel is closed due to the deadline blink preference changing.
	bool recacheDeadlines = false;

	int editing = -1;
	int selected = 0;
	int hover = -1;
	int oldSelected = 0;
	int oldHover = 0;
	int latest = 0;
	// Which page of the preferences we're on.
	char page = 'c';

	Tooltip tooltip;
	std::string selectedItem;
	std::string hoverItem;
	bool hoverFind = false;
	std::string searchFor;

	int currentControlsPage = 0;
	int currentSettingsPage = 0;

	std::shared_ptr<ListDialogPanel> modalListDialog;
	SDL_Keycode postDialogAction = '\0';

	std::vector<std::string> availableProfiles;
	std::vector<std::string> immutableProfiles;
	std::map<std::string, std::filesystem::path> profilePaths;

	std::string selectedPlugin;

	// If a plugin index was already downloaded, used to determine if the user should be prompted to
	// download upon entry into the plugin library panel.
	bool downloadedPluginIndex = false;
	std::string unacknowledgedRetryOffer = "";
	std::string unacknowledgedSuccessfulDownloads = "";
	DialogPanel *downloadsInProgressDialog = nullptr;
	DialogPanel *downloadsRetryOfferDialog = nullptr;
	DialogPanel *downloadsSuccessDialog = nullptr;
	ListDialogPanel *editUrlListDialog = nullptr;

	// Vector to store the feedback of the async tasks from downloading/installing/updating/deleting.
	std::vector<std::future<std::string>> installFeedbacks;
	// Queue to load icons for installable plugins and a list of those.
	TaskQueue queue;
	int step = 0;

	std::vector<ClickZone<Command>> zones;
	std::vector<ClickZone<std::string>> prefZones;
	std::vector<ClickZone<std::string>> pluginZones;

	std::unique_ptr<RenderBuffer> pluginListClip;
	std::unique_ptr<RenderBuffer> pluginDescriptionBuffer;
	ScrollVar<double> pluginListScroll;
	ScrollVar<double> pluginDescriptionScroll;
};
