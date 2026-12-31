/* ShipInfoDisplay.cpp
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

#include "ShipInfoDisplay.h"

#include "text/Alignment.h"
#include "CapacityList.h"
#include "CategoryList.h"
#include "CategoryType.h"
#include "Depreciation.h"
#include "shader/FillShader.h"
#include "text/Format.h"
#include "GameData.h"
#include "Outfit.h"
#include "PlayerInfo.h"
#include "Ship.h"
#include "text/Table.h"
#include "Weapon.h"

#include <algorithm>
#include <map>
#include <sstream>

using namespace std;



ShipInfoDisplay::ShipInfoDisplay()
{
	isShip = true;
}



// Call this every time the ship changes.
// Panels that have scrolling abilities are not limited by space, allowing more detailed attributes.
void ShipInfoDisplay::Update(const Ship &ship, const PlayerInfo &player, bool hasFleetCapacity,
	bool descriptionCollapsed, bool scrollingPanel, bool isSale)
{
	if(isSale)
		UpdateDescription(ship.Description(), ship.Attributes().Licenses(), true);
	else
	{
		// If the given ship is not for sale, then it might not have a description.
		// Locate the description it's supposed to have from its definition.
		const Ship *definition = GameData::Ships().Get(ship.VariantName());
		UpdateDescription(definition->Description(), ship.Attributes().Licenses(), true);
	}
	UpdateAttributes(ship, player, hasFleetCapacity, descriptionCollapsed, scrollingPanel, isSale);
	const Depreciation &depreciation = ship.IsYours() ? player.FleetDepreciation() : player.StockDepreciation();
	UpdateOutfits(ship, player, depreciation);

	maximumHeight = max(descriptionHeight, max(attributesHeight, outfitsHeight));
}



int ShipInfoDisplay::GetAttributesHeight(bool sale) const
{
	return attributesHeight + (sale ? saleHeight : 0);
}



int ShipInfoDisplay::OutfitsHeight() const
{
	return outfitsHeight;
}



void ShipInfoDisplay::DrawAttributes(const Point &topLeft) const
{
	DrawAttributes(topLeft, false);
}



// Draw each of the panels.
void ShipInfoDisplay::DrawAttributes(const Point &topLeft, bool sale) const
{
	// Header.
	Point point = Draw(topLeft, attributeHeaderLabels, attributeHeaderValues);

	// Sale info.
	if(sale)
	{
		point = Draw(point, saleLabels, saleValues);

		const Color &color = *GameData::Colors().Get("medium");
		FillShader::Fill(point + Point(.5 * WIDTH, 5.), Point(WIDTH - 20., 1.), color);
	}
	else
		point -= Point(0, 10.);

	// Body.
	point = Draw(point, attributeLabels, attributeValues);

	// Get standard colors to draw with.
	const Color &labelColor = *GameData::Colors().Get("medium");
	const Color &valueColor = *GameData::Colors().Get("bright");

	Table table;
	table.AddColumn(10, {WIDTH - 10, Alignment::LEFT});
	table.AddColumn(WIDTH - 90, {WIDTH - 80, Alignment::RIGHT});
	table.AddColumn(WIDTH - 10, {WIDTH - 20, Alignment::RIGHT});
	table.SetHighlight(0, WIDTH);
	table.DrawAt(point);
	table.DrawGap(10.);

	table.Advance();
	table.Draw("energy", labelColor);
	table.Draw("heat", labelColor);

	for(unsigned i = 0; i < tableLabels.size(); ++i)
	{
		CheckHover(table, "table: " + tableLabels[i]);
		table.Draw(tableLabels[i], labelColor);
		table.Draw(energyTable[i], valueColor);
		table.Draw(heatTable[i], valueColor);
	}
}



void ShipInfoDisplay::DrawOutfits(const Point &topLeft) const
{
	Draw(topLeft, outfitLabels, outfitValues);
}



void ShipInfoDisplay::UpdateAttributes(const Ship &ship, const PlayerInfo &player, bool hasFleetCapacity,
	bool descriptionCollapsed, bool scrollingPanel, bool isSale)
{
	bool isGeneric = ship.GivenName().empty() || ship.GetPlanet();

	attributeHeaderLabels.clear();
	attributeHeaderValues.clear();

	attributeHeaderLabels.emplace_back("model:");
	attributeHeaderValues.emplace_back(ship.DisplayModelName());

	attributesHeight = 20;

	// Only show the ship category on scrolling panels with no risk of overflow.
	if(scrollingPanel)
	{
		attributeHeaderLabels.emplace_back("category:");
		const string &category = ship.BaseAttributes().Category();
		attributeHeaderValues.emplace_back(category.empty() ? "???" : category);
		attributesHeight += 20;
	}

	attributeLabels.clear();
	attributeValues.clear();
	attributesHeight += 20;

	const Outfit &attributes = ship.Attributes();

	if(!ship.IsYours())
		for(const string &license : attributes.Licenses())
		{
			if(player.HasLicense(license))
				continue;

			const auto &licenseOutfit = GameData::Outfits().Find(license + " License");
			if(descriptionCollapsed || (licenseOutfit && licenseOutfit->Cost()))
			{
				attributeLabels.emplace_back("license:");
				attributeValues.emplace_back(license);
				attributesHeight += 20;
			}
		}

	int64_t fullCost = ship.Cost();
	const Depreciation &depreciation = ship.IsYours() ? player.FleetDepreciation() : player.StockDepreciation();
	int64_t depreciated = depreciation.Value(ship, player.GetDate().DaysSinceEpoch());
	if(depreciated == fullCost)
		attributeLabels.emplace_back("cost:");
	else
	{
		ostringstream out;
		out << "cost (" << (100 * depreciated) / fullCost << "%):";
		attributeLabels.emplace_back(out.str());
	}
	attributeValues.emplace_back(Format::AbbreviatedNumber(depreciated));
	attributesHeight += 20;

	if(hasFleetCapacity)
	{
		attributeLabels.emplace_back("fleet cost:");
		attributeValues.emplace_back(Format::Number(ship.FleetCost()));
		attributesHeight += 20;
	}
	// Only show the rewiring cost on scrolling panels with no risk of overflow.
	bool locked = ship.IsLocked();
	if(scrollingPanel && locked)
	{
		attributeLabels.push_back("rewiring cost:");
		if(ship.CannotUnlock())
			attributeValues.push_back("cannot be rewired");
		else
			attributeValues.push_back(Format::AbbreviatedNumber(ship.RewiringCost()));
		attributesHeight += 20;
	}

	attributeLabels.emplace_back();
	attributeValues.emplace_back();
	attributesHeight += 10;

	// Shields
	double shieldRegen = attributes.Get("shield generation")
		* (1. + attributes.Get("shield generation multiplier"));
	double delayedShieldRegen = attributes.Get("delayed shield generation")
		* (1. + attributes.Get("shield generation multiplier"));
	bool hasShieldRegen = shieldRegen > 0. && !locked;
	bool hasDelayedShieldRegen = delayedShieldRegen > 0. && !locked;
	if(hasShieldRegen)
	{
		attributeLabels.emplace_back("shields (charge):");
		if(hasDelayedShieldRegen)
		{
			attributeValues.emplace_back(Format::Number(ship.MaxShields())
				+ " (" + Format::Number(60. * shieldRegen) + "-"
				+ Format::Number(60. * (delayedShieldRegen + shieldRegen)) + "/s)");
		}
		else
		{
			attributeValues.emplace_back(Format::Number(ship.MaxShields())
				+ " (" + Format::Number(60. * shieldRegen) + "/s)");
		}
	}
	else if(hasDelayedShieldRegen)
	{
		attributeLabels.emplace_back("shields (delayed charge):");
		attributeValues.emplace_back(Format::Number(ship.MaxShields())
			+ " (" + Format::Number(60. * delayedShieldRegen) + "/s)");
	}
	else
	{
		attributeLabels.emplace_back("shields:");
		attributeValues.emplace_back(Format::Number(ship.MaxShields()));
	}

	// Hull
	attributesHeight += 20;
	double hullRepair = attributes.Get("hull repair rate")
		* (1. + attributes.Get("hull repair multiplier"));
	double delayedHullRepair = attributes.Get("delayed hull repair rate")
		* (1. + attributes.Get("hull repair multiplier"));
	bool hasHullRepair = hullRepair > 0. && !locked;
	bool hasDelayedHullRepair = delayedHullRepair > 0. && !locked;
	if(hasHullRepair)
	{
		attributeLabels.emplace_back("hull (repair):");
		if(hasDelayedHullRepair)
		{
			attributeValues.emplace_back(Format::Number(ship.MaxHull())
				+ " (" + Format::Number(60. * hullRepair) + "-"
				+ Format::Number(60. * (hullRepair + delayedHullRepair)) + "/s)");
		}
		else
		{
			attributeValues.emplace_back(Format::Number(ship.MaxHull())
				+ " (" + Format::Number(60. * hullRepair) + "/s)");
		}
	}
	else if(hasDelayedHullRepair)
	{
		attributeLabels.emplace_back("hull (delayed repair):");
		attributeValues.emplace_back(Format::Number(ship.MaxHull())
			+ " (" + Format::Number(60. * delayedHullRepair) + "/s)");
	}
	else
	{
		attributeLabels.emplace_back("hull:");
		attributeValues.emplace_back(Format::Number(ship.MaxHull()));
	}
	attributesHeight += 20;
	if(scrollingPanel)
	{
		attributeLabels.emplace_back("disabled at:");
		attributeValues.emplace_back(Format::Number(ship.MinHull()));
		attributesHeight += 20;
	}
	double emptyMass = attributes.Mass();
	double currentMass = ship.Mass();
	attributeLabels.emplace_back(isGeneric ? "mass with no cargo:" : "mass:");
	attributeValues.emplace_back(Format::Number(isGeneric ? emptyMass : currentMass) + " tons");
	attributesHeight += 20;
	attributeLabels.emplace_back(isGeneric ? "cargo space:" : "cargo:");
	if(isGeneric)
		attributeValues.emplace_back(Format::Number(attributes.Get("cargo space")) + " tons");
	else
		attributeValues.emplace_back(Format::Number(ship.Cargo().Used())
			+ " / " + Format::Number(attributes.Get("cargo space")) + " tons");
	attributesHeight += 20;
	attributeLabels.emplace_back("required crew / bunks:");
	attributeValues.emplace_back(Format::Number(ship.RequiredCrew())
		+ " / " + Format::Number(attributes.Get("bunks")));
	attributesHeight += 20;
	attributeLabels.emplace_back(isGeneric ? "fuel capacity:" : "fuel:");
	double fuelCapacity = ship.MaxFuel();
	if(isGeneric)
		attributeValues.emplace_back(Format::Number(fuelCapacity));
	else
		attributeValues.emplace_back(Format::Number(ship.FuelLevel()) + " / " + Format::Number(fuelCapacity));
	attributesHeight += 20;

	double fullMass = emptyMass + attributes.Get("cargo space");
	isGeneric &= (fullMass != emptyMass);
	bool inertialess = ship.InertialessMovement();
	double thrust = inertialess ? attributes.Get("inertialess thrust") : attributes.Get("thrust");
	double afterburnerThrust = attributes.Get("afterburner thrust");
	double mainThrust = thrust ? thrust : afterburnerThrust;
	double allThrust = thrust + afterburnerThrust;
	double reverseThrust = inertialess ? (attributes.Get("inertialess braking")
		? attributes.Get("inertialess braking") : thrust) : attributes.Get("reverse thrust");
	double drag = ship.Drag();
	attributeLabels.emplace_back();
	attributeValues.emplace_back();
	attributesHeight += 10;
	attributeLabels.emplace_back(isGeneric ? "movement (full - no cargo):" : "movement:");
	attributeValues.emplace_back();
	attributesHeight += 20;
	attributeLabels.emplace_back("max speed:");
	attributeValues.emplace_back(Format::Number(60. * mainThrust / drag));
	attributesHeight += 20;
	if(scrollingPanel)
	{
		if(thrust && afterburnerThrust)
		{
			attributeLabels.emplace_back("    w/ afterburner:");
			attributeValues.emplace_back(Format::Number(60. * allThrust / drag));
			attributesHeight += 20;
		}
		if(reverseThrust && !inertialess)
		{
			attributeLabels.emplace_back("    reversed:");
			attributeValues.emplace_back(Format::Number(60. * reverseThrust / drag));
			attributesHeight += 20;
		}
	}

	// Movement stats are influenced by inertia reduction.
	double reduction = 1. + attributes.Get("inertia reduction");
	emptyMass /= reduction;
	currentMass /= reduction;
	fullMass /= reduction;
	double accelMult = 1. + attributes.Get("acceleration multiplier");

	auto MassInfluencedMovementDisplay = [&](double value) -> void {
		if(!isGeneric)
			attributeValues.emplace_back(Format::Number(value / currentMass));
		else
			attributeValues.emplace_back(Format::Number(value / fullMass) + " - " + Format::Number(value / emptyMass));
		attributesHeight += 20;
	};
	auto AccelerationDisplay = [&](double thrustUsed) -> void {
		MassInfluencedMovementDisplay(3600. * thrustUsed * accelMult);
	};

	attributeLabels.emplace_back("acceleration:");
	AccelerationDisplay(mainThrust);
	if(scrollingPanel)
	{
		if(thrust && afterburnerThrust)
		{
			attributeLabels.emplace_back("    w/ afterburner:");
			AccelerationDisplay(allThrust);
		}
		if(reverseThrust)
		{
			attributeLabels.emplace_back("    reversed:");
			AccelerationDisplay(reverseThrust);
		}
	}

	attributeLabels.emplace_back("turning:");
	double baseTurn = 60. * attributes.Get("turn") * (1. + attributes.Get("turn multiplier"));
	MassInfluencedMovementDisplay(baseTurn);

	// Find out how much of each displayed capacity the chassis has, like outfit, engine, and weapon space.
	const CapacityList &capacities = GameData::GetCapacities();
	map<string, pair<double, double>> chassisCapacities;
	for(const CapacityList::Capacity &capacity : capacities)
	{
		bool required = capacity.Required();
		if(!required && !scrollingPanel)
			continue;
		double remaining = attributes.Get(capacity.Attribute());
		double total = remaining;
		for(const auto &[outfit, count] : ship.Outfits())
			total -= min(0., count * outfit->Get(capacity.Attribute()));
		if(!required && !total)
			continue;
		chassisCapacities[capacity.Name()] = make_pair(remaining, total);
	}

	attributeLabels.emplace_back();
	attributeValues.emplace_back();
	attributesHeight += 10;
	for(const CapacityList::Capacity &capacity : capacities)
	{
		auto it = chassisCapacities.find(capacity.Name());
		if(it == chassisCapacities.end())
			continue;
		attributeLabels.emplace_back(it->first);
		attributeValues.emplace_back(Format::Number(it->second.first) + " / " + Format::Number(it->second.second));
		attributesHeight += 20;
	}

	// Print the number of bays for each bay-type we have
	for(const auto &category : GameData::GetCategory(CategoryType::BAY))
	{
		const string &bayType = category.Name();
		int totalBays = ship.BaysTotal(bayType);
		if(totalBays)
		{
			// make sure the label is printed in lower case
			string bayLabel = bayType;
			ranges::transform(bayLabel, bayLabel.begin(), ::tolower);

			attributeLabels.emplace_back(bayLabel + " bays:");
			attributeValues.emplace_back(to_string(totalBays));
			attributesHeight += 20;
		}
	}

	tableLabels.clear();
	energyTable.clear();
	heatTable.clear();
	// Skip a spacer and the table header.
	attributesHeight += 30;

	const double idleEnergyPerFrame = attributes.Get("energy generation")
		+ attributes.Get("solar collection")
		+ attributes.Get("fuel energy")
		- attributes.Get("energy consumption")
		- attributes.Get("cooling energy");
	const double idleHeatPerFrame = attributes.Get("heat generation")
		+ attributes.Get("solar heat")
		+ attributes.Get("fuel heat")
		- ship.CoolingEfficiency() * (attributes.Get("cooling") + attributes.Get("active cooling"));
	tableLabels.emplace_back("idle:");
	energyTable.emplace_back(Format::Number(60. * idleEnergyPerFrame));
	heatTable.emplace_back(Format::Number(60. * idleHeatPerFrame));

	// Add energy and heat while moving to the table.
	attributesHeight += 20;
	double movingEnergyPerFrame = attributes.Get("turning energy");
	double movingHeatPerFrame = attributes.Get("turning heat");
	if(mainThrust && reverseThrust)
	{
		if(inertialess)
		{
			movingEnergyPerFrame += attributes.Get("inertialess flight energy") + attributes.Get("afterburner energy");
			movingHeatPerFrame += attributes.Get("inertialess flight heat") + attributes.Get("afterburner heat");
		}
		else
		{
			movingEnergyPerFrame += max(attributes.Get("thrusting energy") + attributes.Get("afterburner energy"),
				attributes.Get("reverse thrusting energy"));
			movingHeatPerFrame += max(attributes.Get("thrusting heat") + attributes.Get("afterburner heat"),
				attributes.Get("reverse thrusting heat"));
		}
	}
	else if(mainThrust)
	{
		if(inertialess)
		{
			movingEnergyPerFrame += attributes.Get("inertialess flight energy") + attributes.Get("afterburner energy");
			movingHeatPerFrame += attributes.Get("inertialess flight heat") + attributes.Get("afterburner heat");
		}
		else
		{
			movingEnergyPerFrame += attributes.Get("thrusting energy") + attributes.Get("afterburner energy");
			movingHeatPerFrame += attributes.Get("thrusting heat") + attributes.Get("afterburner heat");
		}
	}
	else if(reverseThrust)
	{
		movingEnergyPerFrame += attributes.Get("reverse thrusting energy");
		movingHeatPerFrame += attributes.Get("reverse thrusting heat");
	}
	// If this is a scrolling panel, break up movement into each individual movement capability.
	if(scrollingPanel)
	{
		tableLabels.emplace_back("thrusting:");
		if(inertialess)
		{
			energyTable.emplace_back(Format::Number(-60. * attributes.Get("inertialess flight energy")));
			heatTable.emplace_back(Format::Number(60. * attributes.Get("inertialess flight heat")));
		}
		else
		{
			energyTable.emplace_back(Format::Number(-60. * attributes.Get("thrusting energy")));
			heatTable.emplace_back(Format::Number(60. * attributes.Get("thrusting heat")));
		}
		if(reverseThrust && !inertialess)
		{
			attributesHeight += 20;
			tableLabels.emplace_back("reversing:");
			energyTable.emplace_back(Format::Number(-60. * attributes.Get("reverse thrusting energy")));
			heatTable.emplace_back(Format::Number(60. * attributes.Get("reverse thrusting heat")));
		}
		if(afterburnerThrust)
		{
			attributesHeight += 20;
			tableLabels.emplace_back("afterburner:");
			energyTable.emplace_back(Format::Number(-60. * attributes.Get("afterburner energy")));
			heatTable.emplace_back(Format::Number(60. * attributes.Get("afterburner heat")));
		}
		attributesHeight += 20;
		tableLabels.emplace_back("turning:");
		energyTable.emplace_back(Format::Number(-60. * attributes.Get("turning energy")));
		heatTable.emplace_back(Format::Number(60. * attributes.Get("turning heat")));
	}
	else
	{
		// Otherwise, just display a singular worst-case value.
		tableLabels.emplace_back("moving:");
		energyTable.emplace_back(Format::Number(-60. * movingEnergyPerFrame));
		heatTable.emplace_back(Format::Number(60. * movingHeatPerFrame));
	}

	// Add energy and heat while firing to the table.
	attributesHeight += 20;
	double firingEnergy = 0.;
	double firingHeat = 0.;
	for(const auto &[outfit, count] : ship.Outfits())
	{
		const Weapon *weapon = outfit->GetWeapon().get();
		if(weapon && weapon->Reload())
		{
			firingEnergy += count * weapon->FiringEnergy() / weapon->Reload();
			firingHeat += count * weapon->FiringHeat() / weapon->Reload();
		}
	}
	tableLabels.emplace_back("firing:");
	energyTable.emplace_back(Format::Number(-60. * firingEnergy));
	heatTable.emplace_back(Format::Number(60. * firingHeat));

	// Add energy and heat when doing shield and hull repair to the table.
	attributesHeight += 20;
	double shieldEnergy = (hasShieldRegen) ? (attributes.Get("shield energy")
		+ attributes.Get("delayed shield energy"))
		* (1. + attributes.Get("shield energy multiplier")) : 0.;
	double hullEnergy = (hasHullRepair) ? (attributes.Get("hull energy")
		+ attributes.Get("delayed hull energy"))
		* (1. + attributes.Get("hull energy multiplier")) : 0.;
	tableLabels.emplace_back((shieldEnergy && hullEnergy) ? "shields / hull:" :
		hullEnergy ? "repairing hull:" : "charging shields:");
	energyTable.emplace_back(Format::Number(-60. * (shieldEnergy + hullEnergy)));
	double shieldHeat = (hasShieldRegen) ? (attributes.Get("shield heat")
		+ attributes.Get("delayed shield heat"))
		* (1. + attributes.Get("shield heat multiplier")) : 0.;
	double hullHeat = (hasHullRepair) ? (attributes.Get("hull heat")
		+ attributes.Get("delayed hull heat"))
		* (1. + attributes.Get("hull heat multiplier")) : 0.;
	heatTable.emplace_back(Format::Number(60. * (shieldHeat + hullHeat)));

	if(scrollingPanel)
	{
		// Add up the maximum possible changes and add the total to the table.
		attributesHeight += 20;
		const double overallEnergy = idleEnergyPerFrame
			- movingEnergyPerFrame
			- firingEnergy
			- shieldEnergy
			- hullEnergy;
		const double overallHeat = idleHeatPerFrame
			+ movingHeatPerFrame
			+ firingHeat
			+ shieldHeat
			+ hullHeat;
		tableLabels.emplace_back("net change:");
		energyTable.emplace_back(Format::Number(60. * overallEnergy));
		heatTable.emplace_back(Format::Number(60. * overallHeat));
	}

	// Add maximum values of energy and heat to the table.
	attributesHeight += 20;
	const double maxEnergy = attributes.Get("energy capacity");
	const double maxHeat = 60. * ship.HeatDissipation() * ship.MaxHeat();
	tableLabels.emplace_back("capacity:");
	energyTable.emplace_back(Format::Number(maxEnergy));
	heatTable.emplace_back(Format::Number(maxHeat));

	if(scrollingPanel && !maxEnergy)
	{
		attributesHeight += 20;
		tableLabels.emplace_back("surge:");
		energyTable.emplace_back(Format::Number(max(0., idleEnergyPerFrame)));
		heatTable.emplace_back("N/A");
	}
	// Pad by 10 pixels on the top and bottom.
	attributesHeight += 30;
}



void ShipInfoDisplay::UpdateOutfits(const Ship &ship, const PlayerInfo &player, const Depreciation &depreciation)
{
	outfitLabels.clear();
	outfitValues.clear();
	outfitsHeight = 20;

	map<string, map<string, int>> listing;
	for(const auto &[outfit, count] : ship.Outfits())
		if(outfit->IsDefined() && !outfit->Category().empty() && !outfit->DisplayName().empty())
			listing[outfit->Category()][outfit->DisplayName()] += count;

	// Display outfit categories in the same order that they're listed in the outfitter.
	bool isFirst = true;
	for(const auto &category : GameData::GetCategory(CategoryType::OUTFIT))
	{
		const string &name = category.Name();
		auto it = listing.find(name);
		if(it == listing.end())
			continue;

		// Pad by 10 pixels before each category.
		if(!isFirst)
		{
			outfitLabels.emplace_back();
			outfitValues.emplace_back();
			outfitsHeight += 10;
		}
		isFirst = false;

		outfitLabels.emplace_back(name + ':');
		outfitValues.emplace_back();
		outfitsHeight += 20;

		for(const auto &[outfit, count] : it->second)
		{
			outfitLabels.emplace_back(outfit);
			outfitValues.emplace_back(to_string(count));
			outfitsHeight += 20;
		}
	}

	int64_t totalCost = depreciation.Value(ship, player.GetDate().DaysSinceEpoch());
	int64_t fullChassis = ship.ChassisCost();
	int64_t chassisCost = depreciation.Value(GameData::Ships().Get(ship.TrueModelName()),
		player.GetDate().DaysSinceEpoch(), 1, ship.IsLocked());
	saleLabels.clear();
	saleValues.clear();
	saleHeight = 20;

	saleLabels.emplace_back("This ship will sell for:");
	saleValues.emplace_back();
	saleHeight += 20;
	if(chassisCost == fullChassis)
		saleLabels.emplace_back("empty hull:");
	else
	{
		ostringstream out;
		out << "empty hull (" << (100 * chassisCost) / fullChassis << "%):";
		saleLabels.emplace_back(out.str());
	}
	saleValues.emplace_back(Format::AbbreviatedNumber(chassisCost));
	saleHeight += 20;
	saleLabels.emplace_back("  + outfits:");
	saleValues.emplace_back(Format::AbbreviatedNumber(totalCost - chassisCost));
	saleHeight += 20;
}
