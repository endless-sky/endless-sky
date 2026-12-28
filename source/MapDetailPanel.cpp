/* MapDetailPanel.cpp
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

#include "MapDetailPanel.h"

#include "text/Alignment.h"
#include "audio/Audio.h"
#include "Color.h"
#include "Command.h"
#include "CoreStartData.h"
#include "DialogPanel.h"
#include "text/DisplayText.h"
#include "shader/FillShader.h"
#include "text/Font.h"
#include "text/FontSet.h"
#include "GameData.h"
#include "Government.h"
#include "Information.h"
#include "Interface.h"
#include "text/Layout.h"
#include "MapOutfitterPanel.h"
#include "MapShipyardPanel.h"
#include "Planet.h"
#include "PlayerInfo.h"
#include "shader/PointerShader.h"
#include "Preferences.h"
#include "Rectangle.h"
#include "shader/RingShader.h"
#include "Screen.h"
#include "Ship.h"
#include "ShipJumpNavigation.h"
#include "image/Sprite.h"
#include "image/SpriteLoadManager.h"
#include "image/SpriteSet.h"
#include "shader/SpriteShader.h"
#include "StellarObject.h"
#include "System.h"
#include "TextArea.h"
#include "Trade.h"
#include "text/Truncate.h"
#include "UI.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <utility>
#include <vector>

using namespace std;

namespace {
	// Commodity comparison arrow min/max sizes
	constexpr double MIN_ARROW = 4;
	constexpr double MAX_ARROW = 14;

	// Convert the angle between two vectors into a sortable angle, i.e. an angle
	// plus a length that is used as a tie-breaker.
	pair<double, double> SortAngle(const Point &reference, const Point &point)
	{
		// Rotate the given point by the reference amount.
		Point rotated(reference.Dot(point), reference.Cross(point));

		// This will be the tiebreaker value: the length, squared.
		double length = rotated.Dot(rotated);
		// Calculate the angle, but rotated 180 degrees so that the discontinuity
		// comes at the reference angle rather than directly opposite it.
		double angle = atan2(-rotated.Y(), -rotated.X());

		// Special case: collinear with the reference vector. If the point is
		// a longer vector than the reference, it's the very best angle.
		// Otherwise, it is the very worst angle. (Note: this also is applied if
		// the angle is opposite (angle == 0) but then it's a no-op.)
		if(!rotated.Y())
			angle = copysign(angle, rotated.X() - reference.Dot(reference));

		// Return the angle, plus the length as a tie-breaker.
		return make_pair(angle, length);
	}
}

double MapDetailPanel::planetPanelHeight = 0.;



MapDetailPanel::MapDetailPanel(PlayerInfo &player, const System *system, bool fromMission)
	: MapPanel(player, system ? MapPanel::SHOW_REPUTATION : player.MapColoring(), system, fromMission)
{
	InitTextArea();
}



MapDetailPanel::MapDetailPanel(const MapPanel &panel, bool isStars)
	: MapPanel(panel), isStars(isStars)
{
	Audio::Pause();

	// Use whatever map coloring is specified in the PlayerInfo.
	commodity = isStars ? SHOW_STARS : player.MapColoring();

	InitTextArea();
}



void MapDetailPanel::Step()
{
	MapPanel::Step();

	scroll.Step();

	if(selectedSystem != shownSystem)
		GeneratePlanetCards(*selectedSystem);

	if(GetUI().IsTop(this) && player.GetPlanet() && player.GetDate() >= player.StartData().GetDate() + 12)
	{
		DoHelp("map advanced danger", player);
		DoHelp("map advanced ports", player);
		DoHelp("map advanced stars", player);
	}
	if(!player.GetPlanet())
		DoHelp("map", player);
}



void MapDetailPanel::Draw()
{
	MapPanel::Draw();

	clickZones.clear();

	DrawOrbits();
	DrawInfo();
	DrawKey();
	FinishDrawing(isStars ? "is stars" : "is ports");
}



double MapDetailPanel::GetScroll() const
{
	return scroll.AnimatedValue();
}



double MapDetailPanel::PlanetPanelHeight()
{
	return planetPanelHeight;
}



bool MapDetailPanel::Hover(int x, int y)
{
	const Interface *planetCardInterface = GameData::Interfaces().Get("map planet card");
	isPlanetViewSelected = (x < Screen::Left() + planetCardInterface->GetValue("width")
		&& y < Screen::Top() + PlanetPanelHeight());

	scrollbar.Hover(x, y);

	return isPlanetViewSelected ? true : MapPanel::Hover(x, y);
}



bool MapDetailPanel::Drag(double dx, double dy)
{
	if(scroll.Scrollable() && scrollbar.SyncDrag(scroll, dx, dy))
		return true;

	if(isPlanetViewSelected)
	{
		scroll.Scroll(-dy, 0);

		return true;
	}
	return MapPanel::Drag(dx, dy);
}



bool MapDetailPanel::Scroll(double dx, double dy)
{
	if(isPlanetViewSelected)
	{
		scroll.Scroll(-dy * Preferences::ScrollSpeed());

		return true;
	}
	return MapPanel::Scroll(dx, dy);
}



// Only override the ones you need; the default action is to return false.
bool MapDetailPanel::KeyDown(SDL_Keycode key, Uint16 mod, const Command &command, bool isNewPress)
{
	const double planetCardHeight = MapPlanetCard::Height();
	if(command.Has(Command::HELP))
	{
		DoHelp("map advanced danger", player, true);
		DoHelp("map advanced ports", player, true);
		DoHelp("map advanced stars", player, true);
		if(!player.GetPlanet())
			DoHelp("map", player, true);
	}
	else if((key == SDLK_TAB || command.Has(Command::JUMP)) && player.Flagship())
	{
		// Clear the selected planet, if any.
		selectedPlanet = nullptr;
		scroll.Set(0);
		vector<const System *> &plan = player.TravelPlan();
		// If a system is selected that is not at the end of the travel plan, then the player selected it
		// by either using the Find function, or by ctrl+clicking on it. If the player then hits jump while this
		// other system is selected, it should be added to the travel plan.
		if(selectedSystem != (plan.empty() ? player.GetSystem() : plan.front()))
		{
			Select(selectedSystem);
			return true;
		}
		// Toggle to the next link connected to the "source" system. If the
		// shift key is down, the source is the end of the travel plan; otherwise
		// it is one step before the end.
		const System *source = plan.empty() ? player.GetSystem() : plan.front();
		const System *next = nullptr;
		Point previousUnit = Point(0., -1.);
		if(!plan.empty() && !(mod & KMOD_SHIFT))
		{
			previousUnit = plan.front()->Position();
			plan.erase(plan.begin());
			next = source;
			source = plan.empty() ? player.GetSystem() : plan.front();
			previousUnit = (previousUnit - source->Position()).Unit();
		}
		Point here = source->Position();
		const System *original = next;

		// Depending on whether the flagship has a jump drive, the possible links
		// we can travel along are different:
		bool hasJumpDrive = player.Flagship()->JumpNavigation().HasJumpDrive();
		const set<const System *> &links = hasJumpDrive
			? source->JumpNeighbors(player.Flagship()->JumpNavigation().JumpRange()) : source->Links();

		// For each link we can travel from this system, check whether the link
		// is closer to the current angle (while still being larger) than any
		// link we have seen so far.
		auto bestAngle = make_pair(4., 0.);
		for(const System *it : links)
		{
			// Skip the currently selected link, if any, and non valid system links. Also skip links to
			// systems the player has not seen, and skip hyperspace links if the
			// player cannot view either end of them.
			if(!it->IsValid() || it == original)
				continue;
			if(!player.HasSeen(*it))
				continue;
			if(!(hasJumpDrive || player.CanView(*it) || player.CanView(*source)))
				continue;

			// Generate a sortable angle with vector length as a tiebreaker.
			// Otherwise if two systems are in exactly the same direction it is
			// not well defined which one comes first.
			auto angle = SortAngle(previousUnit, it->Position() - here);
			if(angle < bestAngle)
			{
				next = it;
				bestAngle = angle;
			}
		}
		if(next)
		{
			plan.insert(plan.begin(), next);
			Select(next);
		}
	}
	else if((key == SDLK_DELETE || key == SDLK_BACKSPACE) && player.HasTravelPlan())
	{
		vector<const System *> &plan = player.TravelPlan();
		plan.erase(plan.begin());
		Select(plan.empty() ? player.GetSystem() : plan.front());
	}
	else if(key == SDLK_DOWN)
	{
		if(!isPlanetViewSelected)
		{
			if(commodity < 0 || commodity == 9)
				SetCommodity(0);
			else
				SetCommodity(commodity + 1);
		}
		else
		{
			bool selectNext = false;
			for(auto &card : planetCards)
			{
				if(selectNext)
				{
					card.Select();
					double space = card.AvailableSpace();
					if(space < planetCardHeight)
						scroll.Scroll(planetCardHeight - space);
					break;
				}
				// We have this one selected, the next one will be selected instead.
				else if(card.IsSelected())
				{
					if(!planetCards.back().IsSelected())
						selectNext = true;
					card.Select(false);
				}
			}
			// If none/the last one are considered selected, it will select the first one from the list.
			if(!selectNext && !planetCards.empty())
			{
				scroll.Set(0);
				planetCards.front().Select();
			}
		}

	}
	else if(key == SDLK_UP)
	{
		if(!isPlanetViewSelected)
		{
			if(commodity <= 0)
				SetCommodity(9);
			else
				SetCommodity(commodity - 1);
		}
		else
		{
			MapPlanetCard *previousCard = &planetCards.front();
			bool anySelected = false;
			for(auto &card : planetCards)
			{
				if(card.IsSelected())
				{
					if(!planetCards.front().IsSelected())
						anySelected = true;
					previousCard->Select();
					card.Select(false);
					double space = previousCard->AvailableSpace();
					if(space < planetCardHeight)
						scroll.Scroll(space - planetCardHeight);
					break;
				}
				previousCard = &card;
			}
			if(!anySelected && !planetCards.empty())
			{
				scroll.Set(scroll.MaxValue() - scroll.DisplaySize());
				planetCards.back().Select();
			}
		}
	}
	else if(key == 'c')
		player.SetEscortDestination();
	else
		return MapPanel::KeyDown(key, mod, command, isNewPress);

	return true;
}



bool MapDetailPanel::Click(int x, int y, MouseButton button, int clicks)
{
	if(scroll.Scrollable() && scrollbar.SyncClick(scroll, x, y, button, clicks))
		return true;

	if(button == MouseButton::RIGHT)
	{
		if(commodity == SHOW_STARS && !player.CanView(*selectedSystem))
			return true;

		// TODO: rewrite the map panels to be driven from interfaces.txt so these XY
		// positions aren't hard-coded.
		else if(x >= Screen::Right() - 240 && y >= Screen::Top() + 10 && y <= Screen::Top() + 270)
		{
			// Only handle clicks on the actual orbits element, rather than the whole UI region.
			// (Note: this isn't perfect, and the clickable area extends into the angled sides a bit.)
			const Point orbitCenter(Screen::TopRight() + Point(-120., 160.));
			auto uiClick = Point(x, y) - orbitCenter;
			if(uiClick.Length() > 130)
				return true;

			// Only issue movement orders if the player is in-flight.
			if(player.GetPlanet())
				GetUI().Push(DialogPanel::Info("You cannot issue fleet movement orders while docked."));
			else if(!player.CanView(*selectedSystem))
				GetUI().Push(DialogPanel::Info("You must visit this system before you can send your fleet there."));
			else
				player.SetEscortDestination(selectedSystem, uiClick / scale);
		}
		return true;
	}

	if(button != MouseButton::LEFT)
		return MapPanel::Click(x, y, button, clicks);

	// Check all the click zones.
	Point clickPoint(x, y);
	for(const ClickZone<int> zone : clickZones)
		if(zone.Contains(clickPoint))
		{
			SetCommodity(zone.Value());
			return true;
		}

	// Check the planet cards.
	const Interface *planetCardInterface = GameData::Interfaces().Get("map planet card");
	const double planetCardWidth = planetCardInterface->GetValue("width");
	if(y <= Screen::Top() + planetPanelHeight + 30 && x <= Screen::Left() + planetCardWidth)
	{
		for(auto &card : planetCards)
		{
			// When changing the map mode, explicitly close all child panels (for example, scrollable text boxes).
			auto removeChildren = [this]()
			{
				for(auto &child : GetChildren())
					RemoveChild(child.get());
			};
			MapPlanetCard::ClickAction clickAction = card.Click(clickPoint, clicks);
			if(clickAction == MapPlanetCard::ClickAction::GOTO_SHIPYARD)
			{
				isStars = false;
				GetUI().Pop(this);
				removeChildren();
				GetUI().Push(new MapShipyardPanel(*this, true));
				break;
			}
			else if(clickAction == MapPlanetCard::ClickAction::GOTO_OUTFITTER)
			{
				isStars = false;
				GetUI().Pop(this);
				removeChildren();
				GetUI().Push(new MapOutfitterPanel(*this, true));
				break;
			}
			// Then this is the planet selected.
			else if(clickAction != MapPlanetCard::ClickAction::NONE)
			{
				selectedPlanet = card.GetPlanet();
				if(selectedPlanet && player.Flagship())
					player.SetTravelDestination(selectedPlanet);
				if(clickAction != MapPlanetCard::ClickAction::SELECTED)
					SetCommodity(static_cast<int>(clickAction));
			}
		}
		return true;
	}
	else if(x >= Screen::Right() - 240 && y <= Screen::Top() + 270)
	{
		// The player has clicked within the "orbits" scene.
		// Select the nearest planet to the click point.
		isStars = false;
		Point click = Point(x, y);
		selectedPlanet = nullptr;
		const double planetCardHeight = MapPlanetCard::Height();
		double distance = numeric_limits<double>::infinity();
		for(const auto &[planet, position] : planets)
		{
			double d = click.Distance(position);
			if(d < distance)
			{
				distance = d;
				selectedPlanet = planet;
				int place = 0;
				for(auto &planetCard : planetCards)
				{
					planetCard.Select(planetCard.GetPlanet() == selectedPlanet);
					if(planetCard.IsSelected())
						scroll.Set(place * planetCardHeight);
					++place;
				}
			}
		}
		if(selectedPlanet && player.Flagship())
			player.SetTravelDestination(selectedPlanet);

		return true;
	}

	// The click was not on an interface element, so check if it was on a system.
	MapPanel::Click(x, y, button, clicks);
	// If the system just changed, the selected planet is no longer valid.
	if(selectedPlanet && !selectedPlanet->IsInSystem(selectedSystem))
		selectedPlanet = nullptr;
	return true;
}



void MapDetailPanel::Resize()
{
	ResizeTextArea();
}



void MapDetailPanel::InitTextArea()
{
	description = make_shared<TextArea>();
	description->SetFont(FontSet::Get(Preferences::GetFontSize()));
	description->SetColor(*GameData::Colors().Get("medium"));
	description->SetAlignment(Preferences::GetTextAlignment());
	ResizeTextArea();
}



void MapDetailPanel::ResizeTextArea()
{
	const Interface *mapInterface = GameData::Interfaces().Get("map detail panel");
	descriptionXOffset = mapInterface->GetValue("description x offset");
	int descriptionWidth = mapInterface->GetValue("description width");
	description->SetRect(Rectangle::FromCorner(
		Point(Screen::Right() - descriptionXOffset - descriptionWidth, Screen::Top() + 50.),
		Point(descriptionWidth - 20, mapInterface->GetValue("description height"))
	));
}



void MapDetailPanel::GeneratePlanetCards(const System &system)
{
	set<const Planet *> shown;

	planetCards.clear();
	scroll.Set(0);
	unsigned number = 0;
	MapPlanetCard::ResetSize();
	for(const StellarObject &object : system.Objects())
		if(object.HasSprite() && object.HasValidPlanet())
		{
			// The same "planet" may appear multiple times in one system,
			// providing multiple landing and departure points (e.g. ringworlds).
			const Planet *planet = object.GetPlanet();
			if(planet->IsWormhole() || !planet->IsAccessible(player.Flagship()) || shown.contains(planet))
				continue;

			// Make sure that the sprite for this planet is loaded.
			SpriteLoadManager::LoadDeferred(GetUI().AsyncQueue(), object.GetSprite());
			planetCards.emplace_back(object, number, player.HasVisited(*planet), this);
			shown.insert(planet);
			++number;
		}
	// This must be done after all planet cards are generated
	// so that we know whether the government category is displaying.
	for(MapPlanetCard &card : planetCards)
		card.SelectCategory(MapPlanetCard::MapModeToCategory(commodity));
	shownSystem = &system;
}



// Draw the various information displays: system name & government, planetary
// details, trade prices, and details about the selected object.
void MapDetailPanel::DrawInfo()
{
	const Color &dim = *GameData::Colors().Get("dim");
	const Color &medium = *GameData::Colors().Get("medium");
	const Color &highlight = *GameData::Colors().Get("faint");

	const Color &back = *GameData::Colors().Get("map side panel background");

	const Interface *planetCardInterface = GameData::Interfaces().Get("map planet card");
	double planetCardHeight = MapPlanetCard::Height();
	double planetWidth = planetCardInterface->GetValue("width");
	const Interface *mapInterface = GameData::Interfaces().Get("map detail panel");
	double minPlanetPanelHeight = mapInterface->GetValue("min planet panel height");
	double maxPlanetPanelHeight = mapInterface->GetValue("max planet panel height");

	const double bottomGovY = mapInterface->GetValue("government Y");
	const Sprite *systemSprite = SpriteSet::Get("ui/map system");

	bool canView = player.CanView(*selectedSystem);

	// Draw the panel for the planets. If the system was not visited, no planets will be shown.
	const double minimumSize = max(minPlanetPanelHeight, Screen::Height() - bottomGovY - systemSprite->Height());
	planetPanelHeight = canView ? min(min(minimumSize, maxPlanetPanelHeight),
		(planetCards.size()) * planetCardHeight) : 0.;
	Point size(planetWidth, planetPanelHeight);
	// This needs to fill from the start of the screen.
	FillShader::Fill(Rectangle::FromCorner(Screen::TopLeft(), size), back);

	const double startingX = mapInterface->GetValue("starting X");
	Point uiPoint(Screen::Left() + startingX, Screen::Top());

	// Draw the basic information for visitable planets in this system.
	if(canView && !planetCards.empty())
	{
		uiPoint.Y() -= scroll.AnimatedValue();
		for(auto &card : planetCards)
		{
			// Fit another planet, if we can, also give scrolling freedom to reach the planets at the end.
			// This updates the location of the card so it needs to be called before AvailableSpace().
			card.DrawIfFits(uiPoint, hoverPoint);
			uiPoint.Y() += planetCardHeight;
		}
		scroll.SetMaxValue(planetCards.size() * planetCardHeight);
		scroll.SetDisplaySize(PlanetPanelHeight());

		// Edges:
		Point pos(Screen::Left(), Screen::Top());
		const Sprite *bottom = SpriteSet::Get("ui/bottom edge");
		Point edgePos = pos + Point(.5 * size.X(), size.Y());
		Point bottomOff(-23.5, .5 * bottom->Height() - 1);
		SpriteShader::Draw(bottom, edgePos + bottomOff);

		const Sprite *right = SpriteSet::Get("ui/right edge");
		Point rightOff(.5 * (size.X() + right->Width()) - 1, -right->Height() / 2.);
		SpriteShader::Draw(right, edgePos + rightOff);

		if(scroll.Scrollable())
		{
			const double arrowOffsetX = mapInterface->GetValue("arrow x offset");
			const double arrowOffsetY = mapInterface->GetValue("arrow y offset");

			Point topScroll(Screen::Left() + planetWidth + arrowOffsetX,
				Screen::Top() + arrowOffsetY);
			Point bottomScroll(Screen::Left() + planetWidth + arrowOffsetX,
				Screen::Top() - arrowOffsetY + planetPanelHeight);

			scrollbar.SyncDraw(scroll, topScroll, bottomScroll);
		}
	}

	const double textMargin = mapInterface->GetValue("text margin");
	uiPoint = Point(Screen::Left() + textMargin, Screen::Bottom() - bottomGovY);

	// Draw the information for the government of this system at the top of the trade sprite.
	SpriteShader::Draw(systemSprite, uiPoint + Point(systemSprite->Width() / 2. - textMargin, 0.));

	const Font &font = FontSet::Get(14);
	const Sprite *alertSprite = SpriteSet::Get(commodity == SHOW_DANGER ? "ui/red alert" : "ui/red alert grayed");
	const float alertScale = min<float>(1.f, min<double>(textMargin,
		font.Height()) / max(alertSprite->Width(), alertSprite->Height()));
	SpriteShader::Draw(alertSprite, uiPoint + Point(-textMargin / 2., -7. + font.Height() / 2.), alertScale);

	string systemName = player.KnowsName(*selectedSystem) ?
		selectedSystem->DisplayName() : "Unexplored System";
	const auto alignLeft = Layout(145, Truncate::BACK);
	font.Draw({systemName, alignLeft}, uiPoint + Point(0., -7.), medium);

	governmentY = uiPoint.Y() + textMargin;
	string gov = canView ? selectedSystem->GetGovernment()->DisplayName() : "Unknown Government";
	font.Draw({gov, alignLeft}, uiPoint + Point(0., 13.), (commodity == SHOW_GOVERNMENT) ? medium : dim);
	if(commodity == SHOW_GOVERNMENT)
		PointerShader::Draw(uiPoint + Point(0., 20.), Point(1., 0.),
			10.f, 10.f, 0.f, medium);

	const double tradeHeight = mapInterface->GetValue("trade height");
	uiPoint = Point(Screen::Left() + startingX, Screen::Bottom() - tradeHeight);

	// Trade sprite goes after at the bottom.
	const Sprite *tradeSprite = SpriteSet::Get("ui/map trade");
	SpriteShader::Draw(tradeSprite, uiPoint);
	tradeY = uiPoint.Y() - tradeSprite->Height() / 2. + 15.;

	// Adapt the coordinates for the text (the sprite is drawn from a center coordinate).
	uiPoint.X() -= (tradeSprite->Width() / 2. - textMargin);
	uiPoint.Y() -= (tradeSprite->Height() / 2. - textMargin);

	// Add the danger icon click zone.
	double margin = mapInterface->GetValue("text margin");
	clickZones.emplace_back(Rectangle::FromCorner(Point(Screen::Left(), governmentY - 25),
		Point(margin, 20)), SHOW_DANGER);
	if(clickZones.back().Contains(hoverPoint))
		FillShader::Fill(clickZones.back(), highlight);

	// Add the reputation click zone.
	clickZones.emplace_back(Rectangle::FromCorner(
		Point(Screen::Left() + margin, governmentY - 25),
		Point(160 - margin, 20)), SHOW_REPUTATION);
	if(clickZones.back().Contains(hoverPoint))
		FillShader::Fill(clickZones.back(), highlight);

	// Add the government click zone.
	clickZones.emplace_back(Rectangle::FromCorner(
		Point(Screen::Left() + margin, governmentY - 5),
		Point(160 - margin, 20)), SHOW_GOVERNMENT);
	if(clickZones.back().Contains(hoverPoint))
		FillShader::Fill(clickZones.back(), highlight);

	// Don't "compare" prices if the current system is uninhabited and thus has no prices to compare to.
	bool noCompare = !player.GetSystem() || !player.GetSystem()->IsInhabited(player.Flagship());
	int value = 0;
	double lowCompare = 0;
	double highCompare = 0;

	// When comparing prices, determine min/max deltas in order to represent commodity delta prices for displayed
	// commodities as a gradient.
	bool otherIsInhabited = selectedSystem->IsInhabited(player.Flagship());
	if(!noCompare && canView && otherIsInhabited)
	{
		for(const Trade::Commodity &commodity : GameData::Commodities())
		{
			value = selectedSystem->Trade(commodity.name);
			int localValue = player.GetSystem()->Trade(commodity.name);
			if(value && localValue)
			{
				value -= localValue;
				if(value < lowCompare)
					lowCompare = value;
				if(value > highCompare)
					highCompare = value;
			}
		}
	}

	int i = 0;
	for(const Trade::Commodity &commodity : GameData::Commodities())
	{
		bool isSelected = false;
		if(static_cast<unsigned>(this->commodity) < GameData::Commodities().size())
			isSelected = (&commodity == &GameData::Commodities()[this->commodity]);
		const Color &color = isSelected ? medium : dim;

		// The player clicked on a tradable commodity. Color the map by its price.
		// Add the click zone for this commodity.
		clickZones.emplace_back(Rectangle::FromCorner(Point(Screen::Left(), uiPoint.Y() - 2), Point(170, 20)), i);
		if(clickZones.back().Contains(hoverPoint))
			FillShader::Fill(clickZones.back(), highlight);
		font.Draw(commodity.name, uiPoint, color);

		string price;
		if(canView && otherIsInhabited)
		{
			value = selectedSystem->Trade(commodity.name);
			int localValue = (player.GetSystem() ? player.GetSystem()->Trade(commodity.name) : 0);
			if(!value)
				price = "----";
			else if(noCompare || player.GetSystem() == selectedSystem || !localValue)
				price = to_string(value);
			else
			{
				bool useParentheses = Preferences::Has(Preferences::MAP_PARENTHESIZE_PROFIT);
				value -= localValue;
				if(useParentheses)
					price += '(';
				if(value > 0)
					price += '+';
				price += to_string(value);
				if(useParentheses)
					price += ')';
			}

			// Draw colored icons when values are displayed.
			if(!noCompare && player.GetSystem() != selectedSystem)
			{
				// Determine the relative negativeness or positiveness of the value compared to low/high.
				// Note: if value is negative, lowCompare will be negative and if value is positive, highCompare will be
				// positive.
				double v = 0;
				if(value < 0)
					v = value / abs(lowCompare);
				else if(value > 0)
					v = value / highCompare;
				double arrowSize = (value == 0) ? 0 : (copysign(1., v) * MIN_ARROW) + (MAX_ARROW - MIN_ARROW) * v;
				// Draw up/down arrows based on price delta (value).
				PointerShader::Draw(uiPoint + Point(143, 7. - .5 * arrowSize), Point(0., -1), 20.f,
					static_cast<float>(arrowSize), 0.f, MapColor(v));
			}
			else
			{
				double halfCompare = .5 * (commodity.high - commodity.low);
				// Avoid divide by zero, though this really shouldn't be a problem.
				if(halfCompare < 1)
					halfCompare = 1;
				RingShader::Draw(uiPoint + Point(143, 8), OUTER, INNER,
					MapColor((value - (commodity.low + halfCompare)) / halfCompare));
			}
		}
		else
			price = (canView ? "n/a" : "?");

		const auto alignRight = Layout(130, Alignment::RIGHT, Truncate::BACK);
		font.Draw({price, alignRight}, uiPoint, color);

		if(isSelected)
			PointerShader::Draw(uiPoint + Point(0., 7.), Point(1., 0.), 10.f, 10.f, 0.f, color);

		uiPoint.Y() += 20.;
		++i;
	}

	if(selectedPlanet && !selectedPlanet->Description().IsEmptyFor()
			&& player.HasVisited(*selectedPlanet) && !selectedPlanet->IsWormhole())
	{
		const Sprite *panelSprite = SpriteSet::Get("ui/description panel");
		Point pos(Screen::Right() - descriptionXOffset - .5f * panelSprite->Width(),
			Screen::Top() + 30. + .5f * panelSprite->Height());
		SpriteShader::Draw(panelSprite, pos);

		description->SetText(selectedPlanet->Description().ToString());
		if(!descriptionVisible)
		{
			AddChild(description);
			descriptionVisible = true;
		}
	}
	else
	{
		RemoveChild(description.get());
		descriptionVisible = false;
	}

	Information mapInterfaceInfo;
	if(player.HasEscortDestination())
		mapInterfaceInfo.SetCondition("has escort destination");
	mapInterface->Draw(mapInterfaceInfo, this);
}



// Set the commodity coloring, and update the player info as well.
void MapDetailPanel::SetCommodity(int index)
{
	commodity = index;
	if(index != SHOW_STARS)
		isStars = false;

	player.SetMapColoring(commodity);
	for(MapPlanetCard &card : planetCards)
		card.SelectCategory(MapPlanetCard::MapModeToCategory(index));
}
