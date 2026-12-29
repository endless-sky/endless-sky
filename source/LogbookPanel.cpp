/* LogbookPanel.cpp
Copyright (c) 2017 by Michael Zahniser

Endless Sky is free software: you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later version.

Endless Sky is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
PARTICULAR PURPOSE. See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with
this program. If not, see <https://www.gnu.org/licenses/>.
*/

#include "LogbookPanel.h"

#include "Color.h"
#include "GameData.h"
#include "shader/PointerShader.h"
#include "shader/RingShader.h"
#include "System.h"
#include "UI.h"

#include <algorithm>
#include <ranges>

using namespace std;



LogbookPanel::LogbookPanel(PlayerInfo &player)
	: MapPanel(player, SHOW_GOVERNMENT)
{
	logbook = make_shared<BookPanel>(player);
	logbook->SetEntryCallback([this](const BookEntry *entry) -> void {
		SelectEntry(entry);
	});

	isSimplified = true;
	SetInterruptible(false);
}



void LogbookPanel::Draw()
{
	MapPanel::Draw();
	DrawOrbits();
	DrawKey();
	DrawSelectedEntry();
	FinishDrawing("is ports");
}



void LogbookPanel::SetUI(UI *ui)
{
	Panel::SetUI(ui);
	ui->Push(logbook);
}



bool LogbookPanel::KeyDown(SDL_Keycode key, Uint16 mod, const Command &command, bool isNewPress)
{
	UI::UISound sound = UI::UISound::NORMAL;

	// This panel is handling any exit requests from the BookPanel above it.
	if(key == 'd' || key == SDLK_ESCAPE || (key == 'w' && (mod & (KMOD_CTRL | KMOD_GUI))))
	{
		GetUI().Pop(logbook.get());
		GetUI().Pop(this);
	}
	else
		return MapPanel::KeyDown(key, mod, command, isNewPress);

	UI::PlaySound(sound);
	return true;
}



void LogbookPanel::SelectEntry(const BookEntry *entry)
{
	if(!entry)
		return;

	vector<const System *> options;
	set<const System *> uniqueOptions;

	auto AddOption = [&](const System *system) -> void {
		if(!uniqueOptions.contains(system) && system->IsValid() && player.CanView(*system))
		{
			options.push_back(system);
			uniqueOptions.insert(system);
		}
	};

	if(entry->SourceSystem())
		AddOption(entry->SourceSystem());
	for(const System *system : entry->MarkSystems())
		AddOption(system);
	for(const System *system : entry->CircleSystems())
		AddOption(system);

	if(options.empty())
		centeredSystem = nullptr;
	else if(previousEntry != entry)
		centeredSystem = options.front();
	else if(options.size() > 1)
	{
		auto it = std::next(ranges::find(options, centeredSystem));
		centeredSystem = it == options.end() ? options.front() : *it;
	}
	if(centeredSystem)
		CenterOnSystem(centeredSystem);
	previousEntry = entry;
}



void LogbookPanel::DrawSelectedEntry() const
{
	const BookEntry *selectedEntry = logbook->SelectedEntry();
	if(!selectedEntry)
		return;

	const Set<Color> &colors = GameData::Colors();
	const Color &sourceColor = *colors.Get("active mission");
	const Color &markColor = *colors.Get("waypoint");

	double zoom = Zoom();
	const Color black(0.f, 1.f);
	Point angle = Angle(30.).Unit();

	auto DrawPointer = [&](const System *system, const Color &color) -> void {
		Point position = zoom * (system->Position() + center);
		PointerShader::Add(position, angle, 14.f, 19.f, -4.f, black);
		PointerShader::Add(position, angle, 8.f, 15.f, -6.f, color);
	};
	auto DrawRing = [&](const System *system, const Color &color) -> void {
		RingShader::Add(zoom * (system->Position() + center), 22.f, 20.5f, color);
	};

	PointerShader::Bind();
	{
		const System *source = selectedEntry->SourceSystem();
		if(source && source->IsValid() && player.CanView(*source))
			DrawPointer(source, sourceColor);
		for(const System *system : selectedEntry->MarkSystems())
			if(system->IsValid() && player.CanView(*system))
				DrawPointer(system, markColor);
	}
	PointerShader::Unbind();
	RingShader::Bind();
	{
		for(const System *system : selectedEntry->CircleSystems())
			if(system->IsValid() && player.CanView(*system))
				DrawRing(system, markColor);
	}
	RingShader::Unbind();
}
