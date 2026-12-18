/* BoardingPanel.cpp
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

#include "BoardingPanel.h"

#include "text/Alignment.h"
#include "audio/Audio.h"
#include "CargoHold.h"
#include "Depreciation.h"
#include "DialogPanel.h"
#include "text/DisplayText.h"
#include "shader/FillShader.h"
#include "text/Font.h"
#include "text/FontSet.h"
#include "text/Format.h"
#include "GameData.h"
#include "Gamerules.h"
#include "Government.h"
#include "Information.h"
#include "Interface.h"
#include "Messages.h"
#include "OutfitInfoDisplay.h"
#include "PlayerInfo.h"
#include "Preferences.h"
#include "Random.h"
#include "RenderBuffer.h"
#include "Ship.h"
#include "ShipEvent.h"
#include "ShipInfoPanel.h"
#include "image/Sprite.h"
#include "image/SpriteSet.h"
#include "shader/SpriteShader.h"
#include "System.h"
#include "TextArea.h"
#include "UI.h"

#include <algorithm>
#include <cmath>
#include <ranges>
#include <utility>

using namespace std;

namespace {
	// Label for the description field of the detail pane.
	const string DESCRIPTION = "description";
}



// Constructor.
BoardingPanel::BoardingPanel(PlayerInfo &player, const shared_ptr<Ship> &victim)
	: player(player), you(player.FlagshipPtr()), victim(victim),
	collapsed(player.Collapsed("boarding")),
	loadingCircle(30.f, 10, 2.),
	tooltip(300, Alignment::LEFT, Tooltip::Direction::DOWN_RIGHT, Tooltip::Corner::BOTTOM_LEFT,
		GameData::Colors().Get("tooltip background"), GameData::Colors().Get("medium"), true),
	attackOdds(*you, *victim), defenseOdds(*victim, *you), pastCasualties(player.GetBoardingCasualties(victim))
{
	Audio::Pause();
	// The escape key should close this panel rather than bringing up the main menu.
	SetInterruptible(false);

	// Figure out how much the victim's commodities are worth in the current
	// system and add them to the list of plunder.
	const System &system = *player.GetSystem();
	for(const auto &[commodity, count] : victim->Cargo().Commodities())
		if(count)
			plunder.emplace_back(commodity, count, system.Trade(commodity));

	// You cannot plunder hand to hand weapons, because they are kept in the
	// crew's quarters, not mounted on the exterior of the ship. Certain other
	// outfits are also unplunderable, like outfits expansions.
	auto AddPlunder = [this](const map<const Outfit *, int> &outfits, bool inCargo) -> void {
		for(auto &[outfit, count] : outfits)
		{
			// Don't include outfits that are installed and unplunderable or unremovable,
			// but such outfits can still be stolen from cargo.
			if(!count || (!inCargo && (outfit->GetPrecise("unplunderable") || outfit->GetPrecise("unremovable"))))
				continue;
			plunder.emplace_back(outfit, count, inCargo);
		}
	};
	AddPlunder(victim->Outfits(), false);
	AddPlunder(victim->Cargo().Outfits(), true);

	const Interface *boarding = GameData::Interfaces().Get("boarding");
	messageDisplay = make_shared<TextArea>();
	messageDisplay->SetFont(FontSet::Get(Preferences::GetFontSize()));
	messageDisplay->SetParagraphBreak(0);
	messageDisplay->SetColor(*GameData::Colors().Get("bright"));
	messageDisplay->SetAlignment(Preferences::GetTextAlignment());
	messageDisplay->SetRect(boarding->GetBox("messages"));
	AddChild(messageDisplay);

	canCapture = victim->IsCapturable() || player.CaptureOverriden(victim);
	// Some "ships" do not represent something the player could actually pilot.
	if(!canCapture)
		AddMessage("This is not a ship that you can capture.");
	else if(player.FleetCost() + victim->FleetCost() > player.FleetCapacity())
	{
		canCapture = false;
		AddMessage("You cannot capture this ship as doing so");
		AddMessage("would put you over your fleet capacity.");
	}
	else
	{
		attackOdds.Calculate();
		defenseOdds.Calculate();
	}

	// Sort the plunder by price per ton.
	sort(plunder.begin(), plunder.end());

	// Compute the height of the visible scroll area.
	Rectangle plunderTableInner = boarding->GetBox("plunder table: inner");
	scroll.SetDisplaySize(plunderTableInner.Height());
	scroll.SetMaxValue(max(0., 20. * plunder.size()));
}



BoardingPanel::~BoardingPanel()
{
	Audio::Resume();
}



void BoardingPanel::Step()
{
	step++;
	scroll.Step();
}



// Draw the panel.
void BoardingPanel::Draw()
{
	// Draw a translucent black scrim over everything beneath this panel.
	DrawBackdrop();

	zones.clear();

	// Draw the list of plunder.
	const Interface *boarding = GameData::Interfaces().Get("boarding");
	const Color &opaque = *GameData::Colors().Get("panel background");
	const Color &back = *GameData::Colors().Get("faint");
	const Color &dim = *GameData::Colors().Get("dim");
	const Color &medium = *GameData::Colors().Get("medium");
	const Color &bright = *GameData::Colors().Get("bright");
	const Sprite *cargo = SpriteSet::Get("ui/in cargo");
	const Sprite *installed = SpriteSet::Get("ui/installed");
	const Rectangle plunderTableFrame = boarding->GetBox("plunder table: frame");
	FillShader::Fill(plunderTableFrame, opaque);

	const Rectangle plunderTableInner = boarding->GetBox("plunder table: inner");
	int index = (scroll.AnimatedValue() - 10) / 20;
	int y = plunderTableInner.Top() - scroll.AnimatedValue() + 20 * index;
	int endY = 60;

	int tableWidth = plunderTableInner.Width();
	int sizeColWidth = boarding->GetValue("plunder table: size column: width");
	int iconOffset = boarding->GetValue("plunder table: icon offset");

	const Font &font = FontSet::Get(14);
	// Y offset to center the text in a 20-pixel high row.
	double fontOff = .5 * (20 - font.Height());
	tooltip.DecrementCount();
	tooltip.Clear();
	for( ; y < endY && static_cast<unsigned>(index) < plunder.size(); y += 20, ++index)
	{
		const Plunder &item = plunder[index];
		Rectangle plunderZone = Rectangle(Point(plunderTableFrame.Center().X(), y + 10.),
			Point(plunderTableFrame.Width(), 20.));
		Point pos(plunderTableInner.Left() + iconOffset, y + fontOff);

		// Check if this is the selected row.
		bool isSelected = (index == selected);
		if(isSelected)
			FillShader::Fill(plunderZone, back);

		// Draw the icon representing whether this item is in cargo or installed, and
		// determine if the player is hovering over this item.
		const Sprite *icon = item.InCargo() ? cargo : installed;
		SpriteShader::Draw(icon, pos + Point(-icon->Width() / 2., 8.));
		if(plunderZone.Contains(hoverPoint))
		{
			// The tooltip counter is decremented on every frame for this class,
			// so double-increment the counter when hovering on a zone.
			tooltip.IncrementCount();
			tooltip.IncrementCount();
			tooltip.SetZone(plunderZone);
			tooltip.SetText(GameData::Tooltip(item.InCargo() ? "boarding: in cargo" : "boarding: installed"));
		}

		// Color the item based on whether you have space for it.
		const Color &color = item.CanTake(*you) ? isSelected ? bright : medium : dim;
		font.Draw(item.Name(), pos, color);
		font.Draw({item.Value(), {tableWidth - sizeColWidth - iconOffset, Alignment::RIGHT}}, pos, color);
		font.Draw({item.Size(), {tableWidth - iconOffset, Alignment::RIGHT}}, pos, color);
	}

	// Set which buttons are active.
	Information info;
	if(CanExit())
		info.SetCondition("can exit");
	if(CanTake() == CanTakeResult::CAN_TAKE)
		info.SetCondition("can take");
	if(CanCapture())
		info.SetCondition("can capture");
	if(CanAttack() && (you->Crew() > 1 || !victim->RequiredCrew()))
		info.SetCondition("can attack");
	if(CanAttack())
		info.SetCondition("can defend");

	// This should always be true, but double check.
	int crew = 0;
	if(you)
	{
		info.SetString("cargo space", to_string(you->Cargo().Free()));
		if(canCapture)
		{
			crew = you->Crew();
			info.SetString("your crew", to_string(crew));
			info.SetString("your attack",
				Format::Number(attackOdds.AttackerPower(crew), 1, false));
			info.SetString("your defense",
				Format::Number(defenseOdds.DefenderPower(crew), 1, false));
		}
	}
	int vCrew = victim ? victim->Crew() : 0;
	if(victim && (canCapture || victim->IsYours()))
	{
		info.SetString("enemy crew", to_string(vCrew));
		info.SetString("enemy attack",
			Format::Number(defenseOdds.AttackerPower(vCrew), 1, false));
		info.SetString("enemy defense",
			Format::Number(attackOdds.DefenderPower(vCrew), 1, false));
	}
	if(victim && canCapture && !victim->IsYours())
	{
		// If you haven't initiated capture yet, show the self destruct odds in
		// the attack odds. It's illogical for you to have access to that info,
		// but not knowing what your true odds are is annoying.
		double odds = attackOdds.Odds(crew, vCrew);
		if(!isCapturing)
			odds *= (1. - victim->CaptureSelfDestructChance());
		info.SetString("attack odds",
			Format::Percentage(odds, 1, false));
		info.SetString("attack casualties",
			Format::Number(attackOdds.AttackerCasualties(crew, vCrew), 1, false));
		info.SetString("defense odds",
			Format::Percentage(1. - defenseOdds.Odds(vCrew, crew), 1, false));
		info.SetString("defense casualties",
			Format::Number(defenseOdds.DefenderCasualties(vCrew, crew), 1, false));
	}

	if(selected >= 0 && static_cast<unsigned>(selected) < plunder.size())
		info.SetCondition("has selection");

	boarding->Draw(info, this);
	DrawOutfitInfo();
	// Make sure the tooltip is drawn on top of the plunder list.
	tooltip.Draw();

	const Rectangle plunderListScrollbar = boarding->GetBox("plunder table: scrollbar");
	if(scroll.Scrollable())
		scrollBar.SyncDraw(scroll, plunderListScrollbar.TopRight(), plunderListScrollbar.BottomRight());
}



// A modified version of OutfitterPanel::DrawDetails()
void BoardingPanel::DrawOutfitInfo()
{
	if(static_cast<unsigned>(selected) >= plunder.size())
		return;
	const BoardingPanel::Plunder &item = plunder[selected];
	const Outfit *selectedOutfit = item.GetOutfit();
	if(!selectedOutfit)
		return;

	OutfitInfoDisplay outfitInfo;
	outfitInfo.Update(*selectedOutfit, player, false, collapsed.contains(DESCRIPTION));

	const Interface *boarding = GameData::Interfaces().Get("boarding");
	const Rectangle outfitPane = boarding->GetBox("outfit description pane");

	bool hasDescription = outfitInfo.DescriptionHeight();
	double descriptionOffset = hasDescription ? 40. : 0.;
	if(hasDescription && !collapsed.contains(DESCRIPTION))
		descriptionOffset = outfitInfo.DescriptionHeight();

	const Drawable &thumbnail = selectedOutfit->Thumbnail();
	const Sprite *thumbnailSprite = thumbnail.GetSprite();
	const float tileSize = thumbnailSprite
		? max(thumbnailSprite->Height(), static_cast<float>(OUTFIT_SIZE))
		: static_cast<float>(OUTFIT_SIZE);
	double bufferHeight = tileSize +
		descriptionOffset +
		outfitInfo.RequirementsHeight() +
		outfitInfo.AttributesHeight();

	// Add a blank area at the bottom if the pane is scrollable.
	bufferHeight += bufferHeight > outfitPane.Height() ? 30. : 0.;

	if(!outfitInfoBuffer)
		outfitInfoBuffer = make_unique<RenderBuffer>(Point{outfitPane.Width(), bufferHeight});
	auto target = outfitInfoBuffer->SetTarget();

	const Point thumbnailCenter(3.5, outfitInfoBuffer->Top() + static_cast<int>(tileSize / 2));
	const Point startPoint(outfitInfoBuffer->Left() + 5., outfitInfoBuffer->Top() + tileSize);

	const Sprite *background = SpriteSet::Get("ui/outfitter unselected");
	SpriteShader::Draw(background, thumbnailCenter);
	if(thumbnailSprite)
	{
		if(thumbnailSprite->IsLoaded())
		{
			thumbnail.UnpauseAnimation();
			SpriteShader::Draw(thumbnailSprite, thumbnailCenter, thumbnail.Zoom(), 0, thumbnail.GetFrame(step));
		}
		else if(thumbnailSprite->HasDimensions())
			loadingCircle.Draw(thumbnailCenter);
	}

	if(hasDescription)
	{
		if(collapsed.contains(DESCRIPTION))
		{
			const Font &font = FontSet::Get(14);
			const Color &dim = *GameData::Colors().Get("medium");
			font.Draw(DESCRIPTION, startPoint + Point(35., 12.), dim);
			const Sprite *collapsedArrow = SpriteSet::Get("ui/collapsed");
			SpriteShader::Draw(collapsedArrow, startPoint + Point(20., 20.));
		}
		else
			outfitInfo.DrawDescription(startPoint);

		// Calculate the click Zone for the description and add it.
		const Point descriptionDimensions(outfitPane.Width() - 2., descriptionOffset);
		const Point descriptionCenter(3., outfitInfoBuffer->Top() + descriptionOffset/2 + bufferHeight/2 -
			outfitScrollOffset + 10.);
		Rectangle clickBounds(outfitPane.Center() + descriptionCenter, descriptionDimensions);
		if(clickBounds.Overlaps(outfitPane))
		{
			Zone clickZone = Zone(
				Rectangle::WithCorners(
					Point{clickBounds.Left(), max(clickBounds.Top(), outfitPane.Top())},
					Point{clickBounds.Right(), min(clickBounds.Bottom(), outfitPane.Bottom())}
				),
				[this]() {
					outfitInfoBuffer.reset();
					outfitScrollOffset = 0.;
					if(collapsed.contains(DESCRIPTION))
						collapsed.erase(DESCRIPTION);
					else
						collapsed.insert(DESCRIPTION);
				}
			);
			zones.emplace_back(clickZone);
		}
	}

	const Point requirementsPoint(startPoint.X(), startPoint.Y() + descriptionOffset);
	const Point attributesPoint(startPoint.X(), requirementsPoint.Y() + outfitInfo.RequirementsHeight());
	outfitInfo.DrawRequirements(requirementsPoint);
	outfitInfo.DrawAttributes(attributesPoint);

	target.Deactivate();
	outfitInfoBuffer->SetFadePadding(15.f, 15.f);
	outfitInfoBuffer->Draw(outfitPane.Center(), outfitPane.Dimensions(), Point{0., outfitScrollOffset});
}



// Handle key presses or button clicks that were mapped to key presses.
bool BoardingPanel::KeyDown(SDL_Keycode key, Uint16 mod, const Command &command, bool isNewPress)
{
	if((key == 'd' || key == 'x' || key == SDLK_ESCAPE || (key == 'w' && (mod & (KMOD_CTRL | KMOD_GUI)))) && CanExit())
	{
		const Gamerules &rules = GameData::GetGamerules();
		Gamerules::CaptureProfitSharing profitSharing = rules.GetCaptureProfitSharing();
		// When closing the panel, mark the player dead if their ship was captured.
		if(playerDied)
			player.Die();
		// Handle any death benefits or crew bonuses that are owed.
		else if(profitSharing != Gamerules::CaptureProfitSharing::OFF)
		{
			bool all = profitSharing == Gamerules::CaptureProfitSharing::ALL_CREW;
			bool payCrewBonuses = profitSharing == Gamerules::CaptureProfitSharing::SURVIVING_CREW || all;
			bool payDeathBenefits = profitSharing == Gamerules::CaptureProfitSharing::DEAD_CREW || all;
			int minimumDeathBenefit = rules.CaptureMinimumDeathBenefit();

			int64_t deathBenefits = 0;
			int64_t crewBonuses = 0;
			int casualties = player.GetBoardingCasualties(victim);

			// Even if boarding wasn't successful, you may need to pay a minimum amount
			// per dead crew member.
			if(payDeathBenefits && minimumDeathBenefit)
			{
				// Account for any payments that were scheduled during past boarding attempts.
				deathBenefits = (casualties - pastCasualties) * minimumDeathBenefit;
			}
			// If capture of the ship was successful, then death benefits may be paid
			// based off of the value of the ship.
			if(successfulCapture)
			{
				// Determine the value per share of this ship.
				double crewShares = remainingCrew * rules.CaptureSurvivingCrewShares();
				double familyShares = casualties * rules.CaptureDeadCrewShares();
				double totalShares = rules.CaptureCaptainShares();
				if(payCrewBonuses)
					totalShares += crewShares;
				if(payDeathBenefits)
					totalShares += familyShares;
				if(totalShares)
				{
					int64_t captureValue = 0;
					double valueFraction = rules.CaptureValueBasis().value_or(Depreciation::Captured());
					if(rules.LockOnCapture())
					{
						// The impact of a ship being locked on its value only applies to the chassis.
						captureValue += victim->ChassisCost() * victim->RewiringMultiplier();
						for(const auto &[outfit, count] : victim->Outfits())
							captureValue += outfit->Cost() * count;
						captureValue *= valueFraction;
					}
					else
						captureValue = victim->Cost() * valueFraction;
					int64_t valuePerShare = captureValue / totalShares;

					if(payCrewBonuses)
						crewBonuses = crewShares * valuePerShare;
					if(payDeathBenefits)
					{
						// Benefits only need to be paid on a per-share basis if the
						// share size per crew is greater than the minimum per casualty.
						int64_t benefitsByShares = familyShares * valuePerShare;
						if(benefitsByShares > casualties * minimumDeathBenefit)
						{
							// Account for any payments that were scheduled during past boarding attempts.
							deathBenefits = benefitsByShares - pastCasualties * minimumDeathBenefit;
						}
					}
				}
			}
			if(deathBenefits || crewBonuses)
			{
				string message = "You must pay ";
				if(deathBenefits)
				{
					message += Format::Number(deathBenefits) + " credits in death benefits for the "
						+ ((casualties > 1) ? "families of your dead crew members" : "family of your dead crew member");
					if(crewBonuses)
						message += " and ";
				}
				if(crewBonuses)
				{
					message += Format::Number(crewBonuses) + " credits in crew bonuses for the surviving crew member"
						+ ((remainingCrew > 1) ? "s" : "");
				}
				Messages::Add({message + ".", GameData::MessageCategories().Get("normal")});
				if(deathBenefits)
					player.Accounts().AddDeathBenefits(deathBenefits);
				if(crewBonuses)
					player.Accounts().AddCrewBonuses(crewBonuses);
			}
		}
		GetUI().Pop(this);
	}
	else if(playerDied)
		return false;
	else if(key == 't')
	{
		CanTakeResult canTake = CanTake();
		if(canTake != CanTakeResult::CAN_TAKE)
		{
			string message;
			if(canTake == CanTakeResult::TARGET_YOURS)
				message = "You cannot plunder your own ship.";
			else if(canTake == CanTakeResult::NO_SELECTION)
				message = "No item selected.";
			else if(canTake == CanTakeResult::NO_CARGO_SPACE)
				message = "You do not have enough cargo space to take this item, and you cannot install it as ammo.";
			else
				message = "You cannot plunder now.";

			GetUI().Push(DialogPanel::Info(message));
			return true;
		}

		Plunder &selectedPlunder = plunder[selected];
		CargoHold &cargo = you->Cargo();
		int count = selectedPlunder.Count();

		const Outfit *outfit = selectedPlunder.GetOutfit();
		if(outfit)
		{
			// Check if this outfit is ammo for one of your weapons. If so, use
			// it to refill your ammo rather than putting it in cargo.
			int available = count;
			// Keep track of how many you actually took.
			count = 0;
			for(const auto &other : you->Outfits() | views::keys)
				if(other != outfit && other->AmmoStoredOrUsed().contains(outfit))
				{
					// Figure out how many of these outfits you can install.
					count = you->Attributes().CanAdd(*outfit, available);
					you->AddOutfit(outfit, count);
					// You have now installed as many of these items as possible.
					break;
				}
			// Transfer as many as possible of these outfits to your cargo hold.
			count += cargo.Add(outfit, available - count);
			if(selectedPlunder.InCargo())
			{
				victim->Cargo().Remove(outfit, count);
				if(GameData::GetGamerules().DepreciationCargoIsPlunder())
					player.PlunderOutfit(outfit, count);
			}
			else
			{
				victim->AddOutfit(outfit, -count);
				player.PlunderOutfit(outfit, count);
			}
		}
		else
			count = victim->Cargo().Transfer(selectedPlunder.Name(), count, cargo);

		// If all of the plunder of this type was taken, remove it from the list.
		// Otherwise, just update the count in the list item.
		if(count == selectedPlunder.Count())
		{
			plunder.erase(plunder.begin() + selected);
			if(!plunder.empty() && selected == static_cast<int>(plunder.size()))
			{
				--selected;
				outfitInfoBuffer.reset();
				outfitScrollOffset = 0.;
			}
			scroll.SetMaxValue(max(0., 20. * plunder.size()));
		}
		else
			selectedPlunder.Take(count);
	}
	else if(!isCapturing &&
			(key == SDLK_UP || key == SDLK_DOWN || key == SDLK_PAGEUP
			|| key == SDLK_PAGEDOWN || key == SDLK_HOME || key == SDLK_END))
		DoKeyboardNavigation(key);
	else if(key == 'c' && CanCapture())
	{
		// A ship that self-destructs checks once when you board it, and again
		// when you try to capture it, to see if it will self-destruct. This is
		// so that capturing will be harder than plundering.
		if(Random::Real() < victim->CaptureSelfDestructChance())
		{
			victim->SelfDestruct();
			GetUI().Pop(this);
			GetUI().Push(DialogPanel::Info("The moment you blast through the airlock, a series of explosions "
				"rocks the enemy ship. They appear to have set off their self-destruct sequence..."));
			return true;
		}
		isCapturing = true;
		AddMessage("The airlock blasts open. Combat has begun!");
		AddMessage("(It will end if you both choose to \"defend.\")");
	}
	else if((key == 'a' || key == 'd' || key == 'D') && CanAttack())
	{
		int yourStartCrew = you->Crew();
		int enemyStartCrew = victim->Crew();

		// Figure out what action the other ship will take. As a special case,
		// if you board them but immediately "defend" they will let you return
		// to your ship in peace. That is to allow the player to "cancel" if
		// they did not really mean to try to capture the ship.
		bool youAttack = (key == 'a' && (yourStartCrew > 1 || !victim->RequiredCrew()));
		if(key == 'a' && !youAttack)
			return true;
		bool enemyAttacks = defenseOdds.Odds(enemyStartCrew, yourStartCrew) > .5;
		if(isFirstCaptureAction && !youAttack)
			enemyAttacks = false;
		isFirstCaptureAction = false;

		// If neither side attacks, combat ends.
		if(!youAttack && !enemyAttacks)
		{
			AddMessage("You retreat to your ships. Combat ends.");
			isCapturing = false;
		}
		else
		{
			unsigned int yourCasualties = 0;
			unsigned int enemyCasualties = 0;

			// To speed things up, have multiple rounds of combat each time you
			// click the button, if you started with a lot of crew.
			int rounds = max(1, yourStartCrew / 5);
			for(int round = 0; round < rounds; ++round)
			{
				int yourCrew = you->Crew();
				int enemyCrew = victim->Crew();
				if(!yourCrew || !enemyCrew)
					break;

				if(youAttack)
				{
					// Your chance of winning this round is equal to the ratio of
					// your power to the enemy's power.
					double yourAttackPower = attackOdds.AttackerPower(yourCrew);
					double total = yourAttackPower + attackOdds.DefenderPower(enemyCrew);

					if(total)
					{
						if(Random::Real() * total >= yourAttackPower)
						{
							++yourCasualties;
							you->AddCrew(-1);
							if(you->Crew() <= 1)
								break;
						}
						else
						{
							++enemyCasualties;
							victim->AddCrew(-1);
							if(!victim->Crew())
								break;
						}
					}
				}
				if(enemyAttacks)
				{
					double yourDefensePower = defenseOdds.DefenderPower(yourCrew);
					double total = defenseOdds.AttackerPower(enemyCrew) + yourDefensePower;

					if(total)
					{
						if(Random::Real() * total >= yourDefensePower)
						{
							++yourCasualties;
							you->AddCrew(-1);
							if(!you->Crew())
								break;
						}
						else
						{
							++enemyCasualties;
							victim->AddCrew(-1);
							if(!victim->Crew())
								break;
						}
					}
				}
			}

			// Report what happened and how many casualties each side suffered.
			string message;
			if(youAttack && enemyAttacks)
				message = "You both attack. ";
			else if(youAttack)
				message = "You attack. ";
			else if(enemyAttacks)
				message = "They attack. ";

			if(yourCasualties && enemyCasualties)
				message += "You lose " + to_string(yourCasualties)
					+ " crew; they lose " + to_string(enemyCasualties) + ".";
			else if(yourCasualties)
				message += "You lose " + to_string(yourCasualties) + " crew.";
			else if(enemyCasualties)
				message += "They lose " + to_string(enemyCasualties) + " crew.";
			AddMessage(message);
			player.AddBoardingCasualties(victim, yourCasualties);

			// Check if either ship has been captured.
			if(!you->Crew())
			{
				AddMessage("You have been killed. Your ship is lost.");
				you->WasCaptured(victim);
				playerDied = true;
				isCapturing = false;
			}
			else if(!victim->Crew())
			{
				// Record how many crew, aside from the captain, are left alive after capturing this ship.
				remainingCrew = you->Crew() - 1;
				successfulCapture = true;
				AddMessage("You have succeeded in capturing this ship.");
				if(!victim->NeverLocked() && GameData::GetGamerules().LockOnCapture())
					AddMessage("Its computer systems are locked.");
				victim->GetGovernment()->Offend(ShipEvent::CAPTURE, victim->CrewValue());
				int crewTransferred = victim->WasCaptured(you);
				if(crewTransferred > 0)
				{
					string transferMessage = Format::Number(crewTransferred) + " crew member";
					if(crewTransferred == 1)
						transferMessage += " has";
					else
						transferMessage += "s have";
					transferMessage += " been transferred.";
					AddMessage(transferMessage);
				}
				// Warn the player if outfits exist that are widely illegal.
				bool foundIllegal = false;
				for(const auto &[outfit, count] : victim->Outfits())
					if(outfit->Get("illegal") > 0. || outfit->Get("atrocity") > 0.)
					{
						AddMessage("Found " + to_string(count) + " "
							+ (count == 1 ? outfit->DisplayName() : outfit->PluralName())
							+ "!");
						foundIllegal = true;
					}
				if(foundIllegal)
				{
					AddMessage("Illegal outfits can attract heavy penalties.");
					AddMessage("You may wish to avoid law enforcement!");
				}

				if(!victim->JumpsRemaining() && you->CanRefuel(*victim))
				{
					double fuelTransferred = you->TransferFuel(victim->JumpFuelMissing(), &*victim);
					if(fuelTransferred >= 1.)
						AddMessage(Format::Number(fuelTransferred, 0) + " fuel has been transferred.");
				}
				player.CaptureShip(victim);
				for(const Ship::Bay &bay : victim->Bays())
					if(bay.ship)
					{
						player.CaptureShip(bay.ship);
						player.HandleEvent(ShipEvent(you, bay.ship, ShipEvent::CAPTURE), GetUI());
					}
				isCapturing = false;

				// Report this ship as captured in case any missions care.
				ShipEvent event(you, victim, ShipEvent::CAPTURE);
				player.HandleEvent(event, GetUI());
			}
		}
	}
	else if(command.Has(Command::INFO))
		GetUI().Push(new ShipInfoPanel(player));

	return true;
}



// Handle mouse clicks.
bool BoardingPanel::Click(int x, int y, MouseButton button, int clicks)
{
	const Point clickPoint(x, y);
	for(const Zone &zone : zones)
		if(zone.Contains(clickPoint))
		{
			zone.Click();
			return true;
		}

	if(scroll.Scrollable() && scrollBar.SyncClick(scroll, x, y, button, clicks))
		return true;

	if(button != MouseButton::LEFT)
		return false;

	// Was the click inside the plunder list?
	const Interface *boarding = GameData::Interfaces().Get("boarding");
	Rectangle plunderTableFrame = boarding->GetBox("plunder table: frame");
	Rectangle plunderTableInner = boarding->GetBox("plunder table: inner");
	if(plunderTableFrame.Contains(Point(x, y)))
	{
		// These numerical gymnastics are to make sure the scrollable
		// area above the first item is not also clickable.
		unsigned index = (y + scroll.AnimatedValue() - plunderTableInner.Top() + 20) / 20;
		if(index > 0 && index <= plunder.size())
		{
			selected = index - 1;
			outfitInfoBuffer.reset();
			outfitScrollOffset = 0.;
		}
		}
	}

	return true;
}



bool BoardingPanel::Hover(int x, int y)
{
	scrollBar.Hover(x, y);
	return true;
}



// Allow scrolling by dragging a scrollable area.
bool BoardingPanel::Drag(double dx, double dy)
{
	// Outfit info panel.
	const Interface *boarding = GameData::Interfaces().Get("boarding");
	const Rectangle outfitPane = boarding->GetBox("outfit description pane");
	int mousePosX, mousePosY;
	SDL_GetMouseState(&mousePosX, &mousePosY);
	if(outfitPane.Contains(Screen::TopLeft() + Point(mousePosX, mousePosY)))
	{
		double maxOffset = outfitInfoBuffer ? outfitInfoBuffer->Height() - outfitPane.Height() : 0.;
		outfitScrollOffset = std::clamp(outfitScrollOffset - dy, 0., maxOffset);
		return true;
	}

	// Plunder list scroll bar.
	if(scroll.Scrollable() && scrollBar.SyncDrag(scroll, dx, dy))
		return true;

	// Plunder list can be drag-scrolled from anywhere else in the panel.
	scroll.Set(scroll - dy);
	return true;
}



// The scroll wheel can be used to scroll the plunder list.
bool BoardingPanel::Scroll(double dx, double dy)
{
	return Drag(0., dy * Preferences::ScrollSpeed());
}



// Constructor (commodity cargo).
BoardingPanel::Plunder::Plunder(const string &commodity, int count, int unitValue)
	: inCargo(true), name(commodity), outfit(nullptr), count(count), unitValue(unitValue)
{
	UpdateStrings();
}



// Constructor (outfit installed in the victim ship or transported as cargo).
BoardingPanel::Plunder::Plunder(const Outfit *outfit, int count, bool inCargo)
	: inCargo(inCargo), name(outfit->DisplayName()), outfit(outfit), count(count),
	unitValue(outfit->Cost() * ((outfit->GetPrecise("uninstallable") || outfit->GetPrecise("nondepreciable")) ? 1.
		: !inCargo || GameData::GetGamerules().DepreciationCargoIsPlunder() ? Depreciation::Plundered()
		: Depreciation::Full()))
{
	UpdateStrings();
}



// Sort by value per ton of mass.
bool BoardingPanel::Plunder::operator<(const Plunder &other) const
{
	// This may involve infinite values when the mass is zero, but that's okay.
	return (unitValue / UnitMass() > other.unitValue / other.UnitMass());
}



// Check how many of this item are left un-plundered. Once this is zero,
// the item can be removed from the list.
int BoardingPanel::Plunder::Count() const
{
	return count;
}



// Get the value of each unit of this plunder item.
int64_t BoardingPanel::Plunder::UnitValue() const
{
	return unitValue;
}



bool BoardingPanel::Plunder::InCargo() const
{
	return inCargo;
}



// Get the name of this item. If it is a commodity, this is its name.
const string &BoardingPanel::Plunder::Name() const
{
	return name;
}



// Get the mass, in the format "<count> x <unit mass>". If the count is
// 1, only the unit mass is reported.
const string &BoardingPanel::Plunder::Size() const
{
	return size;
}



// Get the total value (unit value times count) as a string.
const string &BoardingPanel::Plunder::Value() const
{
	return value;
}



// If this is an outfit, get the outfit. Otherwise, this returns null.
const Outfit *BoardingPanel::Plunder::GetOutfit() const
{
	return outfit;
}



// Find out how many of these I can take if I have this amount of cargo
// space free.
bool BoardingPanel::Plunder::CanTake(const Ship &ship) const
{
	// If there's cargo space for this outfit, you can take it.
	double mass = UnitMass();
	if(ship.Cargo().Free() >= mass)
		return true;

	// Otherwise, check if it is ammo for any of your weapons. If so, check if
	// you can install it as an outfit.
	if(outfit)
		for(const auto &other : ship.Outfits() | views::keys)
			if(other != outfit && other->AmmoStoredOrUsed().contains(outfit) && ship.Attributes().CanAdd(*outfit))
				return true;

	return false;
}



// Take some or all of this plunder item.
void BoardingPanel::Plunder::Take(int count)
{
	this->count -= count;
	UpdateStrings();
}



// Update the text to reflect a change in the item count.
void BoardingPanel::Plunder::UpdateStrings()
{
	double mass = UnitMass();
	if(count == 1)
		size = Format::Number(mass);
	else
		size = to_string(count) + " x " + Format::Number(mass);

	value = Format::AbbreviatedNumber(unitValue * count);
}



// Commodities come in units of one ton.
double BoardingPanel::Plunder::UnitMass() const
{
	return outfit ? outfit->Mass() : 1.;
}



// You can't exit this panel if you're engaged in hand to hand combat.
bool BoardingPanel::CanExit() const
{
	return !isCapturing;
}



// Check if you can take the given plunder item.
BoardingPanel::CanTakeResult BoardingPanel::CanTake() const
{
	// If your ship or the other ship has been captured:
	if(!you->IsYours())
		return CanTakeResult::OTHER;
	if(victim->IsYours())
		return CanTakeResult::TARGET_YOURS;
	if(isCapturing || playerDied)
		return CanTakeResult::OTHER;
	if(static_cast<unsigned>(selected) >= plunder.size())
		return CanTakeResult::NO_SELECTION;

	return plunder[selected].CanTake(*you) ? CanTakeResult::CAN_TAKE : CanTakeResult::NO_CARGO_SPACE;
}



// Check if it's possible to initiate hand to hand combat.
bool BoardingPanel::CanCapture() const
{
	// You can't click the "capture" button if you're already in combat mode.
	if(isCapturing || playerDied)
		return false;

	// If your ship or the other ship has been captured:
	if(!you->IsYours())
		return false;
	if(victim->IsYours())
		return false;
	if(!canCapture)
		return false;

	return (!victim->RequiredCrew() || you->Crew() > 1);
}



// Check if you are in the process of hand to hand combat.
bool BoardingPanel::CanAttack() const
{
	return isCapturing;
}



// Handle the keyboard scrolling and selection in the panel list.
void BoardingPanel::DoKeyboardNavigation(SDL_Keycode key)
{
	int original = selected;
	// Scrolling the list of plunder.
	if(key == SDLK_PAGEUP || key == SDLK_PAGEDOWN)
		// Keep one of the previous items onscreen while paging through.
		selected += 10 * ((key == SDLK_PAGEDOWN) - (key == SDLK_PAGEUP));
	else if(key == SDLK_HOME)
		selected = 0;
	else if(key == SDLK_END)
		selected = static_cast<int>(plunder.size() - 1);
	else
	{
		if(key == SDLK_UP)
			--selected;
		else if(key == SDLK_DOWN)
			++selected;
	}
	selected = max(0, min(static_cast<int>(plunder.size() - 1), selected));
	if(selected != original)
	{
		outfitInfoBuffer.reset();
		outfitScrollOffset = 0.;
	}

	// Scroll down at least far enough to view the current item.
	double minimumScroll = max(0., 20. * selected - 200.);
	double maximumScroll = 20. * selected;
	scroll.Set(clamp<double>(scroll, minimumScroll, maximumScroll));
}



void BoardingPanel::AddMessage(const string &message)
{
	messages += (messages.empty() ? "" : "\n") + message;
	messageDisplay->SetText(messages);
	messageDisplay->Validate(false);
	// Always scroll to the bottom to bring the newest message into focus.
	messageDisplay->SnapToBottom();
}
