/* BookPanel.cpp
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

#include "BookPanel.h"

#include "Announcement.h"
#include "text/DisplayText.h"
#include "Files.h"
#include "shader/FillShader.h"
#include "text/Font.h"
#include "text/FontSet.h"
#include "GameData.h"
#include "Interface.h"
#include "text/Layout.h"
#include "PlayerInfo.h"
#include "Preferences.h"
#include "Screen.h"
#include "image/SpriteLoadManager.h"
#include "image/SpriteSet.h"
#include "UI.h"
#include "text/WrappedText.h"

using namespace std;

namespace {
	const string MONTH[] = {
		"  January", "  February", "  March", "  April", "  May", "  June",
		"  July", "  August", "  September", "  October", "  November", "  December"};
}



BookPanel::BookPanel(const Announcement *popup)
	: BookPanel(false)
{
	vector<const Announcement *> announcements;
	ConditionsStore &globalConditions = GameData::GlobalConditions();
	for(const auto &[name, announcement] : GameData::Announcements())
	{
		if(!announcement.CanDisplay())
			continue;
		globalConditions.Set("announcement: " + name, 1);
		announcements.push_back(&announcement);
		if(&announcement == popup)
			selection = announcement.Section();
	}
	ranges::sort(announcements, [](const Announcement *a, const Announcement *b) -> bool {
		return *a < *b;
	});
	for(const Announcement *announcement : announcements)
	{
		const auto &[sectionName, pageName] = announcement->Section();
		Section &section = sections[sectionName];
		Page &page = section.insert({pageName, Page(PageType::SPECIAL)}).first->second;
		for(const auto &[name, entry] : announcement->Entries())
			page.entries.emplace_back(name, entry);
	}

	// Save global conditions. This is done now since a player could open the game, get a popup,
	// and immediately close it without ever entering a state that would normally save on exit.
	DataWriter out(Files::Config() / "global conditions.txt");
	GameData::GlobalConditions().Save(out);
}



BookPanel::BookPanel(const PlayerInfo &player)
	: BookPanel(true)
{
	// Special logs aren't expandable, and so they have the same category and subcategory name.
	for(const auto &[category, entries] : player.SpecialLogs())
	{
		Section &section = sections[category];
		Page &page = section.insert({category, Page(PageType::SPECIAL)}).first->second;
		for(const auto &[heading, entry] : entries)
			page.entries.emplace_back(heading, entry);
	}
	// For the rest of the logbook, the category is the year, the subcategory is the month.
	for(const auto &[date, entry] : player.Logbook())
	{
		Section &section = sections[to_string(date.Year())];
		Page &page = section.insert({MONTH[date.Month() - 1], Page(PageType::DATE)}).first->second;
		page.entries.emplace_back(date.ToString(), entry);
	}

	// Start be selecting the final section which is
	// expected to be the newest dated entry.
	if(!sections.empty())
		selection = AvailableSelections(false).back();
}



void BookPanel::Step()
{
	// Load any scenes contained within these book entries.
	if(!hasLoadedScenes)
	{
		hasLoadedScenes = true;
		TaskQueue &queue = GetUI().AsyncQueue();
		for(const Section &section : sections | views::values)
			for(const Page &page : section | views::values)
				for(const Entry &entry : page.entries)
					for(const Sprite *scene : entry.body.GetScenes())
						SpriteLoadManager::LoadDeferred(queue, scene);
	}
}



void BookPanel::Draw()
{
	if(!isOverlay)
		DrawBackdrop();

	selectionZones.clear();
	logZones.clear();

	// Draw the panel. The sidebar should be slightly darker than the rest.
	const Color &sideColor = *GameData::Colors().Get("logbook sidebar");
	FillShader::Fill(
		Point(Screen::Left() + .5 * sidebarWidth, 0.),
		Point(sidebarWidth, Screen::Height()),
		sideColor);
	const Color &backColor = *GameData::Colors().Get("logbook background");
	FillShader::Fill(
		Point(Screen::Left() + sidebarWidth + .5 * textWidth, 0.),
		Point(textWidth, Screen::Height()),
		backColor);
	const Color &lineColor = *GameData::Colors().Get("logbook line");
	FillShader::Fill(
		Point(Screen::Left() + sidebarWidth - .5, 0.),
		Point(1., Screen::Height()),
		lineColor);

	Panel::DrawEdgeSprite(SpriteSet::Get("ui/right edge"), Screen::Left() + TotalWidth());

	// Colors to be used for drawing the log.
	const Font &font = FontSet::Get(14);
	const Font &mainFont = FontSet::Get(Preferences::GetFontSize());
	const Color &dim = *GameData::Colors().Get("dim");
	const Color &medium = *GameData::Colors().Get("medium");
	const Color &bright = *GameData::Colors().Get("bright");
	Color entryHover = bright.Transparent(.125);
	Color entrySelected = medium.Transparent(.125);

	// Draw the sidebar.
	// The currently selected sidebar item should be highlighted. This is how
	// big the highlight rectangle is.
	Point highlightSize(sidebarWidth - 4., lineHeight);
	Point highlightOffset = Point(4. - padding, 0.) + .5 * highlightSize;
	Point textOffset(0., .5 * (lineHeight - font.Height()));
	// Start at this point on the screen:
	Point pos = Screen::TopLeft() + Point(padding, padding - categoryScroll);
	Point zoneStart;
	Point zoneSize = Point(sidebarWidth, lineHeight);
	for(const auto &[name, section] : sections)
	{
		zoneStart = pos;
		bool isExpandable = section.size() != 1 || name != section.front().first;
		if(selection.first == name && !isExpandable)
		{
			FillShader::Fill(pos + highlightOffset - Point(1., 0.), highlightSize + Point(0., 2.), lineColor);
			FillShader::Fill(pos + highlightOffset, highlightSize, backColor);
		}
		font.Draw(name, pos + textOffset, bright);
		pos.Y() += lineHeight;
		// The logbook opens to the last page in a section, while announcements open to the first page.
		selectionZones.emplace_back(Rectangle::FromCorner(zoneStart, zoneSize),
			make_pair(name, isOverlay ? section.back().first : section.front().first));
		if(selection.first != name || !isExpandable)
			continue;

		for(const auto &pageName : section | views::keys)
		{
			zoneStart = pos;
			if(selection.second == pageName)
			{
				FillShader::Fill(pos + highlightOffset - Point(1., 0.), highlightSize + Point(0., 2.), lineColor);
				FillShader::Fill(pos + highlightOffset, highlightSize, backColor);
			}
			font.Draw(pageName, pos + textOffset, medium);
			pos.Y() += lineHeight;
			selectionZones.emplace_back(Rectangle::FromCorner(zoneStart, zoneSize), make_pair(name, pageName));
		}
	}

	maxCategoryScroll = max(0., categoryScroll + pos.Y() - Screen::Bottom());

	auto it = sections.find(selection.first);
	if(it == sections.end())
		return;
	const Section &section = it->second;
	auto sit = section.find(selection.second);
	if(sit == section.end())
		return;
	const Page &page = sit->second;

	// Parameters for drawing the main text:
	WrappedText wrap(mainFont);
	wrap.SetAlignment(Preferences::GetTextAlignment());
	wrap.SetWrapWidth(textWidth - 2. * padding);

	// Draw the main text.
	pos = Screen::TopLeft() + Point(sidebarWidth + padding, padding + .5 * (lineHeight - mainFont.Height()) - scroll);

	const auto layout = Layout(static_cast<int>(textWidth - 2. * padding), Alignment::RIGHT);
	for(const Entry &entry : page.entries)
	{
		zoneStart = pos - Point(.5 * padding, 0);

		// Dates and special pages only have a heading.
		// The date page headings are shifted to the right and dimmed.
		if(page.type == PageType::DATE)
			mainFont.Draw({entry.heading, layout}, pos + Point(0., textOffset.Y()), dim);
		else
			mainFont.Draw(entry.heading, pos + textOffset, bright);
		pos.Y() += lineHeight;
		pos.Y() += entry.body.Draw(pos, wrap, medium);

		zoneSize = Point(textWidth, pos.Y() - zoneStart.Y());
		if(entryCallback && entry.body.HasSystems())
		{
			logZones.emplace_back(Rectangle::FromCorner(zoneStart, zoneSize), &entry.body);
			ClickZone<const BookEntry *> zone = logZones.back();
			if(zone.Contains(hoverPoint))
				FillShader::Fill(zone, entryHover);
			else if(selectedEntry == &entry.body)
				FillShader::Fill(zone, entrySelected);
		}

		pos.Y() += entryGap;
	}

	maxScroll = max(0., scroll + pos.Y() - Screen::Bottom());
}



const BookEntry *BookPanel::SelectedEntry() const
{
	return selectedEntry;
}



void BookPanel::SetEntryCallback(const std::function<void(const BookEntry *)> &callback)
{
	entryCallback = callback;
}



bool BookPanel::KeyDown(SDL_Keycode key, Uint16 mod, const Command &command, bool isNewPress)
{
	UI::UISound sound = UI::UISound::NORMAL;

	// A BookPanel can't pop itself if it's behaving as an overlay.
	if(!isOverlay && (key == 'd' || key == SDLK_ESCAPE || (key == 'w' && (mod & (KMOD_CTRL | KMOD_GUI)))))
		GetUI().Pop(this);
	else if(key == SDLK_PAGEUP || key == SDLK_PAGEDOWN)
	{
		double direction = (key == SDLK_PAGEUP) - (key == SDLK_PAGEDOWN);
		Drag(0., (Screen::Height() - 100.) * direction);
		sound = UI::UISound::NONE;
	}
	else if(key == SDLK_HOME || key == SDLK_END)
	{
		double direction = (key == SDLK_HOME) - (key == SDLK_END);
		Drag(0., maxScroll * direction);
		sound = UI::UISound::NONE;
	}
	else if(key == SDLK_UP || key == SDLK_DOWN)
	{
		// Find the index of the currently selected line.
		vector<Selection> selections = AvailableSelections(false);
		size_t i = 0;
		for( ; i < selections.size(); ++i)
			if(selections[i] == selection)
				break;
		if(i == selections.size())
			return true;

		if(key == SDLK_DOWN)
		{
			++i;
			// Stay at the final entry instead of wrapping around.
			if(i >= selections.size())
				--i;
			// Skip expanded entries.
			else if(selections[i].first.empty())
				++i;
		}
		else if(i)
		{
			--i;
			// Skip expanded entries.
			if(selections[i].first.empty())
			{
				// If this is the very top of the list, don't move the selection
				// up. (That is, you can't select the year heading line.)
				if(i)
					--i;
				else
					++i;
			}
		}
		else
			i = selections.size() - 1;
		if(selections[i] != selection)
		{
			selection = selections[i];
			scroll = 0.;
			SelectEntry(nullptr);

			selections = AvailableSelections();
			// Find our currently selected item again
			for(i = 0 ; i < selections.size(); ++i)
				if(selections[i] == selection)
					break;

			if(i == selections.size())
				return true;

			// Check if it's too far down or up
			int position = i * lineHeight - categoryScroll;

			// If it's out of bounds, recenter it
			if(position < lineHeight * 3 || position > (Screen::Height() - lineHeight * 3))
				categoryScroll = position - (Screen::Height() / 2);

			categoryScroll = max(categoryScroll, 0.);
		}
	}
	else
		return false;

	UI::PlaySound(sound);
	return true;
}



bool BookPanel::Click(int x, int y, MouseButton button, int clicks)
{
	if(x - Screen::Left() > TotalWidth())
	{
		if(isOverlay)
			return false;
		if(button == MouseButton::LEFT)
		{
			GetUI().Pop(this);
			return true;
		}
	}

	if(button != MouseButton::LEFT)
		return false;

	Point clickPoint(x, y);
	for(const ClickZone<Selection> &zone : selectionZones)
		if(zone.Contains(clickPoint))
		{
			selection = zone.Value();
			scroll = 0.;
			SelectEntry(nullptr);
			UI::PlaySound(UI::UISound::NORMAL);
			return true;
		}
	for(const ClickZone<const BookEntry *> &zone : logZones)
		if(zone.Contains(clickPoint))
		{
			SelectEntry(zone.Value());
			UI::PlaySound(UI::UISound::NORMAL);
			return true;
		}

	return true;
}



bool BookPanel::Drag(double dx, double dy)
{
	double sx = hoverPoint.X() - Screen::Left();
	if(sx > TotalWidth())
		return false;
	if(sx > sidebarWidth)
		scroll = max(0., min(maxScroll, scroll - dy));
	else
		categoryScroll = max(0., min(maxCategoryScroll, categoryScroll - dy));

	return true;
}



bool BookPanel::Scroll(double dx, double dy)
{
	if(hoverPoint.X() - Screen::Left() > TotalWidth())
		return false;
	return Drag(0., dy * Preferences::ScrollSpeed());
}



void BookPanel::SelectEntry(const BookEntry *entry)
{
	selectedEntry = entry;
	if(entryCallback)
		entryCallback(selectedEntry);
}



BookPanel::BookPanel(bool isOverlay)
	: isOverlay(isOverlay)
{
	SetInterruptible(false);
	if(isOverlay)
		SetTrapAllEvents(false);

	const Interface *bookUi = GameData::Interfaces().Get("book panel");
	sidebarWidth = bookUi->GetValue("sidebar width");
	entryGap = bookUi->GetValue("entry gap");
	padding = bookUi->GetValue("text padding");
	lineHeight = bookUi->GetValue("line height");
	if(isOverlay)
		textWidth = bookUi->GetValue("logbook text width");
	else
		textWidth = bookUi->GetValue("announcements text width");
}



BookPanel::Entry::Entry(const string &heading, const BookEntry &body)
	: heading(heading), body(body)
{
}



vector<pair<string, string>> BookPanel::AvailableSelections(bool visibleOnly) const
{
	vector<Selection> selections;
	for(const auto &[name, section] : sections)
	{
		if(section.size() == 1 && section.front().first == name)
			selections.emplace_back(name, name);
		else if(!visibleOnly || selection.first == name)
		{
			// Add a dummy selection to denote the start of a new section.
			// When using arrow keys to navigate pages, this signifies that
			// the selection should jump to the first page in an expandable
			// section, instead of falling on the section header, which
			// has no contents.
			selections.emplace_back("", "");
			for(const auto &pageName : section | views::keys)
				selections.emplace_back(name, pageName);
		}
		else
			selections.emplace_back(name, isOverlay ? section.back().first : section.front().first);
	}
	return selections;
}



int BookPanel::TotalWidth() const
{
	return sidebarWidth + textWidth;
}
