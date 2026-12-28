/* ShipyardPanel.cpp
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

#include "ShipyardPanel.h"

#include "text/Alignment.h"
#include "comparators/BySeriesAndIndex.h"
#include "ClickZone.h"
#include "DialogPanel.h"
#include "text/DisplayText.h"
#include "shader/FillShader.h"
#include "text/Font.h"
#include "text/FontSet.h"
#include "text/Format.h"
#include "GameData.h"
#include "Gamerules.h"
#include "Government.h"
#include "Mission.h"
#include "Phrase.h"
#include "Planet.h"
#include "PlayerInfo.h"
#include "Point.h"
#include "Screen.h"
#include "Ship.h"
#include "ShipNameDialogPanel.h"
#include "image/Sprite.h"
#include "image/SpriteSet.h"
#include "shader/SpriteShader.h"
#include "text/Truncate.h"
#include "UI.h"

#include <algorithm>
#include <utility>

class System;

using namespace std;

namespace {
	constexpr int MAX_LIST = 20;
}



ShipyardPanel::ShipyardPanel(PlayerInfo &player, const Sale<Ship> &stock)
	: ShopPanel(player, false), modifier(0), shipyard(stock), initialFleetUsage(player.FleetCost())
{
	for(const auto &[name, ship] : GameData::Ships())
		catalog[ship.Attributes().Category()].push_back(name);

	for(auto &names : catalog | views::values)
		ranges::sort(names, BySeriesAndIndex<Ship>());
}



void ShipyardPanel::Step()
{
	ShopPanel::Step();
	ShopPanel::CheckForMissions(Mission::SHIPYARD);
	ShopPanel::ValidateSelectedShips();
	if(!GetUI().IsTop(this) || DoHelp("shipyard", player) || hasDoneFleetCapacityWarning)
		return;

	int capacity = player.FleetCapacity();
	if(initialFleetUsage <= capacity && player.FleetCost() > capacity)
	{
		hasDoneFleetCapacityWarning = true;
		bool shipCap = GameData::GetGamerules().GetFleetSizeLimitation() == Gamerules::FleetSizeLimitation::SHIP_CAP;
		GetUI().Push(DialogPanel::Info("The escorts that you currently have active put you over your fleet capacity. "
			"You will not be able to depart from this planet unless you park or sell your escorts to make room"s +
			(shipCap ? "." : ", or change your flagship to a ship with a higher cost toward your limit, as "
			"your flagship does not count toward the fleet capacity.")));
	}
}



int ShipyardPanel::TileSize() const
{
	return SHIP_SIZE;
}



bool ShipyardPanel::HasItem(const string &name) const
{
	const Ship *ship = GameData::Ships().Get(name);
	return shipyard.Has(ship);
}



void ShipyardPanel::DrawItem(const string &name, const Point &point)
{
	const Ship *ship = GameData::Ships().Get(name);
	zones.emplace_back(point, Point(SHIP_SIZE, SHIP_SIZE), ship);
	if(point.Y() + SHIP_SIZE / 2 < Screen::Top() || point.Y() - SHIP_SIZE / 2 > Screen::Bottom())
		return;

	DrawShip(*ship, point, ship == selectedShip);
}



double ShipyardPanel::ButtonPanelHeight() const
{
	// The 50 = (3 x 10 (pad) + 20 x 1 (text)) for the credit information line.
	// Add 20 to make room for the fleet capacity line if that gamerule is active.
	return 50 + BUTTON_HEIGHT * 3 + BUTTON_ROW_PAD * 2 + 20 * hasFleetCapacity;
}



double ShipyardPanel::DrawDetails(const Point &center)
{
	string selectedItem = "No Ship Selected";
	const Font &font = FontSet::Get(14);

	double heightOffset = 20.;

	if(selectedShip)
	{
		selectedItem = selectedShip->DisplayModelName();

		const Point spriteCenter(center.X(), center.Y() + 20 + TileSize() / 2);
		const Point startPoint(center.X() - INFOBAR_WIDTH / 2 + 20, center.Y() + 20 + TileSize());
		const Sprite *background = SpriteSet::Get("ui/shipyard selected");
		SpriteShader::Draw(background, spriteCenter);

		const Sprite *shipSprite = selectedShip->GetSprite();
		if(shipSprite)
		{
			const float spriteScale = min(1.f, (INFOBAR_WIDTH - 60.f) / max(shipSprite->Width(), shipSprite->Height()));
			const Swizzle *swizzle = selectedShip->CustomSwizzle()
				? selectedShip->CustomSwizzle() : GameData::PlayerGovernment()->GetSwizzle();
			DrawThumbnail(*selectedShip, true, spriteCenter, spriteScale, swizzle);
		}

		heightOffset = startPoint.Y() + DrawShipInfo(startPoint, *selectedShip, true);
	}

	// Draw this string representing the selected ship (if any), centered in the details side panel.
	const Color &bright = *GameData::Colors().Get("bright");
	const Point selectedPoint(center.X() - INFOBAR_WIDTH / 2, center.Y());
	font.Draw({selectedItem, {INFOBAR_WIDTH, Alignment::CENTER, Truncate::MIDDLE}},
		selectedPoint, bright);

	return heightOffset;
}



void ShipyardPanel::DrawButtons()
{
	// There will be three rows of buttons:
	//  [    Buy    ] [  (Un)Park  ]
	//  [    Sell   ] [  Sell Hull ] [   Rewire  ]
	//    Quantity [Dropdown]        [   Leave   ]
	constexpr double rowOffsetY = BUTTON_HEIGHT + BUTTON_ROW_PAD;
	const double rowBaseY = Screen::BottomRight().Y() - 2 * rowOffsetY - .5 * BUTTON_HEIGHT - BUTTON_ROW_START_PAD;
	constexpr double buttonOffsetX = BUTTON_WIDTH + BUTTON_COL_PAD;
	const double buttonCenterX = Screen::Right() - SIDEBAR_WIDTH / 2 - 1.;
	const Point buttonSize{BUTTON_WIDTH, BUTTON_HEIGHT};

	// Draw the button panel (shop side panel footer).
	const Point buttonPanelSize(SIDEBAR_WIDTH, ButtonPanelHeight());
	const Rectangle buttonsFooter(Screen::BottomRight() - .5 * buttonPanelSize, buttonPanelSize);
	FillShader::Fill(buttonsFooter, *GameData::Colors().Get("shop side panel background"));
	FillShader::Fill(
		Point(Screen::Right() - SIDEBAR_WIDTH / 2, Screen::Bottom() - ButtonPanelHeight()),
		Point(SIDEBAR_WIDTH, 1), *GameData::Colors().Get("shop side panel footer"));

	// Set up font size and colors for the credits.
	const Font &font = FontSet::Get(14);
	const Color &bright = *GameData::Colors().Get("bright");
	const Color &dim = *GameData::Colors().Get("medium");

	// Draw the row for credits display.
	const Point creditsPoint(
		Screen::Right() - SIDEBAR_WIDTH + 10,
		Screen::Bottom() - ButtonPanelHeight() + 10);
	font.Draw("You have:", creditsPoint, dim);
	const string credits = Format::CreditString(player.Accounts().Credits());
	font.Draw({credits, {SIDEBAR_WIDTH - 20, Alignment::RIGHT}}, creditsPoint, bright);

	// Draw the row for your fleet capacity.
	if(hasFleetCapacity)
	{
		const Point fleetCapPoint(
			Screen::Right() - SIDEBAR_WIDTH + 10,
			Screen::Bottom() - ButtonPanelHeight() + 30);
		font.Draw("Fleet Capacity:", fleetCapPoint, dim);
		string limit = Format::AbbreviatedNumber(player.FleetCost()) + " / "
			+ Format::AbbreviatedNumber(player.FleetCapacity());
		font.Draw({limit, {SIDEBAR_WIDTH - 20, Alignment::RIGHT}}, fleetCapPoint, bright);
	}

	// Clear the buttonZones, they will be populated again as buttons are drawn.
	buttonZones.clear();

	// Row 1:
	DrawButton("_Buy",
		Rectangle(Point(buttonCenterX + buttonOffsetX * -1, rowBaseY + rowOffsetY * 0), buttonSize),
		static_cast<bool>(CanDoBuyButton()), hoverButton == 'b', 'b');
	// ShopPanel handles the k/P shortcut.
	const Ship *flagship = player.Flagship();
	bool anyEscortParked = ranges::any_of(playerShips,
		[&](const Ship *ship){ return ship != flagship && ship->IsParked(); });
	DrawButton(anyEscortParked ? "Un__par_k" : "__Par_k",
		Rectangle(Point(buttonCenterX + buttonOffsetX * 0, rowBaseY + rowOffsetY * 0), buttonSize),
		playerShips.size() > 1 || (playerShip && playerShip != flagship), hoverButton == 'k', 'k');
	// Row 2:
	DrawButton("_Sell",
		Rectangle(Point(buttonCenterX + buttonOffsetX * -1, rowBaseY + rowOffsetY * 1), buttonSize),
		!playerShips.empty(), hoverButton == 's', 's');
	DrawButton("Sell H_ull",
		Rectangle(Point(buttonCenterX + buttonOffsetX * 0, rowBaseY + rowOffsetY * 1), buttonSize),
		!playerShips.empty(), hoverButton == 'u', 'u');
	DrawButton("_Rewire",
		Rectangle(Point(buttonCenterX + buttonOffsetX * 1, rowBaseY + rowOffsetY * 1), buttonSize),
		static_cast<bool>(CanRewire()), hoverButton == 'r', 'r');
	// Row 3:
	DrawButton("_Leave",
		Rectangle(Point(buttonCenterX + buttonOffsetX * 1, rowBaseY + rowOffsetY * 2), buttonSize),
		true, hoverButton == 'l', 'l');

	font.Draw("Quantity:", Screen::BottomRight() - Point(SIDEBAR_WIDTH - 10, 33), dim);

	const Point sqCenter = Screen::BottomRight() - Point(135, 25);
	selectedQuantity->SetPosition(Rectangle(sqCenter, {86, 20}));

	// Draw tooltips for the button being hovered over:
	string tooltip = GameData::Tooltip(string("shipyard: ") + hoverButton);
	if(!tooltip.empty())
	{
		buttonsTooltip.IncrementCount();
		if(buttonsTooltip.ShouldDraw())
		{
			buttonsTooltip.SetZone(buttonsFooter);
			buttonsTooltip.SetText(tooltip);
			buttonsTooltip.Draw();
		}
	}
	else
		buttonsTooltip.DecrementCount();

	// Draw the tooltip for your full number of credits.
	const Rectangle creditsBox = Rectangle::FromCorner(creditsPoint,
		Point(SIDEBAR_WIDTH - 20, 15 + 20 * hasFleetCapacity));
	if(creditsBox.Contains(hoverPoint))
	{
		creditsTooltip.IncrementCount();
		if(creditsTooltip.ShouldDraw())
		{
			creditsTooltip.SetZone(creditsBox);
			string tooltipText = Format::CreditString(player.Accounts().Credits(), false);
			if(hasFleetCapacity)
				tooltipText += '\n' + Format::Number(player.FleetCost()) + " out of "
					+ Format::Number(player.FleetCapacity()) + " fleet capacity utilized";
			creditsTooltip.SetText(tooltipText);
			creditsTooltip.Draw();
		}
	}
	else
		creditsTooltip.DecrementCount();
}



ShopPanel::TransactionResult ShipyardPanel::HandleShortcuts(SDL_Keycode key)
{
	TransactionResult result = false;
	if(key == 'b')
	{
		// Buy up to <modifier> ships.
		result = CanDoBuyButton();
		if(result)
			DoBuyButton();
	}
	else if(key == 's')
	{
		// Sell selected ships and outfits.
		if(playerShip)
			Sell(false);
		else
			result = "No ship selected.";
	}
	else if(key == 'u')
	{
		// Sell selected ships and move outfits to Storage.
		if(playerShip)
			Sell(true);
		else
			result = "No ship selected.";
	}
	else if(key == 'r')
	{
		// Repair selected ships if able.
		result = CanRewire();
		if(result)
			Rewire();
	}

	return result;
}



ShopPanel::TransactionResult ShipyardPanel::CanDoBuyButton() const
{
	if(!selectedShip)
		return false;

	int64_t cost = player.StockDepreciation().Value(*selectedShip, day);

	// Check that the player has any necessary licenses.
	int64_t licenseCost = LicenseCost(&selectedShip->Attributes());
	if(licenseCost < 0)
		return "Buying this ship requires a special license. "
			"You will probably need to complete some sort of mission to get one.";

	// Check if the player can't pay.
	cost += licenseCost;
	if(player.Accounts().Credits() < cost)
	{
		// Check if ships could be sold to pay for the new ship.
		for(const auto &it : player.Ships())
			cost -= player.FleetDepreciation().Value(*it, day);

		if(player.Accounts().Credits() >= cost)
		{
			string ship = (player.Ships().size() == 1) ? "your current ship" : "some of your ships";
			return "You do not have enough credits to buy this ship. "
				"If you want to buy it, you must sell " + ship + " first.";
		}

		// Check if the license cost is the tipping point.
		if(player.Accounts().Credits() >= cost - licenseCost)
			return "You do not have enough credits to buy this ship, "
				"because it will cost you an extra " + Format::AbbreviatedNumber(licenseCost) +
				" credits to buy the necessary licenses. "
				"Consider checking if the bank will offer you a loan.";

		return "You do not have enough credits to buy this ship. "
				"Consider checking if the bank will offer you a loan.";
	}
	return true;
}



void ShipyardPanel::DoBuyButton()
{
	int64_t licenseCost = LicenseCost(&selectedShip->Attributes());
	if(licenseCost < 0)
		return;

	const string &quantity = selectedQuantity->Text();
	modifier = quantity.empty() ? 1 : stoi(quantity);
	string message;
	if(licenseCost)
		message = "Note: you will need to pay " + Format::CreditString(licenseCost)
			+ " for the licenses required to operate this ship, in addition to its cost."
			" If that is okay with you, go ahead and enter a name for your brand new ";
	else
		message = "Enter a name for your brand new ";

	if(modifier == 1)
		message += selectedShip->DisplayModelName() + "! (Or leave it blank to use a randomly chosen name.)";
	else
		message += selectedShip->PluralModelName() + "! (Or leave it blank to use randomly chosen names.)";

	GetUI().Push(ShipNameDialogPanel::Create(
			DialogPanel::FunctionButton(this, "Buy", 'b', &ShipyardPanel::BuyShip),
			message));
}



void ShipyardPanel::Sell(bool storeOutfits)
{
	int count = playerShips.size();
	int initialCount = count;
	string message;

	if(storeOutfits && !planet->HasOutfitter())
	{
		message = "WARNING: This planet has no Outfitter. "
			"There is no way to retain the outfits in storage.\n";
		storeOutfits = false;
	}
	// Never allow keeping outfits where they cannot be retrieved.
	// TODO: Consider how to keep outfits in Cargo in the future.

	if(!storeOutfits)
		message += "Sell the ";
	else if(count == 1)
		message = "Sell the hull of the ";
	else
		message = "Sell the hulls of the ";
	if(count == 1)
		message += playerShip->GivenName();
	else if(count <= MAX_LIST)
	{
		auto it = playerShips.begin();
		message += (*it++)->GivenName();
		--count;

		if(count == 1)
			message += " and ";
		else
		{
			while(count-- > 1)
				message += ",\n" + (*it++)->GivenName();
			message += ",\nand ";
		}
		message += (*it)->GivenName();
	}
	else
	{
		auto it = playerShips.begin();
		message += (*it++)->GivenName() + ",\n";
		for(int i = 1; i < MAX_LIST - 1; ++i)
			message += (*it++)->GivenName() + ",\n";

		message += "and " + to_string(count - (MAX_LIST - 1)) + " other ships";
	}
	// To allow calculating the sale price of all the ships in the list,
	// temporarily copy into a shared_ptr vector:
	vector<shared_ptr<Ship>> toSell;
	for(const auto &it : playerShips)
		toSell.push_back(it->shared_from_this());
	int64_t total = player.FleetDepreciation().Value(toSell, day, storeOutfits);

	message += ((initialCount > 2) ? "\nfor " : " for ") + Format::CreditString(total) + "?";

	if(storeOutfits)
	{
		message += " Any outfits will be placed in storage.";
		GetUI().Push(DialogPanel::CallFunctionIfOk(this, &ShipyardPanel::SellShipChassis, message, Truncate::MIDDLE));
	}
	else
		GetUI().Push(DialogPanel::CallFunctionIfOk(this, &ShipyardPanel::SellShipAndOutfits, message, Truncate::MIDDLE));
}



ShopPanel::TransactionResult ShipyardPanel::CanRewire()
{
	shipsToRewire.clear();

	if(!playerShip)
		return "No ship selected.";

	bool cannotUnlock = false;
	for(Ship *selected : playerShips)
	{
		if(!selected->IsLocked())
			continue;
		if(selected->CannotUnlock())
		{
			cannotUnlock = true;
			continue;
		}
		shipsToRewire.insert(selected);
	}

	if(shipsToRewire.empty())
	{
		bool singleSelection = playerShips.size() == 1;
		if(cannotUnlock)
			return (singleSelection ? "The selected ship" : "At least one of the selected ships")
				+ " cannot be rewired."s;
		return "The selected ship"s + (singleSelection ? " does" : "s do") + " not need rewired";
	}

	int64_t cost = 0;
	int64_t minimum = 0;
	for(const auto &it : shipsToRewire)
	{
		cost += it->RewiringCost();
		minimum = min(minimum, it->RewiringCost());
	}

	int64_t credits = player.Accounts().Credits();
	if(credits < cost)
	{
		if(shipsToRewire.size() == 1)
			return "You do not have enough credits to rewire this ship. "
					"Consider checking if the bank will offer you a loan.";

		// Alert the player if any of the selected ships could be rewired individually.
		if(credits >= minimum)
		{
			return "You do not have enough credits to rewire all the selected ships at once. "
					"Select fewer ships if you want to rewire some of them.";
		}

		return "You do not have enough credits to rewire the selected ships. "
				"Consider checking if the bank will offer you a loan.";
	}

	return true;
}



void ShipyardPanel::Rewire()
{
	int count = shipsToRewire.size();
	string message = "Rewire the ";

	if(count == 1)
		message += (*shipsToRewire.begin())->GivenName() + "?";
	else
		message += "following ships?\n" + Format::IndentedList(shipsToRewire,
			[](const Ship *ship) -> string { return ship->GivenName(); },
			MAX_LIST);

	int64_t total = 0;
	for(const auto &it : shipsToRewire)
		total += it->RewiringCost();

	if(total)
		message += (count > 1 ? "\n" : " ") + "It will cost "s + Format::CreditString(total) + ".";
	GetUI().Push(DialogPanel::CallFunctionIfOk(this, &ShipyardPanel::RewireShips, message, Truncate::MIDDLE));
}



bool ShipyardPanel::BuyShip(const string &name)
{
	int64_t licenseCost = LicenseCost(&selectedShip->Attributes());
	if(licenseCost)
	{
		player.Accounts().AddCredits(-licenseCost);
		for(const string &licenseName : selectedShip->Attributes().Licenses())
			if(!player.HasLicense(licenseName))
				player.AddLicense(licenseName);
	}

	for(int i = 1; i <= modifier; ++i)
	{
		// If no name is given, choose a random name. Otherwise, if buying
		// multiple ships, append a number to the given ship name.
		string shipName = name;
		if(name.empty())
			shipName = GameData::Phrases().Get("civilian")->Get();
		else if(modifier > 1)
			shipName += " " + to_string(i);

		if(!player.BuyShip(selectedShip, shipName))
			break;
	}

	playerShip = &*player.Ships().back();
	playerShips.clear();
	playerShips.insert(playerShip);
	CheckSelection();

	// Close the dialog.
	return true;
}



void ShipyardPanel::SellShipAndOutfits()
{
	SellShip(false);
}



void ShipyardPanel::SellShipChassis()
{
	SellShip(true);
}



void ShipyardPanel::SellShip(bool storeOutfits)
{
	// Sell unlocked ships before selling locked ones so that the unlocked ships
	// use the higher value depreciation records first.
	for(auto it = playerShips.begin(); it != playerShips.end(); )
	{
		Ship *ship = *it;
		if(!ship->IsLocked())
		{
			player.SellShip(ship, storeOutfits);
			it = playerShips.erase(it);
		}
		else
			++it;
	}
	for(Ship *ship : playerShips)
		player.SellShip(ship, storeOutfits);
	playerShips.clear();
	playerShip = nullptr;
	for(const shared_ptr<Ship> &ship : player.Ships())
		if(ship->GetSystem() == player.GetSystem() && !ship->IsDisabled())
		{
			playerShip = ship.get();
			break;
		}
	if(playerShip)
		playerShips.insert(playerShip);
}



void ShipyardPanel::RewireShips()
{
	for(Ship *ship : shipsToRewire)
	{
		ship->SetLock(false);
		player.Accounts().AddCredits(-ship->RewiringCost());
	}
}



int ShipyardPanel::FindItem(const string &text) const
{
	int bestIndex = 9999;
	int bestItem = -1;
	auto it = zones.begin();
	for(unsigned int i = 0; i < zones.size(); ++i, ++it)
	{
		const Ship *ship = it->GetShip();
		int index = Format::Search(ship->DisplayModelName(), text);
		if(index >= 0 && index < bestIndex)
		{
			bestIndex = index;
			bestItem = i;
			if(!index)
				return i;
		}
	}
	return bestItem;
}
