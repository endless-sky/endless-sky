/* BookPanel.h
Copyright (c) 2026 by Amazinite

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

#include "BookEntry.h"
#include "ClickZone.h"
#include "data_structures/OrderedMap.h"

#include <functional>
#include <string>
#include <utility>
#include <vector>

class Announcement;
class PlayerInfo;



// A BookPanel displays a collection of BookEntries. Similar to the ConversationPanel, it only draws
// on the left side of the screen, allowing another panel to be drawn on the right side.
class BookPanel : public Panel {
public:
	// A constructor for displaying announcements.
	explicit BookPanel(const Announcement *popup = nullptr);
	// A constructor for displaying a player's log entries.
	explicit BookPanel(const PlayerInfo &player);

	virtual void Step() override;
	virtual void Draw() override;

	const BookEntry *SelectedEntry() const;
	void SetEntryCallback(const std::function<void(const BookEntry *)> &callback);


protected:
	virtual bool KeyDown(SDL_Keycode key, Uint16 mod, const Command &command, bool isNewPress) override;
	virtual bool Click(int x, int y, MouseButton button, int clicks) override;
	virtual bool Drag(double dx, double dy) override;
	virtual bool Scroll(double dx, double dy) override;

	void SelectEntry(const BookEntry *entry);


private:
	class Entry {
	public:
		Entry(const std::string &heading, const BookEntry &body);

		std::string heading;
		const BookEntry &body;
	};

	enum class PageType {
		DATE = 0,
		SPECIAL,
	};

	class Page {
	public:
		explicit Page(PageType type) : type(type) {}

		PageType type;
		std::vector<Entry> entries;
	};

	// A section is a mapping of subcategory to page.
	// Subcategories are the expanded selection of entries under a category.
	using Section = OrderedMap<std::string, Page>;
	// A selection is a category and subcategory to display the book entries of.
	using Selection = std::pair<std::string, std::string>;


private:
	// Shared initialization logic between public constructors.
	explicit BookPanel(bool isOverlay);

	std::vector<Selection> AvailableSelections(bool visibleOnly = true) const;

	int TotalWidth() const;


private:
	// Whether this panel is being used as an overlay onto another panel,
	// allowing that other panel to be interacted with. If false, the panel
	// below this one will be darkened, and clicking the darkened region will
	// close the BookPanel.
	bool isOverlay;

	// Interface data:
	int sidebarWidth;
	int textWidth;
	int entryGap;
	int padding;
	int lineHeight;

	// Whether the scenes shown by logbook entries have been preloaded yet.
	bool hasLoadedScenes = false;

	// A mapping of category to section. These are what are selectable on the left-most side of the panel.
	// If a section has no subcategories to expand, then the section should only have one subcategory with
	// the same name as the section.
	OrderedMap<std::string, Section> sections;
	// The current page selection.
	Selection selection;
	// The currently selected book entry to display the related systems of.
	const BookEntry *selectedEntry = nullptr;
	// A function that is called when an entry is selected.
	std::function<void(const BookEntry *)> entryCallback;

	std::vector<ClickZone<Selection>> selectionZones;
	std::vector<ClickZone<const BookEntry *>> logZones;

	// Current scroll:
	double categoryScroll = 0.;
	double scroll = 0.;
	mutable double maxCategoryScroll = 0.;
	mutable double maxScroll = 0.;
};
