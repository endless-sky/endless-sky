/* Ship.cpp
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

#include "Ship.h"

#include "audio/Audio.h"
#include "CategoryList.h"
#include "CategoryType.h"
#include "DamageDealt.h"
#include "DataNode.h"
#include "DataWriter.h"
#include "shader/DrawList.h"
#include "Effect.h"
#include "Flotsam.h"
#include "text/Format.h"
#include "FormationPattern.h"
#include "GameData.h"
#include "Gamerules.h"
#include "Government.h"
#include "JumpType.h"
#include "Logger.h"
#include "image/Mask.h"
#include "Messages.h"
#include "Phrase.h"
#include "pi.h"
#include "Planet.h"
#include "PlayerInfo.h"
#include "Preferences.h"
#include "Projectile.h"
#include "Random.h"
#include "ship/ResourceLevels.h"
#include "ShipEvent.h"
#include "audio/Sound.h"
#include "image/Sprite.h"
#include "image/SpriteSet.h"
#include "StellarObject.h"
#include "Swizzle.h"
#include "System.h"
#include "Visual.h"
#include "Weapon.h"
#include "Wormhole.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <limits>
#include <ranges>
#include <sstream>

using namespace std;

namespace {
	const string FIGHTER_REPAIR = "Repair fighters in";
	const vector<string> BAY_SIDE = {"inside", "over", "under"};
	const vector<string> BAY_FACING = {"forward", "left", "right", "back"};
	const vector<Angle> BAY_ANGLE = {Angle(0.), Angle(-90.), Angle(90.), Angle(180.)};

	const vector<string> ENGINE_SIDE = {"under", "over"};
	const vector<string> STEERING_FACING = {"none", "left", "right"};

	// Scanning takes up to 10 seconds (SCAN_TIME / MIN_SCAN_STEPS)
	// dependent on the range from the ship (among other factors).
	// The scan speed uses a gaussian drop-off with the reported scan radius as the standard deviation.
	constexpr double SCAN_TIME = 600.;
	// Always gain at least 1 step of scan progress for every frame spent scanning while in range.
	// This ensures every scan completes within 600 frames (10 seconds) of being in range.
	constexpr double MIN_SCAN_STEPS = 1.;
	// Exponential dropoff of scan rate starts at scan rate of SCAN_TIME/LINEAR_RATE
	// with an exponent of SCAN_DROPOFF_EXPONENT.
	constexpr double LINEAR_RATE = 5.;
	constexpr double SCAN_DROPOFF_EXPONENT = 5.;

	// In Ship::Scan, ships smaller than this are treated as being this size.
	constexpr double SCAN_MIN_CARGO_SPACE = 40.;
	constexpr double SCAN_MIN_OUTFIT_SPACE = 200.;

	// Formula for calculating scan speed tuning factors:
	// factor = pow(framesToFullScan / (SCAN_TIME * sqrt(scanEfficiency)), -1.5) / referenceSize

	// Cargo scanner (5) takes 10 seconds (600/600=1.0) to scan a Bulk freighter (600 space) at 0 range.
	const double SCAN_CARGO_FACTOR = pow(1.0 / sqrt(5.), -1.5) / 600.;

	// Outfit scanner (15) takes 10 seconds (600/600=1.0) to scan a Bactrian (740 space) at 0 range.
	const double SCAN_OUTFIT_FACTOR = pow(1.0 / sqrt(15.), -1.5) / 740.;

	// Total number of frames the damaged overlay is show, if any.
	constexpr int TOTAL_DAMAGE_FRAMES = 40;

	constexpr uint8_t MAX_THRUST_HELD_FRAMES = 12;

	// Helper function to transfer energy to a given stat if it is less than the
	// given maximum value.
	void Transfer(double &stat, double &available, double maximum)
	{
		double transfer = max(0., min(available, maximum - stat));
		stat += transfer;
		available -= transfer;
	}

	// Get an overview of how many weapon-outfits are equipped.
	map<const Outfit *, int> GetEquipped(const vector<Hardpoint> &weapons)
	{
		map<const Outfit *, int> equipped;
		for(const Hardpoint &hardpoint : weapons)
			if(hardpoint.GetOutfit())
				++equipped[hardpoint.GetOutfit()];
		return equipped;
	}

	void LogWarning(const string &trueModelName, const string &name, string &&warning)
	{
		string shipID = trueModelName + (name.empty() ? ": " : " \"" + name + "\": ");
		Logger::Log(shipID + std::move(warning), Logger::Level::WARNING);
	}

	// Transfer as many of the given outfits from the source ship to the target
	// ship as the source ship can remove and the target ship can handle. Returns the
	// items and amounts that were actually transferred (so e.g. callers can determine
	// how much material was transferred, if any).
	map<const Outfit *, int> TransferAmmo(const map<const Outfit *, int> &stockpile, Ship &from, Ship &to)
	{
		auto transferred = map<const Outfit *, int>{};
		for(const auto &[outfit, count] : stockpile)
		{
			assert(count > 0 && "stockpile count must be positive");
			int unloadable = abs(from.Attributes().CanAdd(*outfit, -count));
			int loadable = to.Attributes().CanAdd(*outfit, unloadable);
			if(loadable > 0)
			{
				from.AddOutfit(outfit, -loadable);
				to.AddOutfit(outfit, loadable);
				transferred[outfit] = loadable;
			}
		}
		return transferred;
	}

	// Ships which are scrambled have a chance for their weapons to jam,
	// delaying their firing for another reload cycle.
	// The scale is such that a weapon with a scrambling damage of 6 and a reload
	// of 60 (i.e. the ion cannon) will approximately have an 9.5% of jamming its
	// target, while seven of those same weapons will have a 50% chance of jamming.
	// Very small amounts of scrambling are ignored, to prevent weapons from jamming
	// well after combat has ended.
	double CalculateJamChance(double scrambling)
	{
		return scrambling > .1 ? 1. - pow(2., -1. * (scrambling / 70.)) : 0.;
	}

	Point FlareCurve(double x)
	{
		double x2 = x * x;
		double x3 = x2 * x;
		return Point(x2, x3);
	}

	Point ScaledFlareCurve(const Ship &ship, Ship::ThrustKind kind)
	{
		// When a ship lands, its thrusters should scale with it.
		// If a ship is inertialess, then its forward thrusting flares scale with the throttle.
		if(kind == Ship::ThrustKind::FORWARD && ship.InertialessMovement())
		{
			double scale = ship.InertialessThrottle();
			scale = sqrt(-scale * (scale - 2));
			return Point(scale, scale) * ship.Zoom();
		}
		return FlareCurve(ship.ThrustHeldFraction(kind)) * ship.Zoom();
	}

	void DrawFlareSprites(const Ship &ship, DrawList &draw, const vector<Ship::EnginePoint> &enginePoints,
		const vector<pair<Drawable, int>> &flareSprites, uint8_t side, bool reverse)
	{
		if(enginePoints.empty())
			return;
		Point thrustScale = ScaledFlareCurve(ship, reverse ? Ship::ThrustKind::REVERSE : Ship::ThrustKind::FORWARD);
		Point leftTurnScale = ScaledFlareCurve(ship, Ship::ThrustKind::LEFT);
		Point rightTurnScale = ScaledFlareCurve(ship, Ship::ThrustKind::RIGHT);

		double gimbalDirection = (ship.Commands().Has(Command::FORWARD) || ship.Commands().Has(Command::BACK))
			* -ship.Commands().Turn();

		for(const Ship::EnginePoint &point : enginePoints)
		{
			Angle gimbal = Angle(gimbalDirection * point.gimbal.Degrees());
			Angle flareAngle = ship.Facing() + point.facing + gimbal;
			Point pos = ship.Facing().Rotate(point) * ship.Zoom() + ship.Position();
			auto DrawFlares = [&](const pair<Drawable, int> &it, const Point &scale)
			{
				// If multiple engines with the same flare are installed, draw up to
				// three copies of the flare sprite.
				for(int i = 0; i < it.second && i < 3; ++i)
				{
					Body sprite(it.first, pos, ship.Velocity(), flareAngle, point.zoom, scale);
					draw.Add(sprite, ship.Cloaking());
				}
			};
			for(const auto &it : flareSprites)
				if(point.side == side)
				{
					if(point.steering == Ship::EnginePoint::NONE)
						DrawFlares(it, thrustScale);
					else if(point.steering == Ship::EnginePoint::LEFT && leftTurnScale)
						DrawFlares(it, leftTurnScale);
					else if(point.steering == Ship::EnginePoint::RIGHT && rightTurnScale)
						DrawFlares(it, rightTurnScale);
				}
		}
	}
}



Ship::LiveSpark::LiveSpark(const DataNode &node)
{
	effect = GameData::Effects().Get(node.Token(1));
	if(node.Size() >= 3)
		amount = node.Value(2);

	for(const DataNode &child : node)
	{
		const string &key = child.Token(0);
		bool hasValue = child.Size() >= 2;

		if(key == "period" && hasValue)
		{
			period = max(1., child.Value(1));
			if(child.Size() >= 3)
				random = max(0., child.Value(2));
		}
		else if(key == "start delay" && hasValue)
			delay = max<int>(0, child.Value(1));
		else if(key == "over")
			side = PlacementSide::OVER;
		else if(key == "under")
			side = PlacementSide::UNDER;
		else if(key == "always on")
			activity |= PlacementActivity::ALWAYS_ON;
		else if(key == "active")
			activity |= PlacementActivity::WHEN_ACTIVE;
		else if(key == "disabled")
			activity |= PlacementActivity::WHEN_DISABLED;
		else if(key == "exploding")
			activity |= PlacementActivity::WHEN_EXPLODING;
		else
			child.PrintTrace("Skipping unrecognized attribute:");
	}
	if(!activity)
		activity |= PlacementActivity::WHEN_ACTIVE;
}



void Ship::LiveSpark::Save(DataWriter &out) const
{
	out.Write("live spark", effect->TrueName(), amount);
	out.BeginChild();
	{
		if(random)
			out.Write("period", period, random);
		else
			out.Write("period", period);
		if(delay)
			out.Write("start delay", delay);
		if(side == PlacementSide::OVER)
			out.Write("over");
		else if(side == PlacementSide::UNDER)
			out.Write("under");
		if(activity == PlacementActivity::ALWAYS_ON)
			out.Write("always on");
		else
		{
			if(activity & PlacementActivity::WHEN_ACTIVE)
				out.Write("active");
			if(activity & PlacementActivity::WHEN_DISABLED)
				out.Write("disabled");
			if(activity & PlacementActivity::WHEN_EXPLODING)
				out.Write("exploding");
		}
	}
	out.EndChild();
}



Ship::LiveEffect::LiveEffect(const DataNode &node)
{
	effect = GameData::Effects().Get(node.Token(1));
	if(node.Size() >= 3)
		amount = node.Value(2);

	for(const DataNode &child : node)
	{
		const string &key = child.Token(0);
		bool hasValue = child.Size() >= 2;

		if(key == "period" && hasValue)
		{
			period = max(1., child.Value(1));
			if(child.Size() >= 3)
				random = max(0., child.Value(2));
		}
		else if(key == "start delay" && hasValue)
			delay = max<int>(0, child.Value(1));
		else if(key == "position" && child.Size() >= 3)
			position = Point(child.Value(1), child.Value(2));
		else if(key == "angle" && hasValue)
			angle = Angle(child.Value(1));
		else if(key == "over")
			side = PlacementSide::OVER;
		else if(key == "under")
			side = PlacementSide::UNDER;
		else if(key == "always on")
			activity |= PlacementActivity::ALWAYS_ON;
		else if(key == "active")
			activity |= PlacementActivity::WHEN_ACTIVE;
		else if(key == "disabled")
			activity |= PlacementActivity::WHEN_DISABLED;
		else if(key == "exploding")
			activity |= PlacementActivity::WHEN_EXPLODING;
		else
			child.PrintTrace("Skipping unrecognized attribute:");
	}
	if(!activity)
		activity |= PlacementActivity::WHEN_ACTIVE;
}



void Ship::LiveEffect::Save(DataWriter &out) const
{
	out.Write("live effect", effect->TrueName());
	out.BeginChild();
	{
		if(random)
			out.Write("period", period, random);
		else
			out.Write("period", period);
		if(delay)
			out.Write("start delay", delay);
		if(angle.Degrees())
			out.Write("angle", angle.Degrees());
		if(position)
			out.Write("position", position.X(), position.Y());
		if(side == PlacementSide::OVER)
			out.Write("over");
		else if(side == PlacementSide::UNDER)
			out.Write("under");
		if(activity == PlacementActivity::ALWAYS_ON)
			out.Write("always on");
		else
		{
			if(activity & PlacementActivity::WHEN_ACTIVE)
				out.Write("active");
			if(activity & PlacementActivity::WHEN_DISABLED)
				out.Write("disabled");
			if(activity & PlacementActivity::WHEN_EXPLODING)
				out.Write("exploding");
		}
	}
	out.EndChild();
}



void Ship::RepairOutfit::UpdateDelay(bool isLong)
{
	// If an outfit has a hit delay but no long delay defined, then the
	// hit delay is used even if a long delay was requested.
	currentDelay = max(currentDelay, isLong && longDelay ? longDelay : hitDelay);
}



Ship::Decor::Decor(const DataNode &node)
{
	if(node.Size() >= 3)
		position = Point(node.Value(1), node.Value(2));
	for(const DataNode &child : node)
	{
		const string &key = child.Token(0);
		bool hasValue = child.Size() >= 2;

		if(key == "sprite" && hasValue)
			sprite.LoadSprite(child);
		else if(key == "position" && child.Size() >= 3)
			position = Point(child.Value(1), child.Value(2));
		else if(key == "over")
			side = PlacementSide::OVER;
		else if(key == "under")
			side = PlacementSide::UNDER;
		else if(key == "always on")
			activity |= PlacementActivity::ALWAYS_ON;
		else if(key == "active")
			activity |= PlacementActivity::WHEN_ACTIVE;
		else if(key == "disabled")
			activity |= PlacementActivity::WHEN_DISABLED;
		else if(key == "exploding")
			activity |= PlacementActivity::WHEN_EXPLODING;
		else if(key == "synced")
			synced = true;
		else if(key == "static")
		{
			behavior = DecorBehavior::STATIC;
			if(hasValue)
				angle = Angle(child.Value(1));
		}
		else if(key == "rotating" && hasValue)
		{
			behavior = DecorBehavior::ROTATING;
			rotationSpeed = child.Value(1);
		}
		else if(key == "moving" && hasValue)
		{
			behavior = DecorBehavior::MOVING;
			rotationSpeed = max(0., child.Value(1));
		}
		else if(key == "targeting" && hasValue)
		{
			behavior = DecorBehavior::TARGETING;
			rotationSpeed = max(0., child.Value(1));
		}
		else if(key == "start delay" && hasValue)
			delay = max<int>(0, child.Value(1));
		else
			child.PrintTrace("Skipping unrecognized attribute:");
	}
	if(!activity)
		activity |= PlacementActivity::WHEN_ACTIVE;
}



void Ship::Decor::Save(DataWriter &out) const
{
	out.Write("static decor", position.X(), position.Y());
	out.BeginChild();
	{
		if(sprite.HasSprite())
			sprite.SaveSprite(out);
		if(side == PlacementSide::OVER)
			out.Write("over");
		else if(side == PlacementSide::UNDER)
			out.Write("under");
		if(activity == PlacementActivity::ALWAYS_ON)
			out.Write("always on");
		else
		{
			if(activity & PlacementActivity::WHEN_ACTIVE)
				out.Write("active");
			if(activity & PlacementActivity::WHEN_DISABLED)
				out.Write("disabled");
			if(activity & PlacementActivity::WHEN_EXPLODING)
				out.Write("exploding");
		}
		if(synced)
			out.Write("synced");
		if(behavior == DecorBehavior::STATIC)
		{
			if(angle.Degrees())
				out.Write("static", angle.Degrees());
			else
				out.Write("static");
		}
		else if(behavior == DecorBehavior::ROTATING)
			out.Write("rotating", rotationSpeed);
		else if(behavior == DecorBehavior::MOVING)
			out.Write("moving", rotationSpeed);
		else if(behavior == DecorBehavior::TARGETING)
			out.Write("targeting", rotationSpeed);
		if(delay)
			out.Write("start delay", delay);
	}
	out.EndChild();
}



// Construct and Load() at the same time.
Ship::Ship(const DataNode &node, const ConditionsStore *playerConditions)
{
	Load(node, playerConditions);
}



void Ship::Load(const DataNode &node, const ConditionsStore *playerConditions)
{
	bool rootAdd = node.Token(0) == "add";
	if(node.Size() >= 2 + rootAdd)
		trueModelName = node.Token(1 + rootAdd);
	if(node.Size() >= 3 + rootAdd)
	{
		base = GameData::Ships().Get(trueModelName);
		variantName = node.Token(2 + rootAdd);
	}
	isDefined = true;
	entityType = Entity::Type::SHIP;

	government = GameData::PlayerGovernment();

	// Note: I do not clear the attributes list here so that it is permissible
	// to override one ship definition with another.
	bool hasEngine = false;
	bool hasArmament = false;
	bool hasBays = false;
	bool hasExplode = false;
	bool hasLeak = false;
	bool hasFinalExplode = false;
	bool hasOutfits = false;
	bool hasDescription = false;
	bool hasLiveSparks = false;
	bool hasLiveEffects = false;
	bool hasDecor = false;
	for(const DataNode &child : node)
	{
		const string &key = child.Token(0);
		bool hasValue = child.Size() >= 2;
		bool add = (key == "add");
		if(add && (!hasValue || child.Token(1) != "attributes"))
		{
			child.PrintTrace("Skipping invalid use of 'add' with " + (child.Size() < 2
					? "no key." : "key: " + child.Token(1)));
			continue;
		}
		if(key == "sprite")
			LoadSprite(child);
		else if(key == "thumbnail" && hasValue)
			thumbnail.LoadSprite(child);
		else if(key == "name" && hasValue)
			givenName = child.Token(1);
		else if(key == "display name" && hasValue)
			displayModelName = child.Token(1);
		else if(key == "plural" && hasValue)
			pluralModelName = child.Token(1);
		else if(key == "variant map name" && hasValue)
			variantMapShopName = child.Token(1);
		else if(key == "noun" && hasValue)
			noun = child.Token(1);
		else if(key == "swizzle" && hasValue)
			customSwizzle = GameData::Swizzles().Get(child.Token(1));
		else if(key == "uuid" && hasValue)
			uuid = EsUuid::FromString(child.Token(1));
		else if(key == "administrative cost" && hasValue)
			administrativeCost = max<int>(0, child.Value(1));
		else if(key == "attributes" || add)
		{
			if(!add)
				baseAttributes.Load(child, playerConditions);
			else
			{
				addAttributes = true;
				attributes.Load(child, playerConditions);
			}
		}
		else if((key == "engine" || key == "reverse engine" || key == "steering engine") && child.Size() >= 3)
		{
			if(!hasEngine)
			{
				enginePoints.clear();
				reverseEnginePoints.clear();
				steeringEnginePoints.clear();
				hasEngine = true;
			}
			bool reverse = (key == "reverse engine");
			bool steering = (key == "steering engine");

			vector<EnginePoint> &editPoints = (!steering && !reverse) ? enginePoints :
				(reverse ? reverseEnginePoints : steeringEnginePoints);
			editPoints.emplace_back(Point(child.Value(1), child.Value(2)) * 0.5,
				(child.Size() > 3 ? child.Value(3) : 1.));
			EnginePoint &engine = editPoints.back();
			if(reverse)
				engine.facing = Angle(180.);
			for(const DataNode &grand : child)
			{
				const string &grandKey = grand.Token(0);
				bool grandHasValue = grand.Size() >= 2;
				if(grandKey == "zoom" && grandHasValue)
					engine.zoom = grand.Value(1);
				else if(grandKey == "angle" && grandHasValue)
					engine.facing += Angle(grand.Value(1));
				else if(grandKey == "gimbal" && grandHasValue)
					engine.gimbal += Angle(grand.Value(1));
				else
				{
					for(unsigned j = 1; j < ENGINE_SIDE.size(); ++j)
						if(grandKey == ENGINE_SIDE[j])
							engine.side = j;
					if(steering)
						for(unsigned j = 1; j < STEERING_FACING.size(); ++j)
							if(grandKey == STEERING_FACING[j])
								engine.steering = j;
				}
			}
		}
		else if(key == "gun" || key == "turret")
		{
			if(!hasArmament)
			{
				armament = Armament();
				hasArmament = true;
			}
			const Outfit *outfit = nullptr;
			Point hardpoint;
			if(child.Size() >= 3)
			{
				hardpoint = Point(child.Value(1), child.Value(2));
				if(child.Size() >= 4)
					outfit = GameData::Outfits().Get(child.Token(3));
			}
			else
			{
				if(hasValue)
					outfit = GameData::Outfits().Get(child.Token(1));
			}
			Hardpoint::BaseAttributes attributes;
			attributes.baseAngle = Angle(0.);
			attributes.isParallel = false;
			attributes.isOmnidirectional = true;
			attributes.turnMultiplier = 0.;
			if(key == "gun")
				attributes.side = Hardpoint::Side::UNDER;
			if(child.HasChildren())
			{
				bool defaultBaseAngle = true;
				for(const DataNode &grand : child)
				{
					bool needToCheckAngles = false;
					const string &grandKey = grand.Token(0);
					if(grandKey == "angle" && grand.Size() >= 2)
					{
						attributes.baseAngle = grand.Value(1);
						needToCheckAngles = true;
						defaultBaseAngle = false;
					}
					else if(grandKey == "parallel")
						attributes.isParallel = true;
					else if(grandKey == "arc" && grand.Size() >= 3)
					{
						attributes.isOmnidirectional = false;
						attributes.minArc = Angle(grand.Value(1));
						attributes.maxArc = Angle(grand.Value(2));
						needToCheckAngles = true;
						if(!Angle(0.).IsInRange(attributes.minArc, attributes.maxArc))
							grand.PrintTrace("Minimum arc is higher than maximum arc. Might not work as expected.");
					}
					else if(grandKey == "blindspot" && grand.Size() >= 3)
						attributes.blindspots.emplace_back(grand.Value(1), grand.Value(2));
					else if(grandKey == "turret turn multiplier")
						attributes.turnMultiplier = grand.Value(1);
					else if(grandKey == "under")
						attributes.side = Hardpoint::Side::UNDER;
					else if(grandKey == "inside")
						attributes.side = Hardpoint::Side::INSIDE;
					else if(grandKey == "over")
						attributes.side = Hardpoint::Side::OVER;
					else
						grand.PrintTrace(R"(Child nodes of ")" + key
							+ R"(" tokens can only be "angle", "parallel", or "arc":)");

					if(needToCheckAngles && !defaultBaseAngle && !attributes.isOmnidirectional)
					{
						attributes.minArc += attributes.baseAngle;
						attributes.maxArc += attributes.baseAngle;
					}
				}
				if(!attributes.isOmnidirectional && defaultBaseAngle)
				{
					const Angle &first = attributes.minArc;
					const Angle &second = attributes.maxArc;
					attributes.baseAngle = first + (second - first).AbsDegrees() / 2.;
				}
			}
			if(key == "gun")
				armament.AddGunPort(hardpoint, attributes, outfit);
			else
				armament.AddTurret(hardpoint, attributes, outfit);
		}
		else if(key == "never disabled")
			neverDisabled = true;
		else if(key == "uncapturable")
			isCapturable = false;
		else if(key == "cannot unlock")
			cannotUnlock = true;
		else if(key == "never locked")
			neverLocked = true;
		else if(key == "rewiring multiplier" && hasValue)
			baseRewiringMultiplier = child.Value(1);
		else if(key == "locked")
			locked = true;
		else if(((key == "fighter" || key == "drone") && child.Size() >= 3) ||
			(key == "bay" && child.Size() >= 4))
		{
			// While the `drone` and `fighter` keywords are supported for backwards compatibility, the
			// standard format is `bay <ship-category>`, with the same signature for other values.
			string category = "Fighter";
			int childOffset = 0;
			if(key == "drone")
				category = "Drone";
			else if(key == "bay")
			{
				category = child.Token(1);
				childOffset += 1;
			}

			if(!hasBays)
			{
				bays.clear();
				hasBays = true;
			}
			bays.emplace_back(child.Value(1 + childOffset), child.Value(2 + childOffset), category);
			Bay &bay = bays.back();
			for(int i = 3 + childOffset; i < child.Size(); ++i)
			{
				for(unsigned j = 1; j < BAY_SIDE.size(); ++j)
					if(child.Token(i) == BAY_SIDE[j])
						bay.side = j;
				for(unsigned j = 1; j < BAY_FACING.size(); ++j)
					if(child.Token(i) == BAY_FACING[j])
						bay.facing = BAY_ANGLE[j];
			}
			if(child.HasChildren())
				for(const DataNode &grand : child)
				{
					const string &grandKey = grand.Token(0);
					bool grandHasValue = grand.Size() >= 2;
					// Load in the effect(s) to be displayed when the ship launches.
					if(grandKey == "launch effect" && grandHasValue)
					{
						int count = grand.Size() >= 3 ? static_cast<int>(grand.Value(2)) : 1;
						const Effect *e = GameData::Effects().Get(grand.Token(1));
						bay.launchEffects.insert(bay.launchEffects.end(), count, e);
					}
					else if(grandKey == "angle" && grandHasValue)
						bay.facing = Angle(grand.Value(1));
					else
					{
						bool handled = false;
						for(unsigned i = 1; i < BAY_SIDE.size(); ++i)
							if(grandKey == BAY_SIDE[i])
							{
								bay.side = i;
								handled = true;
							}
						for(unsigned i = 1; i < BAY_FACING.size(); ++i)
							if(grandKey == BAY_FACING[i])
							{
								bay.facing = BAY_ANGLE[i];
								handled = true;
							}
						if(!handled)
							grand.PrintTrace("Skipping unrecognized attribute:");
					}
				}
		}
		else if(key == "leak" && hasValue)
		{
			if(!hasLeak)
			{
				leaks.clear();
				hasLeak = true;
			}
			Leak leak(GameData::Effects().Get(child.Token(1)));
			if(child.Size() >= 3)
				leak.openPeriod = child.Value(2);
			if(child.Size() >= 4)
				leak.closePeriod = child.Value(3);
			for(const DataNode &grand : child)
			{
				const string &grandKey = grand.Token(0);
				if(grandKey == "always on")
					leak.activity |= PlacementActivity::ALWAYS_ON;
				else if(grandKey == "active")
					leak.activity |= PlacementActivity::WHEN_ACTIVE;
				else if(grandKey == "disabled")
					leak.activity |= PlacementActivity::WHEN_DISABLED;
				else if(grandKey == "exploding")
					leak.activity |= PlacementActivity::WHEN_EXPLODING;
				else
					grand.PrintTrace("Skipping unrecognized attribute:");
			}
			if(!leak.activity)
				leak.activity |= PlacementActivity::WHEN_EXPLODING;
			leaks.push_back(leak);
		}
		else if(key == "synced effects")
			syncedEffects = true;
		else if(key == "live spark" && hasValue)
		{
			if(!hasLiveSparks)
			{
				liveSparks.clear();
				hasLiveSparks = true;
			}
			liveSparks.emplace_back(child);
		}
		else if(key == "live effect" && hasValue)
		{
			if(!hasLiveEffects)
			{
				liveEffects.clear();
				hasLiveEffects = true;
			}
			liveEffects.emplace_back(child);
		}
		else if(key == "static decor" && child.HasChildren())
		{
			if(!hasDecor)
			{
				decorations.clear();
				hasDecor = true;
			}
			decorations.emplace_back(child);
		}
		else if(key == "explode" && hasValue)
		{
			if(!hasExplode)
			{
				baseExplosionEffects.clear();
				hasExplode = true;
			}
			int count = (child.Size() >= 3) ? child.Value(2) : 1;
			baseExplosionEffects[GameData::Effects().Get(child.Token(1))] += count;
		}
		else if(key == "final explode" && hasValue)
		{
			if(!hasFinalExplode)
			{
				baseFinalExplosions.clear();
				hasFinalExplode = true;
			}
			int count = (child.Size() >= 3) ? child.Value(2) : 1;
			baseFinalExplosions[GameData::Effects().Get(child.Token(1))] += count;
		}
		else if(key == "outfits")
		{
			if(!hasOutfits)
			{
				outfits.clear();
				hasOutfits = true;
			}
			for(const DataNode &grand : child)
			{
				int count = (grand.Size() >= 2) ? grand.Value(1) : 1;
				if(count > 0)
					outfits[GameData::Outfits().Get(grand.Token(0))] += count;
				else
					grand.PrintTrace("Skipping invalid outfit count:");
			}

			// Verify we have at least as many installed outfits as were identified as "equipped."
			// If not (e.g. a variant definition), ensure FinishLoading equips into a blank slate.
			if(!hasArmament)
				for(const auto &[outfit, count] : GetEquipped(Weapons()))
				{
					auto it = outfits.find(outfit);
					if(it == outfits.end() || it->second < count)
					{
						armament.UninstallAll();
						break;
					}
				}
		}
		else if(key == "cargo")
			cargo.Load(child);
		else if(key == "crew" && hasValue)
			crew = static_cast<int>(child.Value(1));
		else if(key == "fuel" && hasValue)
			levels.fuel = child.Value(1);
		else if(key == "shields" && hasValue)
			levels.shields = child.Value(1);
		else if(key == "hull" && hasValue)
			levels.hull = child.Value(1);
		else if(key == "position" && child.Size() >= 3)
			position = Point(child.Value(1), child.Value(2));
		else if(key == "placed")
			isPlaced = true;
		else if(key == "skip recharging")
			isSkipRecharging = true;
		else if(key == "system" && hasValue)
			currentSystem = GameData::Systems().Get(child.Token(1));
		else if(key == "planet" && hasValue)
		{
			zoom = 0.;
			landingPlanet = GameData::Planets().Get(child.Token(1));
		}
		else if(key == "destination system" && hasValue)
			targetSystem = GameData::Systems().Get(child.Token(1));
		else if(key == "parked")
			isParked = true;
		else if(key == "description" && hasValue)
		{
			if(!hasDescription)
			{
				description.Clear();
				hasDescription = true;
			}
			description.LoadSingle(child, playerConditions);
		}
		else if(key == "formation" && hasValue)
			formationPattern = GameData::Formations().Get(child.Token(1));
		else if(key == "remove" && hasValue)
		{
			if(child.Token(1) == "bays")
				removeBays = true;
			else
				child.PrintTrace("Skipping unsupported \"remove\":");
		}
		else if(key != "actions")
			child.PrintTrace("Skipping unrecognized attribute:");
	}

	// Variants will import their display and plural names from the base model in FinishLoading.
	if(variantName.empty())
	{
		if(displayModelName.empty())
			displayModelName = trueModelName;

		// If no plural model name was given, default to the model name with an 's' appended.
		// If the model name ends with an 's' or 'z', print a warning because the default plural will never be correct.
		if(pluralModelName.empty())
		{
			pluralModelName = displayModelName + 's';
			if(displayModelName.back() == 's' || displayModelName.back() == 'z')
				node.PrintTrace("Explicit plural name definition required, but none is provided. Defaulting to \""
					+ pluralModelName + "\".");
		}
	}
}



// When loading a ship, some of the outfits it lists may not have been
// loaded yet. So, wait until everything has been loaded, then call this.
void Ship::FinishLoading(bool isNewInstance)
{
	// All copies of this ship should save pointers to the "explosion" weapon
	// definition stored safely in the ship model, which will not be destroyed
	// until GameData is when the program quits. Also copy other attributes of
	// the base model if no overrides were given.
	if(GameData::Ships().Has(trueModelName))
	{
		const Ship *model = GameData::Ships().Get(trueModelName);
		explosionWeapon = model->BaseAttributes().GetWeapon().get();
		if(displayModelName.empty())
			displayModelName = model->displayModelName;
		if(pluralModelName.empty())
			pluralModelName = model->pluralModelName;
		if(noun.empty())
			noun = model->noun;
		if(!thumbnail.GetSprite())
			thumbnail = model->thumbnail;
	}

	// If this ship has a base class, copy any attributes not defined here.
	// Exception: the uncapturable, "never disabled," locked, "always locked,"
	// and "never locked" flags don't carry over.
	if(base && base != this && isNewInstance)
	{
		if(!GetSprite())
			static_cast<Body &>(*this) = static_cast<Body>(*base);
		if(!customSwizzle)
			customSwizzle = base->CustomSwizzle();
		if(!administrativeCost.has_value())
			administrativeCost = base->administrativeCost;
		if(baseAttributes.Empty())
			baseAttributes = base->baseAttributes;
		if(bays.empty() && !base->bays.empty() && !removeBays)
			bays = base->bays;
		if(enginePoints.empty())
			enginePoints = base->enginePoints;
		if(reverseEnginePoints.empty())
			reverseEnginePoints = base->reverseEnginePoints;
		if(steeringEnginePoints.empty())
			steeringEnginePoints = base->steeringEnginePoints;
		if(baseExplosionEffects.empty())
			baseExplosionEffects = base->baseExplosionEffects;
		if(baseFinalExplosions.empty())
			baseFinalExplosions = base->baseFinalExplosions;
		const bool inheritsOutfits = outfits.empty();
		if(inheritsOutfits)
			outfits = base->outfits;
		if(description.IsEmpty())
			description = base->description;
		if(!baseRewiringMultiplier.has_value())
			baseRewiringMultiplier = base->baseRewiringMultiplier;

		bool hasHardpoints = false;
		if(inheritsOutfits && armament.Get().empty())
		{
			hasHardpoints = true;
			armament = base->armament;
		}
		for(const Hardpoint &hardpoint : armament.Get())
			if(hardpoint.GetPoint())
				hasHardpoints = true;

		if(!hasHardpoints)
		{
			// Check if any hardpoint locations were not specified.
			auto bit = base->Weapons().begin();
			auto bend = base->Weapons().end();
			auto nextGun = armament.Get().begin();
			auto nextTurret = armament.Get().begin();
			auto end = armament.Get().end();
			Armament merged;
			for( ; bit != bend; ++bit)
			{
				if(!bit->IsTurret())
				{
					while(nextGun != end && nextGun->IsTurret())
						++nextGun;
					const Outfit *outfit = (nextGun == end) ? nullptr : nextGun->GetOutfit();
					merged.AddGunPort(bit->GetPoint() * 2., bit->GetBaseAttributes(), outfit);
					if(nextGun != end)
						++nextGun;
				}
				else
				{
					while(nextTurret != end && !nextTurret->IsTurret())
						++nextTurret;
					const Outfit *outfit = (nextTurret == end) ? nullptr : nextTurret->GetOutfit();
					merged.AddTurret(bit->GetPoint() * 2., bit->GetBaseAttributes(), outfit);
					if(nextTurret != end)
						++nextTurret;
				}
			}
			armament = merged;
		}
	}
	else if(removeBays)
		bays.clear();

	// If this ship wasn't given a thumbnail, fall back onto copying the
	// in-flight sprite and animations.
	if(!thumbnail.GetSprite())
		thumbnail = Drawable(*this);

	// Check that all the "equipped" weapons actually match what your ship
	// has, and that they are truly weapons. Remove any excess weapons and
	// warn if any non-weapon outfits are "installed" in a hardpoint.
	auto equipped = GetEquipped(Weapons());
	for(auto &[outfit, count] : equipped)
	{
		auto outfitIt = outfits.find(outfit);
		int amount = (outfitIt != outfits.end() ? outfitIt->second : 0);
		int excess = count - amount;
		if(excess > 0)
		{
			// If there are more hardpoints specifying this outfit than there
			// are instances of this outfit installed, remove some of them.
			armament.Add(outfit, -excess);
			count -= excess;

			LogWarning(VariantName(), GivenName(),
					"outfit \"" + outfit->TrueName() + "\" equipped but not included in outfit list.");
		}
		else if(!outfit->GetWeapon())
			// This ship was specified with a non-weapon outfit in a
			// hardpoint. Hardpoint::Install removes it, but issue a
			// warning so the definition can be fixed.
			LogWarning(VariantName(), GivenName(),
					"outfit \"" + outfit->TrueName() + "\" is not a weapon, but is installed as one.");
	}

	// Mark any drone that has no "automaton" value as an automaton, to
	// grandfather in the drones from before that attribute existed.
	if(baseAttributes.Category() == "Drone" && !baseAttributes.Get("automaton"))
		baseAttributes.Set("automaton", 1.);

	baseAttributes.Set("gun ports", armament.GunCount());
	baseAttributes.Set("turret mounts", armament.TurretCount());

	if(addAttributes)
	{
		// Store attributes from an "add attributes" node in the ship's
		// baseAttributes so they can be written to the save file.
		baseAttributes.Add(attributes);
		baseAttributes.AddLicenses(attributes);
		addAttributes = false;
	}

	// Determine if this ship has repairs baked into the base attributes.
	for(const string &attr : Outfit::ShieldGenAttributes())
		if(baseAttributes.Get(attr))
		{
			UpdateShieldRepairOutfit(&attributes);
			break;
		}
	for(const string &attr : Outfit::HullGenAttributes())
		if(baseAttributes.Get(attr))
		{
			UpdateHullRepairOutfit(&attributes);
			break;
		}

	// Add the attributes of all your outfits to the ship's base attributes.
	attributes = baseAttributes;
	vector<string> undefinedOutfits;
	for(const auto &[outfit, count] : outfits)
	{
		if(!outfit->IsDefined())
		{
			undefinedOutfits.emplace_back("\"" + outfit->TrueName() + "\"");
			continue;
		}
		attributes.Add(*outfit, count);
		// Some ship variant definitions do not specify which weapons
		// are placed in which hardpoint. Add any weapons that are not
		// yet installed to the ship's armament.
		if(outfit->GetWeapon())
		{
			int remaining = count;
			auto eit = equipped.find(outfit);
			if(eit != equipped.end())
				remaining -= eit->second;

			if(remaining)
			{
				remaining -= armament.Add(outfit, remaining);
				if(remaining)
					LogWarning(VariantName(), GivenName(),
						"weapon \"" + outfit->TrueName() + "\" installed, but insufficient slots to use it.");
			}
		}

		// Track repair outfits.
		for(const string &attr : Outfit::ShieldGenAttributes())
			if(outfit->Get(attr))
			{
				UpdateShieldRepairOutfit(outfit);
				break;
			}
		for(const string &attr : Outfit::HullGenAttributes())
			if(outfit->Get(attr))
			{
				UpdateHullRepairOutfit(outfit);
				break;
			}
	}
	if(!undefinedOutfits.empty())
	{
		bool plural = undefinedOutfits.size() > 1;
		// Print the ship name once, then all undefined outfits. If we're reporting for a stock ship, then it
		// doesn't have a name, and missing outfits aren't named yet either. A variant name might exist, though.
		string message;
		if(isYours)
		{
			message = "Player ship " + trueModelName + " \"" + givenName + "\":";
			string PREFIX = plural ? "\n\tUndefined outfit " : " undefined outfit ";
			for(auto &&outfit : undefinedOutfits)
				message += PREFIX + outfit;
		}
		else
		{
			message = variantName.empty() ? "Stock ship \"" + trueModelName + "\": "
				: trueModelName + " variant \"" + variantName + "\": ";
			message += to_string(undefinedOutfits.size()) + " undefined outfit" + (plural ? "s" : "") + " installed.";
		}

		Logger::Log(message, Logger::Level::WARNING);
	}
	// Inspect the ship's armament to ensure that guns are in gun ports and
	// turrets are in turret mounts. This can only happen when the armament
	// is configured incorrectly in a ship or variant definition. Do not
	// bother printing this warning if the outfit is not fully defined.
	for(const Hardpoint &hardpoint : armament.Get())
	{
		const Outfit *outfit = hardpoint.GetOutfit();
		if(outfit && outfit->IsDefined()
				&& (hardpoint.IsTurret() != (outfit->Get("turret mounts") != 0.)))
		{
			string warning = (!isYours && !variantName.empty()) ? "variant \"" + variantName + "\"" : trueModelName;
			if(!givenName.empty())
				warning += " \"" + givenName + "\"";
			warning += ": outfit \"" + outfit->TrueName() + "\" installed as a ";
			warning += (hardpoint.IsTurret() ? "turret but is a gun.\n\tturret" : "gun but is a turret.\n\tgun");
			warning += to_string(2. * hardpoint.GetPoint().X()) + " " + to_string(2. * hardpoint.GetPoint().Y());
			warning += " \"" + outfit->TrueName() + "\"";
			Logger::Log(warning, Logger::Level::WARNING);
		}
	}
	cargo.SetSize(attributes.Get("cargo space"));
	armament.FinishLoading();

	// Figure out how far from center the farthest hardpoint is.
	weaponRadius = 0.;
	for(const Hardpoint &hardpoint : armament.Get())
		weaponRadius = max(weaponRadius, hardpoint.GetPoint().Length());

	// Allocate enough firing bits for this ship.
	firingCommands.SetHardpoints(armament.Get().size(), decorations.size());

	// Ensure that all defined bays are of a valid category. Remove and warn about any
	// invalid bays. Add a default "launch effect" to any remaining internal bays if
	// this ship is crewed (i.e. pressurized).
	string warning;
	const auto &bayCategories = GameData::GetCategory(CategoryType::BAY);
	for(auto it = bays.begin(); it != bays.end(); )
	{
		Bay &bay = *it;
		if(!bayCategories.Contains(bay.category))
		{
			warning += "Invalid bay category: " + bay.category + "\n";
			it = bays.erase(it);
			continue;
		}
		++it;
		if(bay.side == Bay::INSIDE && bay.launchEffects.empty() && Crew())
			bay.launchEffects.emplace_back(GameData::Effects().Get("basic launch"));
	}

	canBeCarried = bayCategories.Contains(attributes.Category());

	// Issue warnings if this ship has is misconfigured, e.g. is missing required values
	// or has negative outfit, cargo, weapon, or engine capacity.
	for(auto &&attr : set<string>{"outfit space", "cargo space", "weapon capacity", "engine capacity"})
	{
		double val = attributes.Get(attr);
		if(val < 0)
			warning += attr + ": " + Format::Number(val) + "\n";
	}
	if(attributes.Get("drag") <= 0.)
	{
		warning += "Defaulting " + string(attributes.Get("drag") ? "invalid" : "missing") + " \"drag\" attribute to 100.0\n";
		attributes.Set("drag", 100.);
	}

	if(!warning.empty())
	{
		// This check is mostly useful for variants and stock ships, which have
		// no names. Print the outfits to facilitate identifying this ship definition.
		string message = (!givenName.empty() ? "Ship \"" + givenName + "\" " : "") + "(" + VariantName() + "):\n";
		ostringstream outfitNames;
		outfitNames << "has outfits:\n";
		for(const auto &[outfit, count] : outfits)
			outfitNames << '\t' << count << " " + outfit->TrueName() << endl;
		Logger::Log(message + warning + outfitNames.str(), Logger::Level::WARNING);
	}

	// Initialize various caches.
	CacheAttributes();
	navigation.Calibrate(*this);
	aiCache.Calibrate(*this);

	// If this ship is being instantiated for the first time, make sure its
	// crew, fuel, etc. are all refilled.
	if(isNewInstance)
		Recharge();

	// Calculate the values used to determine this ship's value and danger.
	attraction = CalculateAttraction();
	deterrence = CalculateDeterrence();

	// Ships read from a save file may have non-default shields or hull.
	// Perform a full IsDisabled calculation.
	if(!isNewInstance)
	{
		isDisabled = true;
		isDisabled = IsDisabled();
	}

	// A saved ship may have an invalid target system. Since all game data is loaded and all player events are
	// applied at this point, any target system that is not accessible should be cleared. Note: this does not
	// account for systems accessible via wormholes, but also does not need to as AI will route the ship properly.
	if(!isNewInstance && targetSystem)
	{
		string message = (isYours ? "Player-owned " : "NPC ")
			+ trueModelName + " \"" + givenName + "\": Cannot reach target system \"" + targetSystem->TrueName();
		if(!currentSystem)
		{
			Logger::Log(message + "\" (no current system).", Logger::Level::WARNING);
			targetSystem = nullptr;
		}
		else if(!currentSystem->Links().contains(targetSystem)
			&& (!navigation.JumpRange() || !currentSystem->JumpNeighbors(navigation.JumpRange()).contains(targetSystem)))
		{
			Logger::Log(message + "\" by hyperlink or jump from system \"" + currentSystem->TrueName() + "\".",
				Logger::Level::WARNING);
			targetSystem = nullptr;
		}
	}
}



// Check if this ship (model) and its outfits have been defined.
bool Ship::IsValid() const
{
	for(const auto &outfit : outfits | views::keys)
		if(!outfit->IsDefined())
			return false;

	return isDefined;
}



// Save a full description of this ship, as currently configured.
void Ship::Save(DataWriter &out) const
{
	if(variantName.empty())
		out.Write("ship", trueModelName);
	else
		out.Write("ship", trueModelName, variantName);
	out.BeginChild();
	{
		out.Write("name", givenName);
		if(displayModelName != trueModelName)
			out.Write("display name", displayModelName);
		if(pluralModelName != displayModelName + 's')
			out.Write("plural", pluralModelName);
		if(!noun.empty())
			out.Write("noun", noun);
		SaveSprite(out);
		thumbnail.SaveSprite(out, "thumbnail");

		if(neverDisabled)
			out.Write("never disabled");
		if(!isCapturable)
			out.Write("uncapturable");
		if(customSwizzle)
			out.Write("swizzle", customSwizzle->TrueName());
		if(administrativeCost.has_value())
			out.Write("administrative cost", administrativeCost.value());

		if(cannotUnlock)
			out.Write("cannot unlock");
		if(neverLocked)
			out.Write("never locked");
		if(baseRewiringMultiplier.has_value())
			out.Write("rewiring multiplier", *baseRewiringMultiplier);
		if(locked)
			out.Write("locked");

		out.Write("uuid", uuid.ToString());

		out.Write("attributes");
		out.BeginChild();
		{
			out.Write("category", baseAttributes.Category());
			out.Write("cost", baseAttributes.Cost());
			out.Write("mass", baseAttributes.Mass());
			for(const auto &[sprite, count] : baseAttributes.FlareSprites())
				for(int i = 0; i < count; ++i)
					sprite.SaveSprite(out, "flare sprite");
			for(const auto &[sound, count] : baseAttributes.FlareSounds())
				for(int i = 0; i < count; ++i)
					out.Write("flare sound", sound->Name());
			for(const auto &[sprite, count] : baseAttributes.ReverseFlareSprites())
				for(int i = 0; i < count; ++i)
					sprite.SaveSprite(out, "reverse flare sprite");
			for(const auto &[sound, count] : baseAttributes.ReverseFlareSounds())
				for(int i = 0; i < count; ++i)
					out.Write("reverse flare sound", sound->Name());
			for(const auto &[sprite, count] : baseAttributes.SteeringFlareSprites())
				for(int i = 0; i < count; ++i)
					sprite.SaveSprite(out, "steering flare sprite");
			for(const auto &[sound, count] : baseAttributes.SteeringFlareSounds())
				for(int i = 0; i < count; ++i)
					out.Write("steering flare sound", sound->Name());
			for(const auto &[effect, count] : baseAttributes.AfterburnerEffects())
				for(int i = 0; i < count; ++i)
					out.Write("afterburner effect", effect->TrueName());
			for(const auto &[effect, amount] : baseAttributes.JumpEffects())
				out.Write("jump effect", effect->TrueName(), amount);
			for(const auto &[sound, count] : baseAttributes.JumpSounds())
				for(int i = 0; i < count; ++i)
					out.Write("jump sound", sound->Name());
			for(const auto &[sound, count] : baseAttributes.JumpInSounds())
				for(int i = 0; i < count; ++i)
					out.Write("jump in sound", sound->Name());
			for(const auto &[sound, count] : baseAttributes.JumpOutSounds())
				for(int i = 0; i < count; ++i)
					out.Write("jump out sound", sound->Name());
			for(const auto &[sound, count] : baseAttributes.HyperSounds())
				for(int i = 0; i < count; ++i)
					out.Write("hyperdrive sound", sound->Name());
			for(const auto &[sound, count] : baseAttributes.HyperInSounds())
				for(int i = 0; i < count; ++i)
					out.Write("hyperdrive in sound", sound->Name());
			for(const auto &[sound, count] : baseAttributes.HyperOutSounds())
				for(int i = 0; i < count; ++i)
					out.Write("hyperdrive out sound", sound->Name());
			for(const auto &[sound, count] : baseAttributes.CargoScanSounds())
				for(int i = 0; i < count; ++i)
					out.Write("cargo scan sound", sound->Name());
			for(const auto &[sound, count] : baseAttributes.OutfitScanSounds())
				for(int i = 0; i < count; ++i)
					out.Write("outfit scan sound", sound->Name());
			for(const auto &[name, value] : baseAttributes)
				if(value)
					out.Write(name, value);
		}
		out.EndChild();

		out.Write("outfits");
		out.BeginChild();
		{
			using OutfitElement = pair<const Outfit *const, int>;
			WriteSorted(outfits,
				[](const OutfitElement *lhs, const OutfitElement *rhs)
					{ return lhs->first->TrueName() < rhs->first->TrueName(); },
				[&out](const OutfitElement &it)
				{
					if(it.second == 1)
						out.Write(it.first->TrueName());
					else
						out.Write(it.first->TrueName(), it.second);
				});
		}
		out.EndChild();

		cargo.Save(out);
		out.Write("crew", crew);
		out.Write("fuel", levels.fuel);
		out.Write("shields", levels.shields);
		out.Write("hull", levels.hull);
		out.Write("position", position.X(), position.Y());
		if(isPlaced)
			out.Write("placed");
		if(isSkipRecharging)
			out.Write("skip recharging");

		for(const EnginePoint &point : enginePoints)
		{
			out.Write("engine", 2. * point.X(), 2. * point.Y());
			out.BeginChild();
			out.Write("zoom", point.zoom);
			out.Write("angle", point.facing.Degrees());
			out.Write("gimbal", point.gimbal.Degrees());
			out.Write(ENGINE_SIDE[point.side]);
			out.EndChild();

		}
		for(const EnginePoint &point : reverseEnginePoints)
		{
			out.Write("reverse engine", 2. * point.X(), 2. * point.Y());
			out.BeginChild();
			out.Write("zoom", point.zoom);
			out.Write("angle", point.facing.Degrees() - 180.);
			out.Write("gimbal", point.gimbal.Degrees());
			out.Write(ENGINE_SIDE[point.side]);
			out.EndChild();
		}
		for(const EnginePoint &point : steeringEnginePoints)
		{
			out.Write("steering engine", 2. * point.X(), 2. * point.Y());
			out.BeginChild();
			out.Write("zoom", point.zoom);
			out.Write("angle", point.facing.Degrees());
			out.Write("gimbal", point.gimbal.Degrees());
			out.Write(ENGINE_SIDE[point.side]);
			out.Write(STEERING_FACING[point.steering]);
			out.EndChild();
		}
		for(const Hardpoint &hardpoint : armament.Get())
		{
			const char *type = (hardpoint.IsTurret() ? "turret" : "gun");
			if(hardpoint.GetOutfit())
				out.Write(type, 2. * hardpoint.GetPoint().X(), 2. * hardpoint.GetPoint().Y(),
					hardpoint.GetOutfit()->TrueName());
			else
				out.Write(type, 2. * hardpoint.GetPoint().X(), 2. * hardpoint.GetPoint().Y());
			const auto &attributes = hardpoint.GetBaseAttributes();
			const double baseDegree = attributes.baseAngle.Degrees();
			const double firstArc = attributes.minArc.Degrees() - baseDegree;
			const double secondArc = attributes.maxArc.Degrees() - baseDegree;
			out.BeginChild();
			{
				if(baseDegree)
					out.Write("angle", baseDegree);
				if(attributes.isParallel)
					out.Write("parallel");
				if(!attributes.isOmnidirectional)
					out.Write("arc", firstArc, secondArc);
				for(const auto &blindspot : attributes.blindspots)
					out.Write("blindspot", blindspot.first.Degrees(), blindspot.second.Degrees());
				if(attributes.turnMultiplier)
					out.Write("turret turn multiplier", attributes.turnMultiplier);
				if(hardpoint.GetSide() == Hardpoint::Side::OVER)
					out.Write("over");
				else if(hardpoint.GetSide() == Hardpoint::Side::INSIDE)
					out.Write("inside");
				else
					out.Write("under");
			}
			out.EndChild();
		}
		for(const Bay &bay : bays)
		{
			double x = 2. * bay.point.X();
			double y = 2. * bay.point.Y();

			out.Write("bay", bay.category, x, y);

			if(!bay.launchEffects.empty() || bay.facing.Degrees() || bay.side)
			{
				out.BeginChild();
				{
					if(bay.facing.Degrees())
						out.Write("angle", bay.facing.Degrees());
					if(bay.side)
						out.Write(BAY_SIDE[bay.side]);
					for(const Effect *effect : bay.launchEffects)
						out.Write("launch effect", effect->TrueName());
				}
				out.EndChild();
			}
		}
		for(const Leak &leak : leaks)
		{
			out.Write("leak", leak.effect->TrueName(), leak.openPeriod, leak.closePeriod);
			out.BeginChild();
			{
				if(leak.activity == PlacementActivity::ALWAYS_ON)
					out.Write("always on");
				else
				{
					if(leak.activity & PlacementActivity::WHEN_ACTIVE)
						out.Write("active");
					if(leak.activity & PlacementActivity::WHEN_DISABLED)
						out.Write("disabled");
					if(leak.activity & PlacementActivity::WHEN_EXPLODING)
						out.Write("exploding");
				}
			}
			out.EndChild();
		}
		if(syncedEffects)
			out.Write("synced effects");
		for(const LiveSpark &spark : liveSparks)
			spark.Save(out);
		for(const LiveEffect &effect : liveEffects)
			effect.Save(out);
		for(const Decor &decor : decorations)
			decor.Save(out);

		using EffectElement = pair<const Effect *const, int>;
		auto effectSort = [](const EffectElement *lhs, const EffectElement *rhs)
			{ return lhs->first->TrueName() < rhs->first->TrueName(); };
		WriteSorted(baseExplosionEffects, effectSort, [&out](const EffectElement &it)
		{
			if(it.second)
				out.Write("explode", it.first->TrueName(), it.second);
		});
		WriteSorted(baseFinalExplosions, effectSort, [&out](const EffectElement &it)
		{
			if(it.second)
				out.Write("final explode", it.first->TrueName(), it.second);
		});
		if(formationPattern)
			out.Write("formation", formationPattern->TrueName());
		if(currentSystem)
			out.Write("system", currentSystem->TrueName());
		else
		{
			// A carried ship is saved in its carrier's system.
			shared_ptr<const Ship> parent = GetParent();
			if(parent && parent->currentSystem)
				out.Write("system", parent->currentSystem->TrueName());
		}
		if(landingPlanet)
			out.Write("planet", landingPlanet->TrueName());
		if(targetSystem)
			out.Write("destination system", targetSystem->TrueName());
		if(isParked)
			out.Write("parked");
	}
	out.EndChild();
}



set<const Sprite *> Ship::WorldAssets() const
{
	set<const Sprite *> assets;

	// Hull assets:
	if(GetSprite())
		assets.insert(GetSprite());
	for(const auto &leak : leaks)
		assets.insert(leak.effect->GetSprite());
	for(const auto &effect : liveEffects)
		assets.insert(effect.effect->GetSprite());
	for(const auto &spark : liveSparks)
		assets.insert(spark.effect->GetSprite());
	for(const auto &decor : decorations)
		assets.insert(decor.sprite.GetSprite());
	for(const auto &effect : baseExplosionEffects | views::keys)
		assets.insert(effect->GetSprite());
	for(const auto &effect : baseFinalExplosions | views::keys)
		assets.insert(effect->GetSprite());
	for(const auto &bay : bays)
		for(const auto &effect : bay.launchEffects)
			assets.insert(effect->GetSprite());
	if(!bays.empty())
		assets.insert(GameData::Effects().Get("basic launch")->GetSprite());

	// Outfit assets:
	for(const auto &flare : attributes.FlareSprites() | views::keys)
		assets.insert(flare.GetSprite());
	for(const auto &flare : attributes.ReverseFlareSprites() | views::keys)
		assets.insert(flare.GetSprite());
	for(const auto &flare : attributes.SteeringFlareSprites() | views::keys)
		assets.insert(flare.GetSprite());
	for(const auto &effect : attributes.AfterburnerEffects() | views::keys)
		assets.insert(effect->GetSprite());
	for(const auto &effect : attributes.JumpEffects() | views::keys)
		assets.insert(effect->GetSprite());
	if(navigation.HasJumpDrive() && attributes.JumpEffects().empty())
		assets.insert(GameData::Effects().Get("jump drive")->GetSprite());
	for(const auto &effect : attributes.ShipExplosions() | views::keys)
		assets.insert(effect->GetSprite());
	for(const auto &effect : attributes.ShipFinalExplosions() | views::keys)
		assets.insert(effect->GetSprite());
	for(const auto &[outfit, count] : outfits)
	{
		if(!count)
			continue;
		if(outfit->FlotsamSprite())
			assets.insert(outfit->FlotsamSprite());

		// Weapon assets:
		const shared_ptr<const Weapon> &weapon = outfit->GetWeapon();
		if(weapon)
		{
			const set<const Sprite *> &weaponSprites = weapon->WorldAssets();
			assets.insert(weaponSprites.begin(), weaponSprites.end());
		}
	}

	// Cargo assets:
	for(const auto &[outfit, count] : cargo.Outfits())
		if(count > 0 && outfit->FlotsamSprite())
			assets.insert(outfit->FlotsamSprite());
	assets.insert(SpriteSet::Get("effect/box"));

	// Effects that any ship is capable of generating:
	assets.insert(GameData::Effects().Get("smoke")->GetSprite());
	assets.insert(GameData::Effects().Get("flotsam death")->GetSprite());
	assets.insert(GameData::Effects().Get("discharge spark")->GetSprite());
	assets.insert(GameData::Effects().Get("corrosion spark")->GetSprite());
	assets.insert(GameData::Effects().Get("ion spark")->GetSprite());
	assets.insert(GameData::Effects().Get("burning spark")->GetSprite());
	assets.insert(GameData::Effects().Get("leakage spark")->GetSprite());
	assets.insert(GameData::Effects().Get("disruption spark")->GetSprite());
	assets.insert(GameData::Effects().Get("slowing spark")->GetSprite());
	assets.insert(GameData::Effects().Get("scramble spark")->GetSprite());

	return assets;
}



const EsUuid &Ship::UUID() const noexcept
{
	return uuid;
}



void Ship::SetUUID(const EsUuid &id) const
{
	uuid.Clone(id);
}



const string &Ship::GivenName() const
{
	return givenName;
}



// Set the name of this particular ship.
void Ship::SetGivenName(const string &name)
{
	this->givenName = name;
}



// Set / Get the name of this class of ships, e.g. "Marauder Raven."
void Ship::SetTrueModelName(const string &model)
{
	this->trueModelName = model;
}



const string &Ship::TrueModelName() const
{
	return trueModelName;
}



const string &Ship::DisplayModelName() const
{
	return displayModelName;
}



const string &Ship::PluralModelName() const
{
	return pluralModelName;
}



// Get the name of this ship as a variant.
const string &Ship::VariantName() const
{
	return variantName.empty() ? trueModelName : variantName;
}



// Get the variant name to be displayed on the Shipyard tab of the Map screen.
const string &Ship::VariantMapShopName() const
{
	return variantMapShopName;
}



// Get the generic noun (e.g. "ship") to be used when describing this ship.
const string &Ship::Noun() const
{
	static const string SHIP = "ship";
	return noun.empty() ? SHIP : noun;
}



// Get this ship's description.
string Ship::Description() const
{
	return description.ToString();
}



// Get the shipyard thumbnail for this ship.
const Drawable &Ship::Thumbnail() const
{
	return thumbnail;
}



// Get this ship's cost.
int64_t Ship::Cost() const
{
	return attributes.Cost();
}



// Get the cost of this ship's chassis, with no outfits installed.
int64_t Ship::ChassisCost() const
{
	return baseAttributes.Cost();
}



int64_t Ship::Strength() const
{
	return Cost();
}



double Ship::Attraction() const
{
	// You can't access the cargo hold of locked ships, but pirates don't know that,
	// so locked ships still add to the attraction of your fleet.
	return attraction;
}



double Ship::Deterrence() const
{
	// Locked ships do not provide any deterrence since they can't use their weapons.
	return locked ? 0. : deterrence;
}



bool Ship::CannotUnlock() const
{
	return cannotUnlock;
}



bool Ship::NeverLocked() const
{
	return neverLocked;
}



void Ship::SetLock(bool lock)
{
	locked = lock;
}



bool Ship::IsLocked() const
{
	return locked;
}



double Ship::RewiringMultiplier() const
{
	double rewiringMultiplier = baseRewiringMultiplier.value_or(1.) * GameData::GetGamerules().RewiringCostMultiplier();
	if(landingPlanet && landingPlanet->GetGovernment())
		rewiringMultiplier *= landingPlanet->GetGovernment()->RewiringMultiplier();
	return max(0., rewiringMultiplier);
}



int64_t Ship::RewiringCost() const
{
	return baseAttributes.Cost() * RewiringMultiplier();
}



// Check if this ship is configured in such a way that it would be difficult
// or impossible to fly.
vector<string> Ship::FlightCheck() const
{
	auto checks = vector<string>{};

	double generation = cache.energyGeneration - cache.energyConsumption;
	double consuming = cache.fuelEnergy;
	double solar = cache.solarCollection;
	double battery = MaxEnergy();
	double energy = generation + consuming + solar + battery;
	double fuelChange = cache.fuelGeneration - cache.fuelConsumption;
	double fuelCapacity = MaxFuel();
	double fuel = fuelCapacity + fuelChange;
	double thrust = InertialessMovement() ? cache.inertialessThrust : cache.thrust;
	double reverseThrust = InertialessMovement() ? cache.inertialessBraking : cache.reverseThrust;
	double afterburner = cache.afterburnerThrust;
	double thrustEnergy = InertialessMovement() ? cache.inertialessFlightCost.energy : cache.thrustCost.energy;
	double thrustHeat = InertialessMovement() ? cache.inertialessFlightCost.heat : cache.thrustCost.heat;
	double turn = cache.turn;
	double turnEnergy = cache.turnCost.energy;
	double turnHeat = cache.turnCost.heat;
	double hyperDrive = navigation.HasHyperdrive();
	double jumpDrive = navigation.HasJumpDrive();
	int bunks = cache.bunks;

	// Report the first error condition that will prevent takeoff:
	if(!bunks && RequiredCrew())
		checks.emplace_back("no bunks!");
	else if(IdleHeat() >= MaxHeat())
		checks.emplace_back("overheating!");
	else if(energy <= 0.)
		checks.emplace_back("no energy!");
	else if((energy - consuming <= 0.) && (fuel <= 0.))
		checks.emplace_back("no fuel!");
	else if(!thrust && !reverseThrust && !afterburner)
		checks.emplace_back("no thruster!");
	else if(!turn)
		checks.emplace_back("no steering!");

	// If no errors were found, check all warning conditions:
	if(checks.empty())
	{
		if(locked)
			checks.emplace_back("locked systems");
		if(RequiredCrew() > bunks)
			checks.emplace_back("insufficient bunks?");
		if(IdleHeat() <= 0. && (thrustHeat < 0. || turnHeat < 0.))
			checks.emplace_back("insufficient heat?");
		if(!thrust && !reverseThrust)
			checks.emplace_back("afterburner only?");
		if(!thrust && !afterburner)
			checks.emplace_back("reverse only?");
		if(energy <= battery)
			checks.emplace_back("battery only?");
		if(energy < thrustEnergy)
			checks.emplace_back("limited thrust?");
		if(energy < turnEnergy)
			checks.emplace_back("limited turn?");
		if(energy < thrustEnergy + turnEnergy)
			checks.emplace_back("limited movement?");
		if(energy - .8 * solar < .2 * (turnEnergy + thrustEnergy))
			checks.emplace_back("solar power?");
		if(fuel < 0.)
			checks.emplace_back("fuel?");
		if(!canBeCarried)
		{
			if(!hyperDrive && !jumpDrive)
				checks.emplace_back("no hyperdrive?");
			if(fuelCapacity < navigation.JumpFuel())
				checks.emplace_back("no fuel?");
		}
		for(const auto &outfit : outfits | views::keys)
		{
			const Weapon *weapon = outfit->GetWeapon().get();
			if(weapon && weapon->FiringEnergy() > energy)
			{
				checks.emplace_back("insufficient energy to fire?");
				break;
			}
		}
	}

	return checks;
}



void Ship::SetPosition(Point position)
{
	this->position = position;
}



void Ship::SetVelocity(Point velocity)
{
	this->velocity = velocity;
}



void Ship::SetFacing(Angle angle)
{
	this->angle = Angle();
	Turn(angle);
}



// Instantiate a newly-created ship in-flight.
void Ship::Place(Point position, Point velocity, Angle angle, bool isDeparting)
{
	this->position = position;
	// For inertialess flight ships that are placed in space, convert the
	// velocity to the corresponding throttle that creates that much velocity.
	if(InertialessMovement() && !isDeparting)
	{
		inertialessThrottle = min(1., velocity.Length() / MaxVelocity());
		negateThrottle = false;
	}
	else
		this->velocity = velocity;
	this->angle = Angle();
	Turn(angle);

	// If landed, place the ship right above the planet.
	// Escorts should take off a bit behind their flagships.
	if(landingPlanet)
	{
		landingPlanet = nullptr;
		zoom = parent.lock() ? (-.2 + -.8 * Random::Real()) : 0.;
	}
	else
		zoom = 1.;
	// Make sure various special status values are reset.
	lastHitBy = nullptr;
	levels.heat = IdleHeat();
	ClearStatusEffects();
	for(RepairOutfit &repairs : shieldRepairOutfits | views::values)
		repairs.currentDelay = 0;
	for(RepairOutfit &repairs : hullRepairOutfits | views::values)
		repairs.currentDelay = 0;
	disabledRecoveryCounter = 0;
	isInvisible = !HasSprite();
	jettisoned.clear();
	jettisonedFromBay.clear();
	hyperspaceCount = 0;
	forget = 1;
	targetShip.reset();
	shipToAssist.reset();
	explosionEffects.reset();
	finalExplosions.reset();
	ResetConfusion();
	if(isDeparting)
		lingerSteps = 0;

	// The swizzle is only updated if this ship has a government or when it is departing
	// from a planet. Launching a carry from a carrier does not update its swizzle.
	if(government && isDeparting)
	{
		auto swizzle = customSwizzle ? customSwizzle : government->GetSwizzle();
		SetSwizzle(swizzle);

		// Set swizzle for any carried ships too.
		for(const auto &bay : bays)
		{
			if(bay.ship)
				bay.ship->SetSwizzle(bay.ship->customSwizzle ? bay.ship->customSwizzle : swizzle);
		}
	}

	// Randomize the timing and angle of live sparks, effects, and non-static, non-synced decorations.
	for(LiveSpark &spark : liveSparks)
	{
		spark.tick = spark.delay;
		if(!syncedEffects)
			spark.tick += Random::Int(spark.period + spark.random);
	}
	for(LiveEffect &effect : liveEffects)
	{
		effect.tick = effect.delay;
		if(!syncedEffects)
			effect.tick += Random::Int(effect.period + effect.random);
	}
	Angle syncedAngle = syncedEffects ? Angle(0.) : Angle::Random();
	for(Decor &decor : decorations)
	{
		decor.tick = decor.delay;
		if(decor.behavior != DecorBehavior::STATIC)
			decor.angle = decor.synced || syncedEffects ? syncedAngle : Angle::Random();
	}
}



// Set which system this ship is in.
void Ship::SetSystem(const System *system)
{
	currentSystem = system;
	navigation.SetSystem(system);
}



void Ship::SetPlanet(const Planet *planet)
{
	zoom = !planet;
	landingPlanet = planet;
}



void Ship::SetGovernment(const Government *government)
{
	if(government)
		SetSwizzle(customSwizzle ? customSwizzle : government->GetSwizzle());
	this->government = government;
}



void Ship::SetIsSpecial(bool special)
{
	isSpecial = special;
}



bool Ship::IsSpecial() const
{
	return isSpecial;
}



void Ship::SetIsPlaced(bool placed)
{
	isPlaced = placed;
}



bool Ship::IsPlaced() const
{
	return isPlaced;
}



void Ship::SetSkipRecharging(bool skipRecharging)
{
	isSkipRecharging = skipRecharging;
}



bool Ship::IsSkipRecharging() const
{
	return isSkipRecharging;
}



void Ship::SetIsYours(bool yours)
{
	isYours = yours;
}



bool Ship::IsYours() const
{
	return isYours;
}



void Ship::SetIsParked(bool parked)
{
	isParked = parked;
}



bool Ship::IsParked() const
{
	return isParked;
}



bool Ship::HasDeployOrder() const
{
	return shouldDeploy;
}



void Ship::SetDeployOrder(bool shouldDeploy)
{
	this->shouldDeploy = shouldDeploy;
}



bool Ship::HasForceDeploy() const
{
	return forceDeployed;
}



void Ship::SetForceDeploy(bool forceDeploy)
{
	this->forceDeployed = forceDeploy;
}



const Personality &Ship::GetPersonality() const
{
	return personality;
}



void Ship::SetPersonality(const Personality &other)
{
	personality = other;
}



const Confusion &Ship::GetConfusion() const
{
	return confusion;
}



void Ship::ResetConfusion()
{
	if(personality.GetConfusion())
		confusion = *personality.GetConfusion();
	else if(government && government->GetConfusion())
		confusion = *government->GetConfusion();

	confusion.RandomizePeriod();
}



const Phrase *Ship::GetHailPhrase() const
{
	return hail;
}



void Ship::SetHailPhrase(const Phrase &phrase)
{
	hail = &phrase;
}



string Ship::GetHail() const
{
	return hail ? hail->Get() : government ? government->GetHail(isDisabled) : "";
}



const ShipAICache &Ship::GetAICache() const
{
	return aiCache;
}



void Ship::UpdateCaches(bool massLessChange)
{
	if(massLessChange)
		aiCache.Calibrate(*this);
	else
	{
		aiCache.Recalibrate(*this);
		navigation.Recalibrate(*this);
	}
}



bool Ship::CanSendHail(const PlayerInfo &player, bool allowUntranslated) const
{
	const System *playerSystem = player.GetSystem();
	if(!playerSystem)
		return false;

	// Make sure this ship is in the same system as the player.
	if(GetSystem() != playerSystem)
		return false;

	// Player ships shouldn't send hails.
	const Government *gov = GetGovernment();
	if(!gov || IsYours())
		return false;

	// Make sure this ship is able to send a hail.
	if(CannotAct(Ship::ActionType::COMMUNICATION) || GetPersonality().IsMute() || GetPersonality().IsQuiet())
		return false;

	// Ships that don't share a language with the player shouldn't communicate when hailed directly.
	// Only random event hails should work, and only if the government explicitly has
	// untranslated hails. This is ensured by the allowUntranslated argument.
	if(!(allowUntranslated && gov->SendUntranslatedHails())
			&& !gov->Language().empty() && !player.Conditions().Get("language: " + gov->Language()))
		return false;

	return true;
}



// Set the commands for this ship to follow this timestep.
void Ship::SetCommands(const Command &command)
{
	commands = command;
}



void Ship::SetCommands(const FireCommand &firingCommand)
{
	firingCommands.UpdateWith(firingCommand);
}



const Command &Ship::Commands() const
{
	return commands;
}



const FireCommand &Ship::FiringCommands() const noexcept
{
	return firingCommands;
}



// Move this ship. A ship may create effects as it moves, in particular if
// it is in the process of blowing up. If this returns false, the ship
// should be deleted.
void Ship::Move(vector<Visual> &visuals, list<shared_ptr<Flotsam>> &flotsam)
{
	// Do nothing with ships that are being forgotten.
	if(StepFlags())
		return;

	// We're done if the ship was destroyed.
	const int destroyResult = StepDestroyed(visuals, flotsam);
	if(destroyResult > 0)
		return;

	const bool isBeingDestroyed = destroyResult;

	// Generate energy, heat, etc. if we're not being destroyed.
	if(!isBeingDestroyed)
		DoGeneration();

	PlacementActivity currentState = PlacementActivity::WHEN_ACTIVE;
	if(isBeingDestroyed)
		currentState = PlacementActivity::WHEN_EXPLODING;
	else if(IsDisabled())
		currentState = PlacementActivity::WHEN_DISABLED;
	StepLeaks(currentState);
	StepLiveEffects();
	StepDecorations(currentState);

	// Adjust the error in the pilot's targeting.
	confusion.UpdateConfusion(firingCommands.IsOnTarget());

	DoStatusSparks(visuals);
	DoJettison(flotsam);
	DoCloakDecision();

	for(uint8_t &held : thrustHeldFrames)
		if(held > 0)
			--held;

	bool isUsingAfterburner = false;

	// Don't let the ship do anything else if it is being destroyed.
	if(!isBeingDestroyed)
	{
		// See if the ship is entering hyperspace.
		// If it is, nothing more needs to be done here.
		if(DoHyperspaceLogic(visuals))
			return;

		// Check if we're trying to land.
		// If we landed, we're done.
		if(DoLandingLogic())
			return;

		// Move the turrets.
		if(!isDisabled)
			armament.Aim(*this, firingCommands);

		DoInitializeMovement();
		StepPilot();
		DoMovement(isUsingAfterburner);
		StepTargeting();
	}

	// Move the ship.
	position += velocity;

	// Show afterburner flares unless the ship is being destroyed.
	if(!isBeingDestroyed)
		DoEngineVisuals(visuals, isUsingAfterburner);

	// Start fading the damage overlay.
	if(damageOverlayTimer)
		--damageOverlayTimer;
}



void Ship::Draw(DrawList &draw, vector<Visual> &visuals) const
{
	Draw(draw, visuals, Position(), Facing(), Zoom());
}



void Ship::Draw(DrawList &draw, optional<reference_wrapper<vector<Visual>>> visuals, const Point &pos,
	const Angle &facing, float zoom, optional<double> parentCloakState) const
{
	// An empty visuals optional means this is being called from a UI panel and not Engine.
	bool isUi = !visuals.has_value();

	Ship::PlacementActivity state = Ship::PlacementActivity::WHEN_ACTIVE;
	if(IsDestroyed())
		state = Ship::PlacementActivity::WHEN_EXPLODING;
	else if(IsDisabled())
		state = Ship::PlacementActivity::WHEN_DISABLED;

	bool hasFighters = PositionFighters();
	bool isDocked = parentCloakState.has_value();
	double cloak = isDocked ? *parentCloakState : Cloaking();
	bool drawCloaked = !isUi && IsYours() && cloak;
	bool fancyCloak = Preferences::Has(Preferences::SHIP_OUTLINES_CLOAKED);
	const Swizzle *cloakSwizzle = GameData::Swizzles().Get(fancyCloak ? "cloak fancy base" : "cloak fast");

	auto drawFighter = [&](const Ship::Bay &bay) -> void
	{
		if(bay.ship)
			bay.ship->Draw(draw, visuals, pos + zoom * facing.Rotate(bay.point), facing + bay.facing, zoom, cloak);
	};
	auto drawObject = [&draw, cloak, drawCloaked, fancyCloak, cloakSwizzle](const Body &body) -> void
	{
		// Draw cloaked/cloaking sprites swizzled red or transparent (depending on whether we are using fancy
		// cloaking effects), and overlay this solid sprite with an increasingly transparent "regular" sprite.
		if(drawCloaked)
			draw.AddSwizzled(body, cloakSwizzle, fancyCloak ? 0.5 : 0.25);
		draw.Add(body, cloak);
	};
	auto drawEffects = [&, this](Ship::PlacementSide side) -> void
	{
		if(isUi || isDocked)
			return;
		for(const Ship::LiveEffect &effect : liveEffects)
		{
			if(effect.side != side || !(effect.activity & state) || effect.tick)
				continue;

			vector<Visual> &visualsRef = visuals->get();
			for(int i = 0; i < effect.amount; ++i)
			{
				visualsRef.emplace_back(*effect.effect,
					pos + zoom * facing.Rotate(effect.position),
					isUi ? Point(0., 0.) : Velocity(),
					facing + effect.angle,
					Point(),
					1.,
					zoom);
				visualsRef.back().AddFrameOffset(effect.delay);
			}
		}
	};
	auto drawSparks = [&, this](Ship::PlacementSide side) -> void
	{
		if(isUi || isDocked)
			return;
		for(const Ship::LiveSpark &spark : liveSparks)
		{
			if(spark.side != side || !(spark.activity & state) || spark.tick)
				continue;
			CreateSparks(*visuals, spark.effect, spark.amount, spark.delay);
		}
	};
	auto drawEngineFlares = [&, this](uint8_t where)
	{
		if(isUi || isDocked)
			return;
		if(ThrustHeldFrames(Ship::ThrustKind::FORWARD) || InertialessMovement())
			DrawFlareSprites(*this, draw, EnginePoints(), attributes.FlareSprites(), where, false);
		else if(ThrustHeldFrames(Ship::ThrustKind::REVERSE))
			DrawFlareSprites(*this, draw, ReverseEnginePoints(), attributes.ReverseFlareSprites(), where, true);
		if(ThrustHeldFrames(Ship::ThrustKind::LEFT) || ThrustHeldFrames(Ship::ThrustKind::RIGHT))
			DrawFlareSprites(*this, draw, SteeringEnginePoints(), attributes.SteeringFlareSprites(), where, false);
	};
	auto drawHardpoint = [&, this](const Hardpoint &hardpoint) -> void
	{
		const Weapon *weapon = hardpoint.GetWeapon();
		if(!weapon)
			return;
		const Drawable &sprite = weapon->HardpointSprite();
		if(!sprite.HasSprite())
			return;

		Body body(
			sprite,
			pos + zoom * facing.Rotate(hardpoint.GetPoint()),
			isUi ? Point(0., 0.) : Velocity(),
			facing + hardpoint.GetAngle(),
			zoom);
		if(body.InheritsParentSwizzle())
			body.SetSwizzle(GetSwizzle());
		drawObject(body);
	};
	auto drawDecor = [&, this](const Ship::Decor &decor) -> void
	{
		const Drawable &sprite = decor.sprite;
		if(!sprite.HasSprite())
			return;

		Body body(
			sprite,
			pos + zoom * facing.Rotate(decor.position),
			isUi ? Point(0., 0.) : Velocity(),
			facing + decor.angle,
			zoom);
		body.AddFrameOffset(decor.delay);
		if(body.InheritsParentSwizzle())
			body.SetSwizzle(GetSwizzle());
		drawObject(body);
	};
	auto drawLeaks = [&, this]() -> void
	{
		if(isUi || isDocked)
			return;
		vector<Visual> &visualsRef = visuals->get();
		for(const Ship::Leak &leak : activeLeaks)
		{
			// Leaks always "flicker" every other frame.
			if(!Random::Int(2))
				return;
			visualsRef.emplace_back(*leak.effect,
				pos + zoom * facing.Rotate(leak.location),
				isUi ? Point(0., 0.) : Velocity(),
				facing + leak.angle,
				Point(),
				1.,
				zoom);
		}
	};

	if(hasFighters)
		for(const Ship::Bay &bay : Bays())
			if(bay.side == Ship::Bay::UNDER)
				drawFighter(bay);

	drawEngineFlares(Ship::EnginePoint::UNDER);
	drawSparks(Ship::PlacementSide::UNDER);
	drawEffects(Ship::PlacementSide::UNDER);

	for(const Hardpoint &hardpoint : Weapons())
		if(hardpoint.GetSide() == Hardpoint::Side::UNDER)
			drawHardpoint(hardpoint);
	for(const Ship::Decor &decor : Decorations())
		if(decor.side == Ship::PlacementSide::UNDER)
			drawDecor(decor);
	if(isUi)
		drawObject(Body(*this, pos, Point(), facing, zoom));
	else
		drawObject(*this);
	drawLeaks();
	for(const Ship::Decor &decor : Decorations())
		if(decor.side == Ship::PlacementSide::OVER)
			drawDecor(decor);
	for(const Hardpoint &hardpoint : Weapons())
		if(hardpoint.GetSide() == Hardpoint::Side::OVER)
			drawHardpoint(hardpoint);

	drawEffects(Ship::PlacementSide::OVER);
	drawSparks(Ship::PlacementSide::OVER);
	drawEngineFlares(Ship::EnginePoint::OVER);

	if(hasFighters)
		for(const Ship::Bay &bay : Bays())
			if(bay.side == Ship::Bay::OVER && bay.ship)
				drawFighter(bay);
}



// Launch any ships that are ready to launch.
void Ship::Launch(list<shared_ptr<Ship>> &ships, vector<Visual> &visuals)
{
	// Allow carried ships to launch from a disabled ship, but not from a ship that
	// is landing, jumping, cloaked, or locked. If already destroyed (e.g. self-destructing),
	// eject any ships still docked, possibly destroying them in the process.
	bool ejecting = IsDestroyed();
	if(!ejecting && (!commands.Has(Command::DEPLOY) || zoom != 1.f || hyperspaceCount ||
			(cloak && !cache.canDeployWhileCloaked) || locked))
		return;

	for(Bay &bay : bays)
		if(bay.ship
			&& ((bay.ship->Commands().Has(Command::DEPLOY) && !Random::Int(40 + 20 * !bay.ship->cache.automaton))
			|| (ejecting && !Random::Int(6))))
		{
			// Resupply any ships launching of their own accord.
			if(!ejecting)
			{
				// Determine which of the fighter's weapons we can restock.
				auto restockable = bay.ship->GetArmament().RestockableAmmo();
				auto toRestock = map<const Outfit *, int>{};
				for(auto &&ammo : restockable)
				{
					int count = OutfitCount(ammo);
					if(count > 0)
						toRestock.emplace(ammo, count);
				}
				auto takenAmmo = TransferAmmo(toRestock, *this, *bay.ship);
				bool tookAmmo = !takenAmmo.empty();
				if(tookAmmo)
				{
					// Update the carried mass cache.
					for(auto &[outfit, count] : takenAmmo)
						carriedMass += outfit->Mass() * count;
				}

				// This ship will refuel naturally based on the carrier's fuel
				// collection, but the carrier may have some reserves to spare.
				double maxFuel = bay.ship->MaxFuel();
				if(maxFuel)
				{
					double spareFuel = levels.fuel - navigation.JumpFuel();
					if(spareFuel > 0.)
						TransferFuel(spareFuel, bay.ship.get());
					// If still low or out-of-fuel, re-stock the carrier and don't
					// launch, except if some ammo was taken (since we can fight).
					if(!tookAmmo && bay.ship->levels.fuel < .25 * maxFuel)
					{
						TransferFuel(bay.ship->levels.fuel, this);
						continue;
					}
				}
			}
			// Those being ejected may be destroyed if they are already injured.
			else if(bay.ship->HealthFraction() < Random::Real())
				bay.ship->SelfDestruct();

			ships.push_back(bay.ship);
			double maxV = bay.ship->MaxVelocity() * (1 + bay.ship->IsDestroyed());
			Point exitPoint = position + angle.Rotate(bay.point);
			// When ejected, ships depart haphazardly.
			Angle launchAngle = ejecting ? Angle(exitPoint - position) : angle + bay.facing;
			Point v = velocity + (.3 * maxV) * launchAngle.Unit() + (.2 * maxV) * Angle::Random().Unit();
			bay.ship->Place(exitPoint, v, launchAngle, false);
			bay.ship->SetSystem(currentSystem);
			bay.ship->SetParent(shared_from_this());
			bay.ship->UnmarkForRemoval();
			// Update the cached sum of carried ship masses.
			carriedMass -= bay.ship->Mass();
			// Create the desired launch effects.
			for(const Effect *effect : bay.launchEffects)
				visuals.emplace_back(*effect, exitPoint, velocity, launchAngle);

			bay.ship.reset();
		}
}



// Check if this ship is boarding another ship.
shared_ptr<Ship> Ship::Board(bool autoPlunder, bool nonDocking)
{
	if(!hasBoarded)
		return shared_ptr<Ship>();
	hasBoarded = false;

	shared_ptr<Ship> victim = GetTargetShip();
	if(CannotAct(Ship::ActionType::BOARD) || !victim || victim->IsDestroyed() || victim->GetSystem() != GetSystem())
		return shared_ptr<Ship>();

	// For a fighter or drone, "board" means "return to ship." Except when the ship is
	// explicitly of the nonDocking type.
	if(CanBeCarried() && !nonDocking)
	{
		SetTargetShip(shared_ptr<Ship>());
		if(!victim->IsDisabled() && victim->GetGovernment() == government)
			victim->Carry(shared_from_this());
		return shared_ptr<Ship>();
	}

	// Board a friendly ship, to repair or refuel it.
	if(!government->IsEnemy(victim->GetGovernment()))
	{
		SetShipToAssist(weak_ptr<Ship>());
		SetTargetShip(shared_ptr<Ship>());
		bool helped = victim->isDisabled;
		victim->levels.hull = min(max(victim->levels.hull, victim->minimumHull * 1.5), victim->MaxHull());
		victim->isDisabled = false;
		// Transfer some fuel if needed.
		if(victim->NeedsFuel() && CanRefuel(*victim))
		{
			helped = true;
			double fuelTransferred = TransferFuel(victim->JumpFuelMissing(), victim.get());
			if(fuelTransferred >= 1.)
			{
				if(isYours)
					Messages::Add({Format::Number(fuelTransferred, 0) + " fuel transferred from your "
						+ GivenName() + " to the " + victim->GivenName() + ".",
						GameData::MessageCategories().Get("normal")});
				else if(victim->IsYours())
					Messages::Add({Format::Number(fuelTransferred, 0) + " fuel transferred from the "
						+ GivenName() + " to your " + victim->GivenName() + ".",
						GameData::MessageCategories().Get("normal")});
			}
		}
		// Transfer some energy, if needed.
		if(victim->MaxEnergy() > 0 && victim->levels.energy < 200.)
		{
			helped = true;
			double toGive = max(MaxEnergy() * 0.1, victim->MaxEnergy() * 0.2);
			double energyTransferred = TransferEnergy(max(200., toGive), victim.get());
			if(energyTransferred >= 1.)
			{
				if(isYours)
					Messages::Add({Format::Number(energyTransferred, 0) + " energy transferred from your "
						+ GivenName() + " to the " + victim->GivenName() + ".",
						GameData::MessageCategories().Get("normal")});
				else if(victim->IsYours())
					Messages::Add({Format::Number(energyTransferred, 0) + " energy transferred from the "
						+ GivenName() + " to your " + victim->GivenName() + ".",
						GameData::MessageCategories().Get("normal")});
			}
		}
		if(helped)
		{
			pilotError = 120;
			victim->pilotError = 120;
		}
		return victim;
	}
	if(!victim->IsDisabled())
		return shared_ptr<Ship>();

	// If the boarding ship is the player, they will choose what to plunder.
	// Always take fuel and energy if you can.
	double fuelTransferred = victim->TransferFuel(victim->levels.fuel, this);
	if(fuelTransferred >= 1.)
	{
		if(isYours)
			Messages::Add({Format::Number(fuelTransferred, 0) + " fuel siphoned from the "
				+ victim->GivenName() + " to your " + GivenName() + ".",
				GameData::MessageCategories().Get("normal")});
		else if(victim->IsYours())
			Messages::Add({Format::Number(fuelTransferred, 0) + " fuel siphoned from your "
				+ victim->GivenName() + " to the " + GivenName() + ".",
				GameData::MessageCategories().Get("normal")});
	}
	double energyTransferred = victim->TransferEnergy(victim->levels.energy, this);
	if(energyTransferred >= 1.)
	{
		if(isYours)
			Messages::Add({Format::Number(energyTransferred, 0) + " energy siphoned from the "
				+ victim->GivenName() + " to your " + GivenName() + ".",
				GameData::MessageCategories().Get("normal")});
		else if(victim->IsYours())
			Messages::Add({Format::Number(energyTransferred, 0) + " energy siphoned from your "
				+ victim->GivenName() + " to the " + GivenName() + ".",
				GameData::MessageCategories().Get("normal")});
	}
	if(autoPlunder)
	{
		// Take any commodities that fit.
		victim->cargo.TransferAll(cargo, false);

		// Pause for two seconds before moving on.
		pilotError = 120;
	}

	// Stop targeting this ship (so you will not board it again right away).
	if(!autoPlunder || personality.Disables())
		SetTargetShip(shared_ptr<Ship>());
	return victim;
}



double Ship::BoardSelfDestructChance() const
{
	return cache.boardSelfDestruct ? cache.boardSelfDestruct : cache.selfDestruct;
}



double Ship::CaptureSelfDestructChance() const
{
	return cache.captureSelfDestruct ? cache.captureSelfDestruct : cache.selfDestruct;
}



// Scan the target, if able and commanded to. Return a ShipEvent bitmask
// giving the types of scan that succeeded.
int Ship::Scan(const PlayerInfo &player)
{
	if(!commands.Has(Command::SCAN) || CannotAct(Ship::ActionType::SCAN))
		return 0;

	shared_ptr<const Ship> target = GetTargetShip();
	if(!(target && target->IsTargetable()))
		return 0;

	// The range of a scanner is proportional to the square root of its power.
	// Because of Pythagoras, if we use square-distance, we can skip this square root.
	double cargoDistanceSquared = cache.cargoScanPower;
	double outfitDistanceSquared = cache.outfitScanPower;

	// Bail out if this ship has no scanners.
	if(!cargoDistanceSquared && !outfitDistanceSquared)
		return 0;

	double cargoSpeed = cache.cargoScanSpeed;
	if(!cargoSpeed)
		cargoSpeed = cargoDistanceSquared;

	double outfitSpeed = cache.outfitScanSpeed;
	if(!outfitSpeed)
		outfitSpeed = outfitDistanceSquared;

	// Check how close this ship is to the target it is trying to scan.
	// To normalize 1 "scan power" to reach 100 pixels, divide this square distance by 100^2, or multiply by 0.0001.
	// Because this uses distance squared, to reach 200 pixels away you need 4 "scan power".
	double distanceSquared = target->position.DistanceSquared(position) * .0001;

	// Check the target's outfit and cargo space. A larger ship takes
	// longer to scan.  There's a minimum size below which a smaller ship
	// takes the same amount of time to scan. This avoids small sizes
	// being scanned instantly, or causing a divide by zero error at sizes
	// of 0.
	// If instantly scanning very small ships is desirable, this can be removed.
	// One point of scan opacity is the equivalent of an additional ton of cargo / outfit space
	const double cargoSize = target->cache.cargoSpace + target->cache.cargoScanOpacity;
	const double outfitsSize = target->cache.baseOutfitCapacity + target->cache.outfitScanOpacity;
	double cargoDepth = max(SCAN_MIN_CARGO_SPACE, cargoSize) * SCAN_CARGO_FACTOR;
	double outfitDepth = max(SCAN_MIN_OUTFIT_SPACE, outfitsSize) * SCAN_OUTFIT_FACTOR;

	// Check if either scanner has finished scanning.
	bool startedScanning = false;
	int activeScanning = ShipEvent::NONE;
	int result = ShipEvent::NONE;
	auto doScan = [&distanceSquared, &startedScanning, &activeScanning, &result]
		(double &elapsed, double speed, double scannerRangeSquared, double depth, int event) -> void
	{
		if(elapsed >= SCAN_TIME)
			return;
		if(distanceSquared > scannerRangeSquared)
			return;

		startedScanning |= !elapsed;
		activeScanning |= event;

		// Total scan time is:
		// Proportional to e^(0.5 * (distance / range)^2),
		// which gives a gaussian relation between scan speed and distance.
		// And proportional to: depth^(2 / 3),
		// which means 8 times the cargo or outfit space takes 4 times as long to scan.
		// Therefore, scan progress each step is proportional to the reciprocals of these values.
		// This can be calculated by multiplying the exponents by -1.
		// Progress = (e^(-0.5 * (distance / range)^2))*depth^(-2 / 3).

		// Set a minimum scan range to avoid extreme values.
		const double distanceExponent = -distanceSquared / max<double>(1e-3, 2. * scannerRangeSquared);

		const double depthFactor = pow(depth, -2. / 3.);

		const double progress = exp(distanceExponent) * sqrt(speed) * depthFactor;

		// For slow scan rates, ensure maximum of 10 seconds to scan.
		if(progress <= LINEAR_RATE)
			elapsed += max(MIN_SCAN_STEPS, progress);
		// For fast scan rates, apply an exponential drop-off to prevent insta-scanning.
		else
			elapsed += SCAN_TIME - (SCAN_TIME - LINEAR_RATE) *
				exp(-(progress - LINEAR_RATE) / SCAN_TIME / SCAN_DROPOFF_EXPONENT);

		if(elapsed >= SCAN_TIME)
			result |= event;
	};
	// If multiple ships in the player's fleet are scanning a ship, stop scanning if
	// one of the escorts has already completed as scan.
	if(!isYours || player.CargoScanFraction(target) < 1.)
		doScan(cargoScan, cargoSpeed, cargoDistanceSquared, cargoDepth, ShipEvent::SCAN_CARGO);
	if(!isYours || player.OutfitScanFraction(target) < 1.)
		doScan(outfitScan, outfitSpeed, outfitDistanceSquared, outfitDepth, ShipEvent::SCAN_OUTFITS);

	// Play the scanning sound if the actor or the target is the player's ship.
	auto playScanSounds = [](const map<const Sound *, int> &sounds, const Point &position)
	{
		if(sounds.empty())
			Audio::Play(Audio::Get("scan"), position, SoundCategory::SCAN);
		else
			for(const auto &sound : sounds | views::keys)
				Audio::Play(sound, position, SoundCategory::SCAN);
	};
	if(cache.silentScans)
	{
		// No sounds.
	}
	else if(isYours || (target->isYours))
	{
		if(activeScanning & ShipEvent::SCAN_CARGO)
			playScanSounds(attributes.CargoScanSounds(), position);
		if(activeScanning & ShipEvent::SCAN_OUTFITS)
			playScanSounds(attributes.OutfitScanSounds(), position);
	}

	bool isImportant = false;
	if(target->isYours)
		isImportant = target.get() == player.Flagship() || government->FinesContents(target.get());

	if(startedScanning && isYours)
	{
		if(!target->GivenName().empty())
			Messages::Add({"Attempting to scan the " + target->Noun() + " \"" + target->GivenName() + "\".",
				GameData::MessageCategories().Get("low")});
		else
			Messages::Add({"Attempting to scan the selected " + target->Noun() + ".",
				GameData::MessageCategories().Get("low")});

		if(target->GetGovernment()->IsProvokedOnScan() && target->CanSendHail(player))
		{
			// If this ship has no name, show its model name instead.
			string tag;
			const string &gov = target->GetGovernment()->DisplayName();
			if(!target->GivenName().empty())
				tag = gov + " " + target->Noun() + " \"" + target->GivenName() + "\": ";
			else
				tag = target->DisplayModelName() + " (" + gov + "): ";
			Messages::Add({tag + "Please refrain from scanning us or we will be forced to take action.",
				GameData::MessageCategories().Get("high")});
		}
	}
	else if(startedScanning && target->isYours && isImportant)
		Messages::Add({"The " + government->DisplayName() + " " + Noun() + " \""
			+ GivenName() + "\" is attempting to scan your ship \"" + target->GivenName() + "\".",
			GameData::MessageCategories().Get("low")});

	if(target->isYours && !isYours && isImportant)
	{
		if(result & ShipEvent::SCAN_CARGO)
			Messages::Add({"The " + government->DisplayName() + " " + Noun() + " \""
				+ GivenName() + "\" completed its cargo scan of your ship \"" + target->GivenName() + "\".",
				GameData::MessageCategories().Get("normal")});
		if(result & ShipEvent::SCAN_OUTFITS)
			Messages::Add({"The " + government->DisplayName() + " " + Noun() + " \""
				+ GivenName() + "\" completed its outfit scan of your ship \"" + target->GivenName()
				+ (target->cache.inscrutable ? "\" with no useful results." : "\"."),
				GameData::MessageCategories().Get("normal")});
	}

	// Some governments are provoked when a scan is completed on one of their ships.
	const Government *gov = target->GetGovernment();
	if(result && gov && gov->IsProvokedOnScan() && !gov->IsEnemy(government)
			&& (target->ShieldFraction() < .9 || target->HullFraction() < .9 || !target->GetPersonality().IsForbearing())
			&& !target->GetPersonality().IsPacifist())
		result |= ShipEvent::PROVOKE;

	return result;
}



// Find out what fraction of the scan is complete.
double Ship::CargoScanFraction() const
{
	return cargoScan / SCAN_TIME;
}



double Ship::OutfitScanFraction() const
{
	return outfitScan / SCAN_TIME;
}



// Fire any primary or secondary weapons that are ready to fire. Determines
// if any special weapons (e.g. anti-missile, tractor beam) are ready to fire.
// The firing of special weapons is handled separately.
void Ship::Fire(vector<Projectile> &projectiles, vector<Visual> &visuals, vector<int> *emptySoundsTimer)
{
	isInSystem = true;
	forget = 0;

	// A ship that is about to die creates a special single-turn "projectile"
	// representing its death explosion.
	if(IsDestroyed() && explosionWeapon && explosionEffects.has_value()
			&& explosionCount == explosionEffects->TotalWeight())
		projectiles.emplace_back(position, angle, explosionWeapon);

	if(CannotAct(Ship::ActionType::FIRE))
		return;

	antiMissileRange = 0.;
	tractorBeamRange = 0.;
	tractorFlotsam.clear();

	double jamChance = CalculateJamChance(levels.scrambling);

	const vector<Hardpoint> &hardpoints = armament.Get();
	for(unsigned i = 0; i < hardpoints.size(); ++i)
	{
		const Weapon *weapon = hardpoints[i].GetWeapon();
		if(!weapon)
			continue;
		CanFireResult canFire = CanFire(weapon);
		if(canFire == CanFireResult::CAN_FIRE)
		{
			if(weapon->AntiMissile())
				antiMissileRange = max(antiMissileRange, weapon->Velocity() + weaponRadius);
			else if(weapon->TractorBeam())
				tractorBeamRange = max(tractorBeamRange, weapon->Velocity() + weaponRadius);
			else if(firingCommands.HasFire(i))
			{
				armament.Fire(i, *this, projectiles, visuals, Random::Real() < jamChance);
				if(cloak)
				{
					double cloakingFiring = cache.cloakedFiring;
					// Any negative value means shooting does not decloak.
					if(cloakingFiring > 0)
						cloak -= cloakingFiring;
				}
			}
		}
		else if(emptySoundsTimer && !(*emptySoundsTimer)[i]
			&& (canFire == CanFireResult::NO_AMMO || canFire == CanFireResult::NO_FUEL)
			&& firingCommands.HasFire(i) && hardpoints[i].IsReady())
		{
			Audio::Play(weapon->EmptySound(), SoundCategory::WEAPON);
			(*emptySoundsTimer)[i] = weapon->Reload();
		}
	}

	armament.Step(*this);
}



bool Ship::HasAntiMissile() const
{
	return antiMissileRange;
}



bool Ship::HasTractorBeam() const
{
	return tractorBeamRange;
}



// Fire an anti-missile.
bool Ship::FireAntiMissile(const Projectile &projectile, vector<Visual> &visuals)
{
	if(projectile.Position().Distance(position) > antiMissileRange)
		return false;
	if(CannotAct(Ship::ActionType::FIRE))
		return false;

	double jamChance = CalculateJamChance(levels.scrambling);

	const vector<Hardpoint> &hardpoints = armament.Get();
	for(unsigned i = 0; i < hardpoints.size(); ++i)
	{
		const Weapon *weapon = hardpoints[i].GetWeapon();
		if(!weapon)
			continue;
		if(CanFire(weapon) == CanFireResult::CAN_FIRE)
			if(armament.FireAntiMissile(i, *this, projectile, visuals, Random::Real() < jamChance))
				return true;
	}

	return false;
}



// Fire tractor beams at the given flotsam. Returns a Point representing the net
// pull on the flotsam from this ship's tractor beams.
Point Ship::FireTractorBeam(const Flotsam &flotsam, vector<Visual> &visuals)
{
	Point pullVector;
	if(flotsam.Position().Distance(position) > tractorBeamRange)
		return pullVector;
	if(CannotAct(ActionType::FIRE))
		return pullVector;
	// Don't waste energy on flotsam that you can't pick up.
	if(!CanPickUp(flotsam))
		return pullVector;
	if(IsYours())
	{
		const auto flotsamSetting = Preferences::GetFlotsamCollection();
		if(flotsamSetting == Preferences::FlotsamCollection::OFF)
			return pullVector;
		if(!GetParent() && flotsamSetting == Preferences::FlotsamCollection::ESCORT)
			return pullVector;
		if(GetParent() && flotsamSetting == Preferences::FlotsamCollection::FLAGSHIP)
			return pullVector;
	}

	double jamChance = CalculateJamChance(levels.scrambling);

	bool opportunisticEscorts = !Preferences::Has(Preferences::TURRETS_FOCUS_FIRE);
	const vector<Hardpoint> &hardpoints = armament.Get();
	for(unsigned i = 0; i < hardpoints.size(); ++i)
	{
		const Weapon *weapon = hardpoints[i].GetWeapon();
		if(!weapon)
			continue;
		if(CanFire(weapon) == CanFireResult::CAN_FIRE)
			if(armament.FireTractorBeam(i, *this, flotsam, visuals, Random::Real() < jamChance))
			{
				Point hardpointPos = Position() + Zoom() * Facing().Rotate(hardpoints[i].GetPoint());
				// Tractor beams apply a gravitational force on flotsam, meaning that the mass of
				// the flotsam does not influence the pull strength.
				pullVector += (hardpointPos - flotsam.Position()).Unit() * weapon->TractorBeam();
				// Remember that this flotsam is being pulled by a tractor beam so that this ship
				// doesn't try to manually collect it.
				tractorFlotsam.insert(&flotsam);
				// If this ship is opportunistic, then only fire one tractor beam at each flotsam.
				if(personality.IsOpportunistic() || (isYours && opportunisticEscorts))
					break;
			}
	}
	return pullVector;
}



const System *Ship::GetSystem() const
{
	return currentSystem;
}



const System *Ship::GetActualSystem() const
{
	auto p = GetParent();
	return currentSystem ? currentSystem : (p ? p->GetSystem() : nullptr);
}



// If the ship is landed, get the planet it has landed on.
const Planet *Ship::GetPlanet() const
{
	return zoom ? nullptr : landingPlanet;
}



bool Ship::IsCapturable() const
{
	return isCapturable;
}



bool Ship::IsTargetable() const
{
	return (zoom == 1.f && !explosionRate && !forget && !isInvisible && !IsCloaked()
		&& levels.hull >= 0. && GetHyperspaceFraction() < .7);
}



bool Ship::IsOverheated() const
{
	return isOverheated;
}



bool Ship::IsIonized() const
{
	if(!levels.ionization)
		return false;

	// A ship can only be fully ionized if its engines or weapons require energy.
	bool usesEnergy = RequiresMovementEnergy()
		|| ranges::any_of(outfits, [](const auto &it) -> bool {
			const Weapon *weapon = it.first->GetWeapon().get();
			return weapon && weapon->FiringEnergy() > 0.;
		});

	return usesEnergy ? levels.ionization > levels.energy : false;
}



bool Ship::IsDisabled() const
{
	if(!isDisabled)
		return false;

	bool needsCrew = RequiredCrew() != 0;
	return (levels.hull < minimumHull || (!crew && needsCrew));
}



bool Ship::IsBoarding() const
{
	return isBoarding;
}



bool Ship::IsLanding() const
{
	return landingPlanet;
}



bool Ship::IsFleeing() const
{
	return isFleeing;
}



// Check if this ship is currently able to begin landing on its target.
bool Ship::CanLand() const
{
	if(!GetTargetStellar() || !GetTargetStellar()->GetPlanet() || isDisabled || IsDestroyed())
		return false;

	if(!GetTargetStellar()->GetPlanet()->CanLand(*this))
		return false;

	if(commands.Has(Command::WAIT))
		return false;

	Point distance = GetTargetStellar()->Position() - position;
	double speed = velocity.Length();

	return (speed < 1. && distance.Length() < GetTargetStellar()->Radius());
}



bool Ship::CannotAct(ActionType actionType) const
{
	// Ships which are taking off, landing, entering or exiting hyperspace,
	// or are experiencing piloting errors due to low crew can't engage in
	// any action.
	if(zoom != 1.f || hyperspaceCount || pilotError)
		return true;
	// Ships with crew can communicate while disabled, but other action types
	// aren't possible while disabled.
	if(actionType == ActionType::COMMUNICATION)
	{
		if(!Crew())
			return true;
	}
	// Disabled ships can only communicate.
	else if(isDisabled)
		return true;
	// Locked ships can still use their afterburner for movement,
	// talk to the player to explain why they can't repair them,
	// and board for the purpose of fighters docking with a carrier.
	else if(locked && actionType != ActionType::AFTERBURNER && actionType != ActionType::BOARD)
		return true;
	// Fully uncloaked ships can take actions.
	if(!cloak)
		return false;
	bool canActCloaked = false;
	switch(actionType)
	{
		case ActionType::AFTERBURNER:
			canActCloaked = cache.canAfterburnerWhileCloaked;
			break;
		case ActionType::BOARD:
			canActCloaked = cache.canBoardWhileCloaked;
			break;
		case ActionType::COMMUNICATION:
			canActCloaked = cache.canCommunicateWhileCloaked;
			break;
		case ActionType::FIRE:
			canActCloaked = cache.canFireWhileCloaked;
			break;
		case ActionType::PICKUP:
			canActCloaked = cache.canPickupWhileCloaked;
			break;
		case ActionType::SCAN:
			canActCloaked = cache.canScanWhileCloaked;
			break;
	}
	return !canActCloaked;
}



double Ship::Cloaking() const
{
	return isInvisible ? 1. : cloak;
}



bool Ship::IsEnteringHyperspace() const
{
	return hyperspaceSystem;
}



bool Ship::IsHyperspacing() const
{
	return hyperspaceCount;
}



double Ship::GetHyperspaceFraction() const
{
	return static_cast<double>(hyperspaceCount) / hyperspaceTravelFrames;
}



// Check if this ship is hyperspacing, specifically via a jump drive.
bool Ship::IsUsingJumpDrive() const
{
	return (hyperspaceSystem || hyperspaceCount) && isUsingJumpDrive;
}



double Ship::FuelUsedForHyperspacing() const
{
	if(!IsEnteringHyperspace())
		return 0.;
	return hyperspaceFuelCost * hyperspaceCount / hyperspaceTravelFrames;
}



// Check if this ship is allowed to land on this planet, accounting for its personality.
bool Ship::IsRestrictedFrom(const Planet &planet) const
{
	// The player's ships have no travel restrictions.
	if(isYours || !government)
		return false;

	bool restrictedByGov = government->IsRestrictedFrom(planet);
	// Special ships (such as NPCs) are unrestricted by default and must be explicitly restricted
	// by their government's travel restrictions in order to follow them.
	if(isSpecial)
		return personality.IsRestricted() && restrictedByGov;
	return !personality.IsUnrestricted() && restrictedByGov;
}



// Check if this ship is allowed to enter this system, accounting for its personality.
bool Ship::IsRestrictedFrom(const System &system) const
{
	// The player's ships have no travel restrictions.
	if(isYours || !government)
		return false;

	bool restrictedByGov = government->IsRestrictedFrom(system);
	// Special ships (such as NPCs) are unrestricted by default and must be explicitly restricted
	// by their government's travel restrictions in order to follow them.
	if(isSpecial)
		return personality.IsRestricted() && restrictedByGov;
	return !personality.IsUnrestricted() && restrictedByGov;
}



// Check if this ship is currently able to enter hyperspace to its target.
bool Ship::IsReadyToJump(bool waitingIsReady) const
{
	// Ships can't jump while waiting for someone else, carried, or if already jumping.
	if(IsDisabled() || (!waitingIsReady && commands.Has(Command::WAIT))
			|| hyperspaceCount || !targetSystem || !currentSystem)
		return false;

	// Check if the target system is valid and there is enough fuel to jump.
	ShipJumpNavigation::TravelDetails jumpUsed = navigation.GetCheapestJump(targetSystem);
	double fuelCost = jumpUsed.fuelCost;
	if(!fuelCost || levels.fuel < fuelCost)
		return false;

	Point direction = targetSystem->Position() - currentSystem->Position();
	bool isJump = (jumpUsed.type == JumpType::JUMP_DRIVE);
	double scramThreshold = navigation.ScramThreshold();

	// If the system has a departure distance the ship is only allowed to leave the system
	// if it is beyond this distance.
	double departure = isJump ?
		currentSystem->JumpDepartureDistance() * currentSystem->JumpDepartureDistance()
		: currentSystem->HyperDepartureDistance() * currentSystem->HyperDepartureDistance();
	if(position.LengthSquared() <= departure)
		return false;


	// The ship can only enter hyperspace if it is traveling slowly enough
	// and pointed in the right direction.
	if(!isJump && scramThreshold)
	{
		const double deviation = fabs(direction.Unit().Cross(velocity));
		if(deviation > scramThreshold)
			return false;
	}
	else if(velocity.Length() > max(navigation.JumpSpeedThreshold(), VELOCITY_ZERO))
		return false;

	if(!isJump)
	{
		// Figure out if we're within one turn step of facing this system.
		const bool left = direction.Cross(angle.Unit()) < 0.;
		const Angle turned = angle + TurnRate() * (left - !left);
		const bool stillLeft = direction.Cross(turned.Unit()) < 0.;

		if(left == stillLeft && turned != Angle(direction))
			return false;
	}

	return true;
}



// Get this ship's custom swizzle.
const Swizzle *Ship::CustomSwizzle() const
{
	return customSwizzle;
}



// Check if the ship is thrusting. If so, the engine sound should be played.
bool Ship::IsThrusting() const
{
	return isThrusting;
}



bool Ship::IsReversing() const
{
	return isReversing;
}



bool Ship::IsSteering() const
{
	return isSteering;
}



double Ship::SteeringDirection() const
{
	return steeringDirection;
}



// Get the points from which engine flares should be drawn.
const vector<Ship::EnginePoint> &Ship::EnginePoints() const
{
	return enginePoints;
}



const vector<Ship::EnginePoint> &Ship::ReverseEnginePoints() const
{
	return reverseEnginePoints;
}



const vector<Ship::EnginePoint> &Ship::SteeringEnginePoints() const
{
	return steeringEnginePoints;
}



const vector<Ship::Decor> &Ship::Decorations() const
{
	return decorations;
}



// Reduce a ship's hull to low enough to disable it. This is so a ship can be
// created as a derelict.
void Ship::Disable()
{
	levels.shields = 0.;
	levels.hull = min(levels.hull, .5 * minimumHull);
	isDisabled = true;
}



// Mark a ship as destroyed.
void Ship::Destroy()
{
	levels.hull = -1.;
	unhandledEvents.emplace_back(nullptr, shared_from_this(), ShipEvent::DESTROY);
}



// Trigger the death of this ship.
void Ship::SelfDestruct()
{
	Destroy();
	explosionRate = 1024;
}



void Ship::Restore()
{
	levels.hull = 0.;
	explosionCount = 0;
	explosionRate = 0;
	UnmarkForRemoval();
	Recharge();
}



bool Ship::IsDamaged() const
{
	// Account for ships with no shields when determining if they're damaged.
	return (MaxShields() != 0 && ShieldFraction() != 1.) || HullFraction() != 1.;
}



// Recharge and repair this ship (e.g. because it has landed).
void Ship::Recharge(int rechargeType, bool hireCrew)
{
	if(IsDestroyed())
		return;

	if(hireCrew)
		crew = min(max(crew, RequiredCrew()), cache.bunks);
	pilotError = 0;
	pilotOkay = 0;

	if((rechargeType & Port::RechargeType::Shields) || cache.shieldRegenRate)
		levels.shields = MaxShields();
	if((rechargeType & Port::RechargeType::Hull) || cache.hullRepairRate)
		levels.hull = MaxHull();
	if((rechargeType & Port::RechargeType::Energy) || cache.energyGeneration)
		levels.energy = MaxEnergy();
	if((rechargeType & Port::RechargeType::Fuel) || cache.fuelGeneration)
		levels.fuel = MaxFuel();

	lastHitBy = nullptr;
	levels.heat = IdleHeat();
	ClearStatusEffects();
	for(RepairOutfit &repairs : shieldRepairOutfits | views::values)
		repairs.currentDelay = 0;
	for(RepairOutfit &repairs : hullRepairOutfits | views::values)
		repairs.currentDelay = 0;
	disabledRecoveryCounter = 0;
}



bool Ship::CanRefuel(const Ship &other) const
{
	return (levels.fuel - navigation.JumpFuel(targetSystem) >= other.JumpFuelMissing());
}



bool Ship::CanGiveEnergy(const Ship &other) const
{
	double energyCap = other.MaxEnergy();
	double toGive = min(energyCap, max(200., energyCap * 0.2));
	return levels.energy >= 2. * toGive;
}



double Ship::TransferFuel(double amount, Ship *to)
{
	// Do not give more fuel than the ship's current fuel reserves.
	amount = min(levels.fuel, amount);
	if(to)
	{
		amount = min(to->MaxFuel() - to->levels.fuel, amount);
		if(amount <= 0.)
			return 0.;
		to->levels.fuel += amount;
	}
	levels.fuel -= amount;
	return amount;
}



double Ship::TransferEnergy(double amount, Ship *to)
{
	// Do not give more energy than the ship's current energy reserves.
	amount = min(levels.energy, amount);
	if(to)
	{
		amount = min(to->MaxEnergy() - to->levels.energy, amount);
		if(amount <= 0.)
			return 0.;
		to->levels.energy += amount;
	}
	levels.energy -= amount;
	return amount;
}



// Convert this ship from one government to another, as a result of boarding
// actions (if the player is capturing) or player death (poor decision-making).
// Returns the number of crew transferred from the capturer.
int Ship::WasCaptured(const shared_ptr<Ship> &capturer)
{
	// Repair up to the point where this ship is just barely not disabled.
	levels.hull = min(max(levels.hull, minimumHull * 1.5), MaxHull());
	isDisabled = false;

	// A ship's computers will lock if accessed by an unauthorized source.
	if(!neverLocked && GameData::GetGamerules().LockOnCapture())
		locked = true;

	// Set the new government.
	government = capturer->GetGovernment();
	ResetConfusion();

	// Transfer some crew over. Only transfer the bare minimum unless even that
	// is not possible, in which case, share evenly.
	int totalRequired = capturer->RequiredCrew() + RequiredCrew();
	int transfer = RequiredCrew() - crew;
	if(transfer > 0)
	{
		if(totalRequired > capturer->Crew() + crew)
			transfer = max(crew ? 0 : 1, (capturer->Crew() * transfer) / totalRequired);
		capturer->AddCrew(-transfer);
		AddCrew(transfer);
	}

	// Clear this ship's previous targets.
	ClearTargetsAndOrders();
	// Set the capturer as this ship's parent.
	SetParent(capturer);

	// This ship behaves like its new parent does.
	isSpecial = capturer->isSpecial;
	isYours = capturer->isYours;
	personality = capturer->personality;

	// Fighters should flee a disabled ship, but if the player manages to capture
	// the ship before they flee, the fighters are captured, too.
	for(const Bay &bay : bays)
		if(bay.ship)
			bay.ship->WasCaptured(capturer);
	// If a flagship is captured, its escorts become independent.
	for(const auto &it : escorts)
	{
		shared_ptr<Ship> escort = it.lock();
		if(escort)
			escort->parent.reset();
	}
	// This ship should not care about its now-unallied escorts.
	escorts.clear();

	return transfer;
}



// Clear all orders and targets this ship has (after capture or transfer of control).
void Ship::ClearTargetsAndOrders()
{
	commands.Clear();
	firingCommands.Clear();
	SetTargetShip(shared_ptr<Ship>());
	SetTargetStellar(nullptr);
	SetTargetSystem(nullptr);
	shipToAssist.reset();
	targetAsteroid.reset();
	targetFlotsam.reset();
	hyperspaceSystem = nullptr;
	landingPlanet = nullptr;
}



list<ShipEvent> &Ship::HandleEvents()
{
	return unhandledEvents;
}



// Returns the remaining damage timer, for the damage overlay.
int Ship::DamageOverlayTimer() const
{
	return damageOverlayTimer;
}



const ShipJumpNavigation &Ship::JumpNavigation() const
{
	return navigation;
}



int Ship::JumpsRemaining(bool followParent) const
{
	// Make sure this ship has some sort of hyperdrive, and if so return how
	// many jumps it can make.
	double jumpFuel = 0.;
	if(!targetSystem && followParent)
	{
		// If this ship has no destination, the parent's substitutes for it,
		// but only if the location is reachable.
		auto p = GetParent();
		if(p)
			jumpFuel = navigation.JumpFuel(p->GetTargetSystem());
	}
	if(!jumpFuel)
		jumpFuel = navigation.JumpFuel(targetSystem);
	return jumpFuel ? levels.fuel / jumpFuel : 0.;
}



bool Ship::NeedsFuel(bool followParent) const
{
	double jumpFuel = 0.;
	if(!targetSystem && followParent)
	{
		// If this ship has no destination, the parent's substitutes for it,
		// but only if the location is reachable.
		auto p = GetParent();
		if(p)
			jumpFuel = navigation.JumpFuel(p->GetTargetSystem());
	}
	if(!jumpFuel)
		jumpFuel = navigation.JumpFuel(targetSystem);
	return (levels.fuel < jumpFuel) && (MaxFuel() >= jumpFuel);
}



bool Ship::NeedsEnergy() const
{
	// If this ship doesn't have a system, then it isn't even spawned in, so it
	// doesn't need energy.
	if(!currentSystem)
		return false;

	// Ships that don't need energy to move shouldn't ask for energy.
	if(!RequiresMovementEnergy())
		return false;

	// If movement itself produces energy, the ship doesn't need energy.
	ResourceLevels available = AvailableResources();
	bool inertialess = InertialessMovement();
	if(inertialess && cache.inertialessFlightCost.energy < 0. && available.FractionalUsage(cache.inertialessFlightCost))
		return false;
	if(!inertialess && ((cache.thrustCost.energy < 0. && available.FractionalUsage(cache.thrustCost))
			|| (cache.reverseThrustCost.energy < 0. && available.FractionalUsage(cache.reverseThrustCost))))
		return false;
	if((cache.turnCost.energy < 0. && available.FractionalUsage(cache.turnCost))
			|| (cache.afterburnerThrustCost.energy < 0. && available.CanExpend(cache.afterburnerThrustCost)))
		return false;

	// If a ship has no energy capacity or no room for more energy, it does not need energy.
	double capacity = MaxEnergy();
	if(!capacity || levels.energy >= capacity)
		return false;

	// If this ship has even a small amount of energy in reserves, it does not need energy.
	// Since engines can use fractional thrust/turn, even a small unit of energy can still have use.
	// Using an epsilon of 1/2^8.
	if(levels.energy > 0.00390625)
		return false;

	// If a ship has energy capacity but is low on energy, check to see if it is capable
	// of generating its own energy.
	// Just check standard energy generation first for simplicity. If gaining any energy at all from
	// energy generation, the ship doesn't need energy.
	double generation = cache.energyGeneration - cache.energyConsumption;
	if(generation > 0.)
		return false;

	// A ship may be gaining energy from other sources.
	double solarCollection = cache.solarCollection;
	double fuelEnergy = cache.fuelEnergy;
	if(!solarCollection && !fuelEnergy)
		return true;
	// If other energy sources are available, check how much energy the ship is getting from them.
	System::SolarGeneration solar = currentSystem->GetSolarGeneration(position,
		cache.ramscoop, solarCollection, cache.solarHeat);
	generation += solar.energy;
	// "fuel energy" only provides energy if there is fuel present to burn.
	// Due to fuel consumption not being fractional, a ship could theoretically have high fuel energy
	// and fuel consumption such that it can only generate a large amount of energy on certain
	// frames after gaining enough fuel. Such a ship might not technically need energy since it
	// will eventually get it at some later frame, but this is also such an absurd scenario that
	// it's not worth checking for, and would be better addressed by making fuel consumption
	// fractional.
	if(fuelEnergy && cache.fuelConsumption <= levels.fuel + solar.fuel + cache.fuelGeneration)
		generation += fuelEnergy;
	// Consider a ship disabled if it is gaining less than 1 energy per second.
	// This accounts for ships that may be relying upon solar panels for energy, but are so far
	// from the system center that the solar panel gains are negligible.
	return generation < 0.016;
}



double Ship::JumpFuelMissing() const
{
	// Used for smart refueling: transfer only as much as really needed
	// includes checking if fuel cap is high enough at all
	double jumpFuel = navigation.JumpFuel(targetSystem);
	if(!jumpFuel || levels.fuel > jumpFuel || jumpFuel > MaxFuel())
		return 0.;

	return jumpFuel - levels.fuel;
}



// Get the heat level at idle.
double Ship::IdleHeat() const
{
	// This ship's cooling ability:
	double coolingEfficiency = CoolingEfficiency();
	double cooling = coolingEfficiency * cache.cooling;
	double activeCooling = coolingEfficiency * cache.activeCooling;

	// Idle heat is the heat level where:
	// heat = heat - heat * diss + heatGen - cool - activeCool * heat / maxHeat
	// heat = heat - heat * (diss + activeCool / maxHeat) + (heatGen - cool)
	// heat * (diss + activeCool / maxHeat) = (heatGen - cool)
	double production = max(0., cache.heatGeneration - cooling);
	double dissipation = HeatDissipation() + activeCooling / MaxHeat();
	if(!dissipation)
		return production ? numeric_limits<double>::max() : 0;
	return production / dissipation;
}



// Get the maximum heat level, in heat units (not temperature).
double Ship::MaxHeat() const
{
	return MAXIMUM_TEMPERATURE * (cargo.Used() + attributes.Mass() + cache.heatCapacity);
}



bool Ship::IsCloaked() const
{
	return Cloaking() == 1.;
}



void Ship::SetCloaked()
{
	if(!isDisabled && CloakingSpeed() > 0. && !cloakDisruption
			&& AvailableResources().CanExpend(cache.cloakCost))
		cloak = 1.;
}



double Ship::CloakingSpeed() const
{
	if(cache.cloakByMass)
		return cache.cloak + cache.cloakByMass * 1000. / Mass();
	return cache.cloak;
}



bool Ship::Phases(Projectile &projectile) const
{
	// No Phasing if we are not cloaked, or not having cloak phasing.
	double cloakPhasing = cache.cloakPhasing;
	if(!IsCloaked() || !cloakPhasing)
		return false;

	// Check for full phasing first, to avoid more expensive lookups.
	if(cloakPhasing >= 1. || projectile.Phases(*this))
		return true;

	// Perform the most expensive checks last.
	// If multiple ships with partial phasing are stacked on top of each other, then the chance of collision increases
	// significantly, because each ship in the firing-line resets the SetPhase of the previous one. But such stacks
	// are rare, so we are not going to do anything special for this.
	if(cloakPhasing >= Random::Real())
	{
		projectile.SetPhases(this);
		return true;
	}

	return false;
}



double Ship::CoolingEfficiency() const
{
	return cache.coolingInefficiency;
}



int Ship::Crew() const
{
	return crew;
}



// Calculate the drag on this ship. The drag can be no greater than the mass.
double Ship::Drag() const
{
	double drag = cache.drag / cache.dragReduction;
	double mass = InertialMass();
	return drag >= mass ? mass : drag;
}



int Ship::FleetCost() const
{
	Gamerules::FleetSizeLimitation behavior = GameData::GetGamerules().GetFleetSizeLimitation();
	if(behavior == Gamerules::FleetSizeLimitation::NONE)
		return 0;
	if(behavior == Gamerules::FleetSizeLimitation::SHIP_CAP)
		return !canBeCarried;
	if(behavior == Gamerules::FleetSizeLimitation::CREW_CAP)
	{
		if(canBeCarried)
			return 0;
		// Only the base crew counts toward the fleet capacity, as otherwise installing turrets
		// could cause a ship to go over the fleet capacity.
		int crewEquivalent = baseAttributes.Get("crew equivalent");
		if(cache.onlyUseCrewEquiv)
			return crewEquivalent;
		int mandatory = baseAttributes.Get("mandatory crew");
		int required = cache.automaton ? 0 : baseAttributes.Get("required crew");
		return required + mandatory + crewEquivalent;
	}
	return administrativeCost.value_or(!canBeCarried);
}



// Calculate the drag force that this ship experiences. The drag force is the drag
// divided by the mass, up to a value of 1.
double Ship::DragForce() const
{
	double drag = cache.drag / cache.dragReduction;
	double mass = InertialMass();
	return drag >= mass ? 1. : drag / mass;
}



int Ship::RequiredCrew() const
{
	// Mandatory crew cannot be replaced by automation.
	int mandatory = cache.mandatoryCrew;
	if(cache.automaton)
		return mandatory;

	// Drones do not need crew, but all other ships need at least one.
	return max(1, cache.requiredCrew) + mandatory;
}



int Ship::CrewValue() const
{
	int crewEquivalent = cache.crewEquiv;
	if(cache.onlyUseCrewEquiv)
		return crewEquivalent;
	return max(Crew(), RequiredCrew()) + crewEquivalent;
}



void Ship::AddCrew(int count)
{
	crew = min(crew + count, cache.bunks);
}



// Check if this is a ship that can be used as a flagship.
bool Ship::CanBeFlagship() const
{
	return !cache.automaton && Crew() && !IsDisabled() && !locked;
}



// Get this ship's combat width. Combat width determines how many
// crew are involved in a single round of boarding combat.
int Ship::CombatWidth() const
{
	std::optional<double> widthMultiplier = GameData::GetGamerules().BaseCombatWidth();
	if(widthMultiplier.has_value())
		return attributes.Get("bunks") * *widthMultiplier;
	else
		return numeric_limits<int>::max();
}



// Do not apply any modifiers to combat width if that gamerule is disabled.
int Ship::AttackingWidth() const
{
	if(GameData::GetGamerules().BaseCombatWidth().has_value())
		return attributes.Get("width attacking");
	else
		return 0;
}



int Ship::DefendingWidth() const
{
	if(GameData::GetGamerules().BaseCombatWidth().has_value())
		return attributes.Get("width defending");
	else
		return 0;
}



double Ship::Mass() const
{
	return carriedMass + cargo.Used() + attributes.Mass();
}



// Account for inertia reduction, which affects movement but has no effect on the ship's heat capacity.
double Ship::InertialMass() const
{
	return Mass() / cache.inertiaReduction;
}



double Ship::TurnRate() const
{
	return cache.turn / InertialMass() * cache.turnMult;
}



double Ship::MaxVelocity(bool withAfterburner) const
{
	// v * drag / mass == thrust / mass
	// v * drag == thrust
	// v = thrust / drag
	double thrust = InertialessMovement() ? cache.inertialessThrust : cache.thrust;
	double afterburnerThrust = cache.afterburnerThrust;
	return (thrust ? thrust + afterburnerThrust * withAfterburner : afterburnerThrust) / Drag();
}



double Ship::MaxReverseVelocity() const
{
	// A ship with inertialess movement can't move in reverse.
	return InertialessMovement() ? 0. : cache.reverseThrust / Drag();
}



double Ship::Acceleration() const
{
	double thrust = InertialessMovement() ? cache.inertialessThrust : cache.thrust;
	return (thrust ? thrust : cache.afterburnerThrust) / InertialMass() * cache.accelerationMult;
}



double Ship::ReverseAcceleration() const
{
	// Although inertialess ships can't move in reverse, return the braking
	// acceleration so that AI treats reverse inertialess movement similar to having
	// reverse thrusters.
	double thrust = InertialessMovement() ? cache.inertialessBraking : cache.reverseThrust;
	return thrust / InertialMass() * cache.accelerationMult;
}



double Ship::ReverseThrust() const
{
	// Although inertialess ships can't move in reverse, return the braking
	// speed so that AI treats reverse inertialess movement similar to having
	// reverse thrusters.
	return InertialessMovement() ? cache.inertialessBraking : cache.reverseThrust;
}



double Ship::CrewErrorRate() const
{
	// If RequiredCrew() is 0, the ratio is either inf or nan, which should return 1.
	return min(1., static_cast<double>(Crew()) / RequiredCrew());
}



double Ship::SlownessModifier() const
{
	return levels.slowness ? 1. / (1. + levels.slowness * .05) : 1.;
}



bool Ship::InertialessMovement() const
{
	return cache.inertialessThrust;
}



double Ship::InertialessThrottle() const
{
	return inertialessThrottle;
}



double Ship::InertialessThrottleStep(bool isBraking) const
{
	return (isBraking ? -ReverseAcceleration() : Acceleration()) / MaxVelocity();
}



double Ship::ThrustHeldFraction(Ship::ThrustKind kind) const
{
	constexpr double THRUST_HELD_FRAMES_RECIP = 1. / MAX_THRUST_HELD_FRAMES;
	return ThrustHeldFrames(kind) * THRUST_HELD_FRAMES_RECIP;
}



uint8_t Ship::ThrustHeldFrames(Ship::ThrustKind kind) const
{
	return thrustHeldFrames[static_cast<size_t>(kind)];
}



// Apply a force to this ship, accelerating it. This might be from a weapon
// impact, or from firing a weapon, for example.
void Ship::ApplyForce(const Point &force, bool gravitational)
{
	if(cache.immovable)
		return;

	// Gravitational forces treat all ships as if they have a mass of 400.
	// This prevents gravitational hit force values from needing to be extremely
	// small in order to have a reasonable effect.
	double currentMass = gravitational ? 400. : InertialMass();
	if(!currentMass)
		return;

	acceleration += force / currentMass;
}



bool Ship::HasBays() const
{
	return !bays.empty();
}



// Check how many bays are not occupied at present. This does not check whether
// one of your escorts plans to use that bay.
int Ship::BaysFree(const string &category) const
{
	int count = 0;
	for(const Bay &bay : bays)
		count += (bay.category == category) && !bay.ship;
	return count;
}



// Check how many bays this ship has of a given category.
int Ship::BaysTotal(const string &category) const
{
	int count = 0;
	for(const Bay &bay : bays)
		count += (bay.category == category);
	return count;
}



// Check if this ship has a bay free for the given ship, and the bay is
// not reserved for one of its existing escorts.
bool Ship::CanCarry(const Ship &ship) const
{
	if(!HasBays() || !ship.CanBeCarried() || (IsYours() && !ship.IsYours()) || locked)
		return false;
	// Check only for the category that we are interested in.
	const string &category = ship.attributes.Category();

	int free = BaysTotal(category);
	if(!free)
		return false;

	for(const auto &it : escorts)
	{
		shared_ptr<Ship> escort = it.lock();
		if(!escort)
			continue;
		if(escort.get() == &ship)
			break;
		if(escort->attributes.Category() == category && !escort->IsDestroyed() &&
				(!IsYours() || (IsYours() && escort->IsYours())))
			--free;
		if(!free)
			break;
	}
	return (free > 0);
}



bool Ship::CanBeCarried() const
{
	return canBeCarried;
}



bool Ship::Carry(const shared_ptr<Ship> &ship)
{
	if(!ship || !ship->CanBeCarried() || ship->IsDisabled())
		return false;

	// Check only for the category that we are interested in.
	const string &category = ship->attributes.Category();

	// NPC ships should always transfer cargo. Player ships should only
	// transfer cargo if they set the AI preference.
	const bool shouldTransferCargo = !IsYours() || Preferences::Has(Preferences::FIGHTERS_TRANSFER_CARGO);

	for(Bay &bay : bays)
		if((bay.category == category) && !bay.ship)
		{
			bay.ship = ship;
			ship->SetSystem(nullptr);
			ship->SetPlanet(nullptr);
			ship->SetTargetSystem(nullptr);
			ship->SetTargetStellar(nullptr);
			ship->SetParent(shared_from_this());
			ship->isThrusting = false;
			ship->isReversing = false;
			ship->isSteering = false;
			ship->inertialessThrottle = 0.;
			ship->commands.Clear();

			// If this fighter collected anything in space, try to store it.
			if(shouldTransferCargo && cargo.Free() && !ship->Cargo().IsEmpty())
				ship->Cargo().TransferAll(cargo);

			// Return unused fuel and ammunition to the carrier, so they may
			// be used by the carrier or other fighters.
			ship->TransferFuel(ship->levels.fuel, this);

			// Determine the ammunition the fighter can supply.
			auto restockable = ship->GetArmament().RestockableAmmo();
			auto toRestock = map<const Outfit *, int>{};
			for(auto &&ammo : restockable)
			{
				int count = ship->OutfitCount(ammo);
				if(count > 0)
					toRestock.emplace(ammo, count);
			}
			TransferAmmo(toRestock, *ship, *this);

			// Update the cached mass of the mothership.
			carriedMass += ship->Mass();
			return true;
		}
	return false;
}



void Ship::UnloadBays()
{
	for(Bay &bay : bays)
		if(bay.ship)
		{
			carriedMass -= bay.ship->Mass();
			bay.ship->SetSystem(currentSystem);
			bay.ship->SetPlanet(landingPlanet);
			bay.ship->UnmarkForRemoval();
			bay.ship.reset();
		}
}



const vector<Ship::Bay> &Ship::Bays() const
{
	return bays;
}



// Adjust the positions and velocities of any visible carried fighters or
// drones. If any are visible, return true.
bool Ship::PositionFighters() const
{
	bool hasVisible = false;
	for(const Bay &bay : bays)
		if(bay.ship && bay.side)
		{
			hasVisible = true;
			bay.ship->position = angle.Rotate(bay.point) * Zoom() + position;
			bay.ship->velocity = velocity;
			bay.ship->angle = angle + bay.facing;
			bay.ship->zoom = zoom;
		}
	return hasVisible;
}



CargoHold &Ship::Cargo()
{
	return cargo;
}



const CargoHold &Ship::Cargo() const
{
	return cargo;
}



// Display box effects from jettisoning this much cargo.
void Ship::Jettison(const string &commodity, int tons, bool wasAppeasing)
{
	cargo.Remove(commodity, tons);
	// Removing cargo will have changed the ship's mass, so the
	// jump navigation info may be out of date. Only do this for
	// player ships as to display correct information on the map.
	// Non-player ships will recalibrate before they jump.
	if(isYours)
		navigation.Recalibrate(*this);

	// Jettisoned cargo must carry some of the ship's heat with it. Otherwise
	// jettisoning cargo would increase the ship's temperature.
	levels.heat -= tons * MAXIMUM_TEMPERATURE * HeatFraction();

	// If this outfit was jettisoned for the sake of appeasing an aggressor, don't
	// allow other ships of the same government to pick it up so that it can succeed
	// in distracting the aggressor.
	const Government *notForGov = wasAppeasing ? GetGovernment() : nullptr;

	for( ; tons > 0; tons -= Flotsam::TONS_PER_BOX)
		Jettison(make_shared<Flotsam>(commodity, (Flotsam::TONS_PER_BOX < tons)
			? Flotsam::TONS_PER_BOX : tons, notForGov));
}



void Ship::Jettison(const Outfit *outfit, int count, bool wasAppeasing, PlayerInfo *player)
{
	if(count < 0)
		return;

	cargo.Remove(outfit, count);
	// Removing cargo will have changed the ship's mass, so the
	// jump navigation info may be out of date. Only do this for
	// player ships as to display correct information on the map.
	// Non-player ships will recalibrate before they jump.
	if(isYours)
		navigation.Recalibrate(*this);

	JettisonOutfit(outfit, count, wasAppeasing, player);
}



void Ship::JettisonInstalled(const Outfit *outfit, int count, bool wasAppeasing, PlayerInfo *player)
{
	if(count < 0 || !outfit->Get("can jettison"))
		return;

	AddOutfit(outfit, -count);
	JettisonOutfit(outfit, count, wasAppeasing, player);
}



const Outfit &Ship::BaseAttributes() const
{
	return baseAttributes;
}



// Get outfit information.
const map<const Outfit *, int> &Ship::Outfits() const
{
	return outfits;
}



int Ship::OutfitCount(const Outfit *outfit) const
{
	auto it = outfits.find(outfit);
	return (it == outfits.end()) ? 0 : it->second;
}



// Add or remove outfits. (To remove, pass a negative number.)
int Ship::AddOutfit(const Outfit *outfit, int count)
{
	if(!outfit || !count)
		return 0;

	auto it = outfits.find(outfit);
	bool hadBefore = it != outfits.end();
	if(!hadBefore)
	{
		if(count < 0)
			return 0;
		outfits[outfit] = count;
	}
	else
	{
		// Never allow the number of outfits to go negative.
		// Adjust the actual count removed.
		if(count < -it->second)
			count = -it->second;
		it->second += count;
		if(it->second <= 0)
			outfits.erase(it);
	}
	bool haveAfter = outfits.contains(outfit);
	attributes.Add(*outfit, count);
	// Update the attribute caches.
	CacheAttributes();
	if(outfit->GetWeapon())
	{
		armament.Add(outfit, count);
		// Only the player's ships make use of attraction and deterrence.
		if(isYours)
			deterrence = CalculateDeterrence();
	}

	if(outfit->Get("cargo space"))
	{
		cargo.SetSize(cache.cargoSpace);
		// Only the player's ships make use of attraction and deterrence.
		if(isYours)
			attraction = CalculateAttraction();
	}
	// Outfits that change hull capacity also change the current hull strength,
	// as the change in strength presumably comes from the outfit itself.
	// Outfits that change shield, energy, or fuel capacity don't come with free shields, energy, or fuel,
	// and must instead be recharged.
	if(outfit->Get("hull"))
		levels.hull += outfit->Get("hull") * count;
	// If the added or removed outfit is a hyperdrive or jump drive, recalculate this
	// ship's jump navigation. Hyperdrives and jump drives of the same type don't stack,
	// so only do a full calibration if the outfit is either completely new or has been
	// completely removed.
	if((outfit->Get("hyperdrive") || outfit->Get("jump drive")) && (!hadBefore || !haveAfter))
		navigation.Calibrate(*this);
	// Navigation may still need to be recalibrated if a ship's jump costs are effected by its mass.
	// Only do this for player and mission NPC ships while landed as to display correct information
	// on the map.
	else if((isYours || isSpecial) && landingPlanet && navigation.HasJumpMassCost())
		navigation.Recalibrate(*this);
	// Otherwise, only the jump speed needs recalibrated.
	else if(outfit->Get("jump speed") || outfit->Get("scram drive"))
		navigation.RecalibrateJumpSpeed(*this);
	// Update the cached repair outfits if this outfit was newly gained or lost.
	if(!hadBefore || !haveAfter)
	{
		for(const string &attr : Outfit::ShieldGenAttributes())
			if(outfit->Get(attr))
			{
				UpdateShieldRepairOutfit(outfit, !haveAfter);
				break;
			}
		for(const string &attr : Outfit::HullGenAttributes())
			if(outfit->Get(attr))
			{
				UpdateHullRepairOutfit(outfit, !haveAfter);
				break;
			}
	}
	return count;
}



// Get the list of weapons.
Armament &Ship::GetArmament()
{
	return armament;
}



const vector<Hardpoint> &Ship::Weapons() const
{
	return armament.Get();
}



// Check if we are able to fire the given weapon (i.e. there is enough
// energy, ammo, and fuel to fire it).
// Assume the weapon is valid.
Ship::CanFireResult Ship::CanFire(const Weapon *weapon) const
{
	if(weapon->Ammo())
	{
		auto it = outfits.find(weapon->Ammo());
		if(it == outfits.end() || it->second < weapon->AmmoUsage())
			return CanFireResult::NO_AMMO;
	}
	optional<ResourceLevels::MissingResource> missing = levels.CanFire(*weapon, capacities);
	if(missing.has_value())
	{
		if(missing.value() == ResourceLevels::MissingResource::FUEL)
			return CanFireResult::NO_FUEL;
		return CanFireResult::NO_RESOURCES;
	}

	return CanFireResult::CAN_FIRE;
}



// Fire the given weapon (i.e. deduct whatever energy, ammo, hull, shields
// or fuel it uses and add whatever heat it generates). Assume that CanFire()
// is true.
void Ship::ExpendAmmo(const Weapon &weapon)
{
	// Compute this ship's initial capacities, in case the consumption of the ammunition outfit(s)
	// modifies them, so that relative costs are calculated based on the pre-firing state of the ship.
	ResourceLevels firingCost = capacities.FiringCost(weapon);

	if(const Outfit *ammo = weapon.Ammo())
	{
		// Some amount of the ammunition mass to be removed from the ship carries thermal energy.
		// A realistic fraction applicable to all cases cannot be computed, so assume 50%.
		levels.heat -= weapon.AmmoUsage() * .5 * ammo->Mass() * MAXIMUM_TEMPERATURE * HeatFraction();
		AddOutfit(ammo, -weapon.AmmoUsage());
		// Recalculate the AI to account for the loss of this weapon.
		if(!OutfitCount(ammo) && ammo->GetWeapon() && ammo->GetWeapon()->AmmoUsage())
			aiCache.Calibrate(*this);
	}

	levels.Damage(firingCost);
}



// Each ship can have a target system (to travel to), a target planet (to
// land on) and a target ship (to move to, and attack if hostile).
shared_ptr<Ship> Ship::GetTargetShip() const
{
	return targetShip.lock();
}



shared_ptr<Ship> Ship::GetShipToAssist() const
{
	return shipToAssist.lock();
}



const StellarObject *Ship::GetTargetStellar() const
{
	return targetPlanet;
}



const System *Ship::GetTargetSystem() const
{
	return (targetSystem == currentSystem) ? nullptr : targetSystem;
}



// Mining target.
shared_ptr<Minable> Ship::GetTargetAsteroid() const
{
	return targetAsteroid.lock();
}



shared_ptr<Flotsam> Ship::GetTargetFlotsam() const
{
	return targetFlotsam.lock();
}



const set<const Flotsam *> &Ship::GetTractorFlotsam() const
{
	return tractorFlotsam;
}



const FormationPattern *Ship::GetFormationPattern() const
{
	return formationPattern;
}



void Ship::SetFleeing(bool fleeing)
{
	isFleeing = fleeing;
}



// Set this ship's targets.
void Ship::SetTargetShip(const shared_ptr<Ship> &ship)
{
	const shared_ptr<Ship> oldTarget = GetTargetShip();
	if(ship != oldTarget)
	{
		// Remove this ship from the list of ships targeting the previous target.
		if(oldTarget)
			erase_if(oldTarget->targetingList, [this](const weak_ptr<Ship> &s) -> bool {
				return s.lock().get() == this;
			});

		targetShip = ship;

		// Add this ship to the list of ships targeting the target if it is an enemy.
		if(ship && government->IsEnemy(ship->government))
			ship->targetingList.push_back(weak_from_this());

		// When you change targets, clear your scanning records.
		cargoScan = 0.;
		outfitScan = 0.;
	}
	targetAsteroid.reset();
}



void Ship::SetShipToAssist(const weak_ptr<Ship> &ship)
{
	shipToAssist = ship;
}



void Ship::SetTargetStellar(const StellarObject *object)
{
	targetPlanet = object;
}



void Ship::SetTargetSystem(const System *system)
{
	targetSystem = system;
}



// Mining target.
void Ship::SetTargetAsteroid(const shared_ptr<Minable> &asteroid)
{
	targetAsteroid = asteroid;
	targetShip.reset();
}



void Ship::SetTargetFlotsam(const shared_ptr<Flotsam> &flotsam)
{
	targetFlotsam = flotsam;
}



void Ship::SetParent(const shared_ptr<Ship> &ship)
{
	shared_ptr<Ship> oldParent = parent.lock();
	if(oldParent)
		oldParent->RemoveEscort(*this);

	parent = ship;
	if(ship)
		ship->AddEscort(*this);
}



void Ship::SetFormationPattern(const FormationPattern *formation)
{
	formationPattern = formation;
}



const vector<weak_ptr<Ship>> &Ship::GetShipsTargetingThis() const
{
	return targetingList;
}



double Ship::GetTargeterStrength() const
{
	return targeterStrength;
}



void Ship::UpdateTargeterStrength()
{
	// Steady state is achieved by adding the strength of ships targeting this one and then decaying it.
	targeterStrength = targeterStrength < 1. ? 0 : targeterStrength / 1.05;
	for(auto it = targetingList.begin(); it != targetingList.end(); )
	{
		const shared_ptr<Ship> targeter = it->lock();
		if(!targeter || targeter->IsDestroyed())
		{
			it = targetingList.erase(it);
			continue;
		}
		targeterStrength += targeter->Strength();
		++it;
	}
}



bool Ship::CanPickUp(const Flotsam &flotsam) const
{
	if(this == flotsam.Source())
		return false;
	if(government == flotsam.SourceGovernment() && (!personality.Harvests() || personality.IsAppeasing()))
		return false;
	return cargo.Free() >= flotsam.UnitSize();
}



shared_ptr<Ship> Ship::GetParent() const
{
	return parent.lock();
}



const vector<weak_ptr<Ship>> &Ship::GetEscorts() const
{
	return escorts;
}



int Ship::GetLingerSteps() const
{
	return lingerSteps;
}



void Ship::Linger()
{
	++lingerSteps;
}



bool Ship::Imitates(const Ship &other) const
{
	return displayModelName == other.DisplayModelName() && outfits == other.Outfits();
}



double Ship::CargoScanPower() const
{
	return cache.cargoScanPower;
}



double Ship::OutfitScanPower() const
{
	return cache.outfitScanPower;
}



double Ship::AsteroidScanPower() const
{
	return cache.asteroidScanPower;
}



double Ship::AtmosphereScan() const
{
	return cache.atmosphereScan;
}



bool Ship::Inscrutable() const
{
	return cache.inscrutable;
}



bool Ship::CanCommunicateWhileCloaked() const
{
	return cache.canCommunicateWhileCloaked;
}



bool Ship::CanUseAfterburner() const
{
	if(!cache.afterburnerThrust)
		return false;
	return !CannotAct(ActionType::AFTERBURNER);
}



bool Ship::ShouldUseAfterburner() const
{
	if(!cache.afterburnerThrust)
		return false;

	double remainingFuel = levels.fuel;
	double neededFuel = cache.afterburnerThrustCost.fuel;
	double remainingEnergy = levels.energy;
	double neededEnergy = cache.afterburnerThrustCost.energy;
	// If there is no battery energy to use, consider how much energy might be produced this frame.
	// This is a lower-bound calculation that assumes that this ship is far from the system
	// center and is not gaining energy from anything aside from basic energy generation and
	// solar collection. (i.e. sources of energy like fuel consumption are ignored.)
	if(remainingEnergy == 0.)
		remainingEnergy = cache.energyGeneration + 0.2 * cache.solarCollection - cache.energyConsumption;
	double outputHeat = cache.afterburnerThrustCost.heat / (100. * Mass());
	// Don't use an afterburner if it uses up more fuel than is needed to jump,
	// uses up more than 25% of our current energy reserves,
	// or pushes us over 90% of the way to being overheated.
	// TODO: Is this meant to prevent use if energy is below 25% of capacity?
	// Preventing use if the energy needed takes up more than 25% of the remaining energy is a bit odd.
	if((!neededFuel || remainingFuel - neededFuel > JumpNavigation().JumpFuel())
			&& (!neededEnergy || neededEnergy / remainingEnergy < 0.25)
			&& (!outputHeat || HeatFraction() + outputHeat < .9))
		return true;

	return false;
}



bool Ship::SilentJumps() const
{
	return cache.silentJumps;
}



double Ship::CloakFuelCost() const
{
	double fuelCost = cache.cloakCost.fuel;
	if(fuelCost <= 0.)
		return 0.;
	// If cloaking requires fuel, then the fuel cost of cloaking is not only the cost of the cloak itself,
	// but also the natural fuel gained or lost due to fuel consumption and generation.
	// If fuel generation outpaces fuel lost due to cloaking or fuel consumption, then consider
	// the fuel cost to be 0.
	return max(0., fuelCost + cache.fuelConsumption - cache.fuelGeneration);
}



bool Ship::HasFuelForCloak() const
{
	// Don't cloak if it would result in you becoming stranded.
	// If the ship has a ramscoop, assume that it won't be stranded due to cloak usage.
	double fuelCost = CloakFuelCost();
	if(fuelCost && !cache.ramscoop)
	{
		double fuel = levels.fuel;
		int steps = ceil((1. - Cloaking()) / CloakingSpeed());
		// Only cloak if you will be able to fully cloak and also maintain it
		// for as long as it will take you to reach full cloak.
		fuel -= fuelCost * (1 + 2 * steps);
		if(fuel < JumpNavigation().JumpFuel())
			return false;
	}
	return true;
}



bool Ship::CanRecoverHullWhileCloaked() const
{
	return !locked && cache.cloakedRepairMult > -1. && cache.cloakingHullDelay < 1. && cache.hullRepairRate > 0.;
}



bool Ship::CanRecoverShieldsWhileCloaked() const
{
	return !locked && cache.cloakedRegenMult > -1. && cache.cloakingHullDelay < 1. && cache.shieldRegenRate > 0.;
}



double Ship::TurretTurnMultiplier() const
{
	return cache.turretTurnMult;
}



bool Ship::SupportsFuelWeaponUsage() const
{
	double fuelGen = cache.fuelGeneration;
	if(currentSystem)
	{
		System::SolarGeneration generation = currentSystem->GetSolarGeneration(position,
			cache.ramscoop, cache.solarCollection, cache.solarHeat);
		fuelGen += generation.fuel;
	}
	// Only return true if this ship has at least enough fuel generation to generate
	// fuel for one default hyperspace jump in three minutes (10800 frames, or 1 minute on fast-forward).
	// Otherwise, any fuel this ship is capable of generating is probably too slow to matter.
	static constexpr double FUEL_LIMIT = Outfit::DEFAULT_HYPERDRIVE_COST / 10800.;
	return fuelGen > FUEL_LIMIT;
}



void Ship::CacheAttributes()
{
	// Capacity related attributes:
	capacities.hull = attributes.Get("hull") * (1 + attributes.Get("hull multiplier"));
	capacities.shields = attributes.Get("shields") * (1 + attributes.Get("shield multiplier"));
	capacities.energy = attributes.Get("energy capacity");
	// Heat capacity is dictated by factors other than attributes
	// and therefore isn't saved here.
	capacities.fuel = attributes.Get("fuel capacity");

	// DoT counters do not have capacities.

	if(neverDisabled)
		minimumHull = 0.;
	else
	{
		double absoluteThreshold = attributes.Get("absolute threshold");
		if(absoluteThreshold > 0.)
			minimumHull = absoluteThreshold;
		else
		{
			double thresholdPercent = attributes.Get("threshold percentage");
			double transition = 1 / (1 + 0.0005 * capacities.hull);
			minimumHull = capacities.hull * (thresholdPercent > 0.
				? min(thresholdPercent, 1.) : 0.1 * (1. - transition) + 0.5 * transition);
			minimumHull = max(0., floor(minimumHull + attributes.Get("hull threshold")));
		}
	}

	cache.Calibrate(*this);
	Entity::CacheAttributes();
}



int Ship::DoTakeDamage(const DamageDealt &damage, const Government *hitBy, bool wasDisabled,
	bool wasDestroyed)
{
	// If the damage source government deals a DoT effect to this ship that
	// disables or kills it outside of this function call, that event should
	// still be attributed to this government.
	// Don't record hazards as having dealt the last hit (which have a nullptr
	// source government).
	if(hitBy)
		lastHitBy = hitBy;
	damageOverlayTimer = TOTAL_DAMAGE_FRAMES;

	if(damage.Levels().shields > 0. && !isDisabled)
		for(RepairOutfit &repairs : shieldRepairOutfits | views::values)
			repairs.UpdateDelay(levels.shields <= 0.);
	if(damage.Levels().hull > 0. && !isDisabled)
		for(RepairOutfit &repairs : hullRepairOutfits | views::values)
			repairs.UpdateDelay(false);

	if(damage.HitForce())
		ApplyForce(damage.HitForce(), damage.GetWeapon().IsGravitational());

	// Recalculate the disabled ship check.
	isDisabled = true;
	isDisabled = IsDisabled();

	// Report what happened to this ship from this weapon.
	int type = 0;
	if(!wasDisabled && isDisabled)
	{
		type |= ShipEvent::DISABLE;
		for(RepairOutfit &repairs : hullRepairOutfits | views::values)
			repairs.UpdateDelay(true);
	}
	if(!wasDestroyed && IsDestroyed())
	{
		type |= ShipEvent::DESTROY;

		if(IsYours())
			Messages::Add({"Your " + DisplayModelName()
				+ " \"" + GivenName() + "\" has been destroyed.",
				GameData::MessageCategories().Get("high duplicating")});

		// If the weapon that killed this ship has kill effects, they replace this
		// ship's explosion effects.
		const Weapon &weapon = damage.GetWeapon();
		if(!weapon.KillEffects().empty())
		{
			explosionEffects = WeightedList<const Effect *>{};
			for(const auto &[effect, count] : weapon.KillEffects())
				explosionEffects->emplace_back(count, effect);
		}
		if(!weapon.KillFinalEffects().empty())
		{
			finalExplosions = map<const Effect *, int>{};
			for(const auto &[effect, count] : weapon.KillFinalEffects())
				(*finalExplosions)[effect] += count;
		}
	}

	// Inflicted heat damage may also disable a ship, but does not trigger a "DISABLE" event by itself.
	if(levels.heat > MaxHeat())
	{
		isOverheated = true;
		isDisabled = true;
	}
	else if(levels.heat < .9 * MaxHeat())
		isOverheated = false;

	// If this ship did not consider itself an enemy of the ship that hit it,
	// it is now "provoked" against that government.
	if(hitBy && !hitBy->IsEnemy(government) && !personality.IsPacifist())
	{
		// Allow weapons that heal a target to not provoke them.
		const ResourceLevels &levels = damage.Levels();
		bool shieldDamage = levels.shields > 0. || levels.discharge > 0.;
		bool hullDamage = levels.hull > 0. || levels.corrosion > 0.;
		bool energyDamage = levels.energy > 0. || levels.ionization > 0.;
		bool heatDamage = levels.heat > 0. || levels.burning > 0.;
		bool fuelDamage = levels.fuel > 0. || levels.leakage > 0.;
		bool scramblingDamage = levels.scrambling > 0.;
		bool slowingDamage = levels.slowness > 0.;
		bool disruptionDamage = levels.disruption > 0.;
		// Forbearing ships need to exceed certain thresholds before they consider
		// an attack to be provoking.
		if(personality.IsForbearing() && ((shieldDamage && ShieldFraction() < .9)
			|| (hullDamage && HullFraction() < .9)
			|| (heatDamage && isOverheated)
			|| (energyDamage && EnergyFraction() < 0.5)
			|| (fuelDamage && levels.fuel < navigation.JumpFuel() * 2.)
			|| (scramblingDamage && CalculateJamChance(levels.scrambling) > 0.1)
			|| (slowingDamage && levels.slowness > 10.)
			|| (disruptionDamage && levels.disruption > 100.)))
		{
			type |= ShipEvent::PROVOKE;
		}
		// All other ships are provoked by any positive amount of damage.
		else if(shieldDamage || hullDamage || energyDamage || heatDamage || fuelDamage || scramblingDamage
			|| slowingDamage || disruptionDamage)
		{
			type |= ShipEvent::PROVOKE;
		}
	}

	return type;
}



// Check if this ship has been in a different system from the player for so
// long that it should be "forgotten." Also eliminate ships that have no
// system set because they just entered a fighter bay. Clear the hyperspace
// targets of ships that can't enter hyperspace.
bool Ship::StepFlags()
{
	forget += !isInSystem;
	isThrusting = false;
	isReversing = false;
	isSteering = false;
	steeringDirection = 0.;
	if((!isSpecial && forget >= 1000) || !currentSystem)
	{
		MarkForRemoval();
		return true;
	}
	isInSystem = false;
	if(!levels.fuel || !(navigation.HasHyperdrive() || navigation.HasJumpDrive()))
		hyperspaceSystem = nullptr;
	return false;
}



// Step ship destruction logic. Returns 1 if the ship has been destroyed, -1 if it is being
// destroyed, or 0 otherwise.
int Ship::StepDestroyed(vector<Visual> &visuals, list<shared_ptr<Flotsam>> &flotsam)
{
	if(!IsDestroyed())
		return 0;
	PauseAnimation();
	if(!explosionEffects.has_value())
	{
		explosionEffects = WeightedList<const Effect *>{};
		for(const auto &[effect, count] : baseExplosionEffects)
			explosionEffects->emplace_back(count, effect);
		for(const auto &[effect, count] : attributes.ShipExplosions())
			explosionEffects->emplace_back(count, effect);
	}
	if(!finalExplosions.has_value())
	{
		finalExplosions = baseFinalExplosions;
		for(const auto &[effect, count] : attributes.ShipFinalExplosions())
			(*finalExplosions)[effect] += count;
	}

	// Make sure the shields are zero, as well as the hull.
	levels.shields = 0.;

	// Once we've created enough little explosions, die.
	unsigned explosionTotal = explosionEffects->TotalWeight();
	if(explosionCount == explosionTotal || forget)
	{
		if(!forget)
		{
			const Effect *effect = GameData::Effects().Get("smoke");
			double size = Width() + Height();
			double scale = .03 * size + .5;
			double radius = .2 * size;
			int debrisCount = attributes.Mass() * .07;

			// Estimate how many new visuals will be added during destruction.
			visuals.reserve(visuals.size() + debrisCount + explosionTotal + finalExplosions->size());

			for(int i = 0; i < debrisCount; ++i)
			{
				Angle angle = Angle::Random();
				Point effectVelocity = velocity + angle.Unit() * (scale * Random::Real());
				Point effectPosition = position + radius * angle.Unit();

				visuals.emplace_back(*effect, effectPosition, effectVelocity, angle);
			}

			// Half of the effects that occurred while the ship was exploding
			// also appear during the final explosion.
			for(unsigned i = 0; i < explosionTotal / 2; ++i)
				CreateExplosion(visuals, true);
			for(const auto &[explosion, count] : *finalExplosions)
				for(int i = 0; i < count; ++i)
					visuals.emplace_back(*explosion, position, velocity, angle);
			// For everything in this ship's cargo hold there is a 25% chance
			// that it will survive as flotsam.
			for(const auto &[commodity, count] : cargo.Commodities())
				Jettison(commodity, Random::Binomial(count, .25));
			for(const auto &[outfit, count] : cargo.Outfits())
				Jettison(outfit, Random::Binomial(count, .25));
			// Installed outfits map also have a chance to be dropped as flotsam.
			for(const auto &[outfit, count] : outfits)
			{
				double flotsamChance = outfit->Get("flotsam chance");
				if(flotsamChance > 0.)
					Jettison(outfit, Random::Binomial(count, flotsamChance));
				// 0 valued 'flotsamChance' means default, which is 5% for ammunition.
				// At this point, negative values are the only non-zero values possible.
				// Negative values override the default chance for ammunition
				// so the outfit cannot be dropped as flotsam.
				else if(outfit->Category() == "Ammunition" && !flotsamChance)
					Jettison(outfit, Random::Binomial(count, .05));
			}
			for(shared_ptr<Flotsam> &it : jettisoned)
				it->Place(*this);
			flotsam.splice(flotsam.end(), jettisoned);
			for(auto &[newFlotsam, bayIndex] : jettisonedFromBay)
			{
				newFlotsam->Place(*this, bayIndex);
				flotsam.emplace_back(std::move(newFlotsam));
			}
			jettisonedFromBay.clear();

			// Any ships that failed to launch from this ship are destroyed.
			for(Bay &bay : bays)
				if(bay.ship)
					bay.ship->Destroy();
		}
		Kill();
		velocity = Point();
		MarkForRemoval();
		return 1;
	}

	// If the ship is dead, it first creates explosions at an increasing
	// rate, then disappears in one big explosion.
	++explosionRate;
	if(Random::Int(1024) < explosionRate)
		CreateExplosion(visuals);

	// Handle hull "leaks."
	return -1;
}



void Ship::StepLeaks(PlacementActivity state)
{
	if(!GetMask().IsLoaded())
		return;
	const auto &outlines = GetMask().Outlines();

	for(const Leak &leak : leaks)
	{
		if(!(leak.activity & state) || (leak.openPeriod > 0 && Random::Int(leak.openPeriod)))
			continue;
		activeLeaks.push_back(leak);
		const vector<Point> &outline = outlines[Random::Int(outlines.size())];
		int i = Random::Int(outline.size() - 1);

		// Position the leak along the outline of the ship, facing "outward."
		activeLeaks.back().location = (outline[i] + outline[i + 1]) * .5;
		activeLeaks.back().angle = Angle(outline[i] - outline[i + 1]) + Angle(90.);
	}

	for(auto it = activeLeaks.begin(); it != activeLeaks.end(); )
	{
		Leak leak = *it;
		if(leak.closePeriod > 0 && !Random::Int(leak.closePeriod))
			it = activeLeaks.erase(it);
		else
			++it;
	}
}



void Ship::StepLiveEffects()
{
	for(LiveSpark &spark : liveSparks)
	{
		if(!spark.tick)
		{
			spark.tick = spark.period;
			if(spark.random)
				spark.tick += Random::Int(spark.random);
		}
		else
			--spark.tick;
	}
	for(LiveEffect &effect : liveEffects)
	{
		if(!effect.tick)
		{
			effect.tick = effect.period;
			if(effect.random)
				effect.tick += Random::Int(effect.random);
		}
		else
			--effect.tick;
	}
}



void Ship::StepDecorations(PlacementActivity state)
{
	for(unsigned i = 0; i < decorations.size(); ++i)
	{
		Decor &decor = decorations[i];
		if(!decor.sprite.HasSprite() || decor.behavior == DecorBehavior::STATIC)
			continue;
		if(decor.tick)
			--decor.tick;
		if(!(decor.activity & state) || decor.tick)
		{
			decor.sprite.PauseAnimation();
			continue;
		}
		if(decor.behavior == DecorBehavior::ROTATING)
			decor.angle += decor.rotationSpeed;
		else if(decor.behavior == DecorBehavior::MOVING || decor.behavior == DecorBehavior::TARGETING)
			decor.angle += decor.rotationSpeed * firingCommands.AimDecor(i);
	}
}



// Generate energy, heat, etc. (This is called by Move().)
void Ship::DoGeneration()
{
	// First, allow any carried ships to do their own generation.
	for(const Bay &bay : bays)
		if(bay.ship)
			bay.ship->DoGeneration();

	// Shield and hull recharge. This uses whatever energy is left over from the
	// previous frame, so that it will not steal energy from movement, etc.
	if(!isDisabled && !locked)
	{
		// Priority of repairs:
		// 1. Ship's own hull
		// 2. Ship's own shields
		// 3. Hull of carried fighters
		// 4. Shields of carried fighters
		// 5. Transfer of excess energy and fuel to carried fighters.

		// Convert a repair/regen cost into resource per unit of repair
		// for simpler repair math.
		auto CostPerRepairUnit = [](ResourceLevels &cost, double repair) -> void {
			cost.energy /= repair;
			cost.fuel /= repair;
			cost.heat /= repair;
		};

		// Determine which repair outfits are eligible for use right now.
		double hullRemaining = 0.;
		ResourceLevels repairCost;
		for(auto &[outfit, repairs] : hullRepairOutfits)
		{
			if(repairs.currentDelay > 0)
			{
				--repairs.currentDelay;
				continue;
			}

			int count = outfits[outfit];
			hullRemaining += repairs.rate * count;
			repairCost.energy += repairs.cost.energy * count;
			repairCost.fuel += repairs.cost.fuel * count;
			repairCost.heat += repairs.cost.heat * count;
		}
		hullRemaining *= cache.hullRepairMult * (1. + cache.cloakedRepairMult * Cloaking());
		repairCost.energy *= cache.hullCostMult.energy;
		repairCost.fuel *= cache.hullCostMult.fuel;
		repairCost.heat *= cache.hullCostMult.heat;
		if(hullRemaining)
		{
			CostPerRepairUnit(repairCost, hullRemaining);
			levels.DoRepair(levels.hull, hullRemaining, MaxHull(), repairCost);
		}

		double shieldsRemaining = 0.;
		ResourceLevels regenCost;
		for(auto &[outfit, repairs] : shieldRepairOutfits)
		{
			if(repairs.currentDelay > 0)
			{
				--repairs.currentDelay;
				continue;
			}

			int count = outfits[outfit];
			shieldsRemaining += repairs.rate * count;
			regenCost.energy += repairs.cost.energy * count;
			regenCost.fuel += repairs.cost.fuel * count;
			regenCost.heat += repairs.cost.heat * count;
		}
		shieldsRemaining *= cache.shieldRegenMult * (1. + cache.cloakedRegenMult * Cloaking());
		regenCost.energy *= cache.shieldCostMult.energy;
		regenCost.fuel *= cache.shieldCostMult.fuel;
		regenCost.heat *= cache.shieldCostMult.heat;
		if(shieldsRemaining)
		{
			CostPerRepairUnit(regenCost, shieldsRemaining);
			levels.DoRepair(levels.shields, shieldsRemaining, MaxShields(), regenCost);
		}

		// If this ship is carrying fighters, determine their repair priority.
		vector<pair<double, Ship *>> carried;
		for(const Bay &bay : bays)
			if(bay.ship)
				carried.emplace_back(1. - bay.ship->HealthFraction(), bay.ship.get());
		if(!carried.empty())
		{
			ranges::sort(carried, (isYours && Preferences::Has(FIGHTER_REPAIR))
				// Players may use a parallel strategy, to launch fighters in waves.
				? [] (const pair<double, Ship *> &lhs, const pair<double, Ship *> &rhs)
					{ return lhs.first > rhs.first; }
				// The default strategy is to prioritize the healthiest ship first, in
				// order to get fighters back out into the battle as soon as possible.
				: [] (const pair<double, Ship *> &lhs, const pair<double, Ship *> &rhs)
					{ return lhs.first < rhs.first; }
			);

			// Apply shield and hull repair to carried fighters.
			ResourceLevels dockedRepairCost = cache.dockedHullRepairCost;
			double dockedHullRemaining = cache.dockedHullRepairRate;
			if(dockedHullRemaining)
				CostPerRepairUnit(dockedRepairCost, dockedHullRemaining);
			ResourceLevels dockedRegenCost = cache.dockedShieldRegenCost;
			double dockedShieldsRemaining = cache.dockedShieldRegenRate;
			if(dockedShieldsRemaining)
				CostPerRepairUnit(dockedRegenCost, dockedShieldsRemaining);
			for(const auto &ship : carried | views::values)
			{
				// Use docked repair attributes before using the overflow of the
				// main repair attributes, as docked repair is expected to be
				// more resource efficient.
				if(dockedHullRemaining)
					levels.DoRepair(ship->levels.hull, dockedHullRemaining, ship->MaxHull(), dockedRepairCost);
				if(dockedShieldsRemaining)
					levels.DoRepair(ship->levels.shields, dockedShieldsRemaining, ship->MaxShields(), dockedRegenCost);
				if(hullRemaining)
					levels.DoRepair(ship->levels.hull, hullRemaining, ship->MaxHull(), repairCost);
				if(shieldsRemaining)
					levels.DoRepair(ship->levels.shields, shieldsRemaining, ship->MaxShields(), regenCost);
			}
			levels.heat += cache.dockedHeatGeneration;

			// Now that there is no more need to use energy for hull and shield
			// repair, if there is still excess energy, transfer it.
			double energyRemaining = levels.energy - MaxEnergy();
			double fuelRemaining = max(0., levels.fuel - MaxFuel()) + cache.dockedFuelGeneration;
			double dockedEnergyRemaining = cache.dockedEnergyGeneration;
			ResourceLevels dockedEnergyCost;
			if(dockedEnergyRemaining)
				dockedEnergyCost.heat = cache.dockedEnergyHeat / dockedEnergyRemaining;
			for(const auto &ship : carried | views::values)
			{
				// Use excess energy before generating more from docked energy generation, since
				// the excess energy is guaranteed to be free.
				if(energyRemaining > 0.)
					Transfer(ship->levels.energy, energyRemaining, ship->MaxEnergy());
				if(dockedEnergyRemaining)
					levels.DoRepair(ship->levels.energy, dockedEnergyRemaining, ship->MaxEnergy(), dockedEnergyCost);
				if(fuelRemaining > 0.)
					Transfer(ship->levels.fuel, fuelRemaining, ship->MaxFuel());
			}

			// Carried ships can recharge energy from their parent's batteries,
			// if they are preparing for deployment.
			for(const auto &ship : carried | views::values)
			{
				if(ship->HasDeployOrder())
					Transfer(ship->levels.energy, levels.energy, ship->MaxEnergy());
			}
		}
	}

	// Let the ship repair itself when disabled due to low hull if it has the appropriate attribute.
	bool wasDisabled = levels.hull < minimumHull;
	if(wasDisabled && !locked && cache.recoveryTime)
	{
		disabledRecoveryCounter += 1;
		const ResourceLevels &recoveryCost = cache.recoveryCost;

		// Repair only if the counter has reached the limit and if the ship can meet the energy and fuel costs.
		if(disabledRecoveryCounter >= cache.recoveryTime && AvailableResources().CanExpend(recoveryCost))
		{
			levels.Damage(recoveryCost);

			disabledRecoveryCounter = 0;
			levels.hull = min(max(levels.hull, minimumHull * 1.5), MaxHull());
			isDisabled = false;
			wasDisabled = false;
		}
	}
	// A ship that is disabled due to low hull may also be on a self destruct timer.
	// Player ships can't self destruct.
	if(!isYours && (cache.selfDestructTime || cache.randomSelfDestructTime))
	{
		if(wasDisabled)
		{
			// This is the first frame this ship spent disabled.
			// Initialize the self destruct sequence.
			if(!selfDestructCounter)
			{
				selfDestructCounter = cache.selfDestructTime;
				if(cache.randomSelfDestructTime)
					selfDestructCounter += Random::Int(cache.randomSelfDestructTime);
			}
			if(--selfDestructCounter <= 0)
				SelfDestruct();
		}
		else
			selfDestructCounter = 0;
	}

	// Handle status effects. Certain status effects may cause a ship to become disabled or destroyed,
	// hence checking if the ship was already disabled or destroyed prior to this point.
	bool wasDestroyed = IsDestroyed();
	DoStatusEffects(isDisabled || locked);

	// When ships recharge, what actually happens is that they can exceed their
	// maximum capacity for the rest of the turn, but must be clamped to the
	// maximum here before they gain more. This is so that, for example, a ship
	// with no batteries but a good generator can still move.
	levels.energy = min(levels.energy, MaxEnergy());
	levels.fuel = min(levels.fuel, MaxFuel());

	levels.heat -= levels.heat * HeatDissipation();
	if(levels.heat > MaxHeat())
	{
		isOverheated = true;
		double heatRatio = HeatFraction() / cache.overheatDamageThreshold;
		if(heatRatio > 1.)
			levels.hull -= cache.overheatDamageRate * heatRatio;
	}
	else if(levels.heat < .9 * MaxHeat())
		isOverheated = false;

	if(!wasDisabled && levels.hull < minimumHull)
		unhandledEvents.emplace_back(lastHitBy, shared_from_this(), ShipEvent::DISABLE);
	if(!wasDestroyed && IsDestroyed())
		unhandledEvents.emplace_back(lastHitBy, shared_from_this(), ShipEvent::DESTROY);

	double maxShields = MaxShields();
	levels.shields = min(levels.shields, maxShields);
	double maxHull = MaxHull();
	levels.hull = min(levels.hull, maxHull);

	isDisabled = isOverheated || levels.hull < minimumHull || (!crew && RequiredCrew());

	// Update ship supply levels.
	if(isDisabled)
		PauseAnimation();
	else
	{
		// Ramscoops work much better when close to the system center.
		// Carried fighters can't collect fuel or energy this way.
		if(currentSystem)
		{
			System::SolarGeneration generation = currentSystem->GetSolarGeneration(position,
				cache.ramscoop, cache.solarCollection, cache.solarHeat);
			levels.fuel += generation.fuel;
			levels.energy += generation.energy;
			levels.heat += generation.heat;
		}

		double coolingEfficiency = CoolingEfficiency();
		levels.energy += cache.energyGeneration - cache.energyConsumption;
		levels.fuel += cache.fuelGeneration;
		levels.heat += cache.heatGeneration - coolingEfficiency * cache.cooling;

		// Convert fuel into energy and heat only when the required amount of fuel is available.
		if(cache.fuelConsumption <= levels.fuel)
		{
			levels.fuel -= cache.fuelConsumption;
			levels.energy += cache.fuelEnergy;
			levels.heat += cache.fuelHeat;
		}

		// Apply active cooling. The fraction of full cooling to apply equals
		// your ship's current fraction of its maximum temperature.
		double activeCooling = coolingEfficiency * cache.activeCooling;
		if(activeCooling > 0. && levels.heat > 0. && levels.energy >= 0.)
		{
			// Handle the case where "active cooling"
			// does not require any energy.
			double coolingEnergy = cache.coolingEnergy;
			if(coolingEnergy)
			{
				double spentEnergy = min(levels.energy, coolingEnergy * min(1., HeatFraction()));
				levels.heat -= activeCooling * spentEnergy / coolingEnergy;
				levels.energy -= spentEnergy;
			}
			else
				levels.heat -= activeCooling * min(1., HeatFraction());
		}
	}

	// Don't allow any levels to drop below zero.
	levels.shields = max(0., levels.shields);
	levels.energy = max(0., levels.energy);
	levels.fuel = max(0., levels.fuel);
	levels.heat = max(0., levels.heat);
}



void Ship::DoJettison(list<shared_ptr<Flotsam>> &flotsam)
{
	if(forget)
		return;
	// Jettisoned cargo effects (only for ships in the current system).
	if(!jettisoned.empty())
	{
		jettisoned.front()->Place(*this);
		flotsam.splice(flotsam.end(), jettisoned, jettisoned.begin());
		return;
	}
	if(!jettisonedFromBay.empty())
	{
		auto &[newFlotsam, bayIndex] = jettisonedFromBay.front();
		newFlotsam->Place(*this, bayIndex);
		flotsam.emplace_back(std::move(newFlotsam));
		jettisonedFromBay.pop_front();
	}
}



void Ship::DoCloakDecision()
{
	// You cannot cloak if you do not have complete control over a ship's computer.
	if(isInvisible || locked)
		return;

	// If you are forced to decloak (e.g. by running out of fuel) you can't
	// initiate cloaking again until you are fully decloaked.
	if(!cloak)
		cloakDisruption = max(0., cloakDisruption - 1.);

	// Attempting to cloak when the cloaking device can no longer operate (because of hull damage)
	// will result in it being uncloaked.
	const double minimalHullForCloak = cache.cloakHullThreshold;
	if(minimalHullForCloak && (HullFraction() < minimalHullForCloak))
		cloakDisruption = 1.;

	const double cloakingSpeed = CloakingSpeed();
	const ResourceLevels &cloakCost = cache.cloakCost;
	bool canCloak = (!isDisabled && cloakingSpeed > 0. && !cloakDisruption && AvailableResources().CanExpend(cloakCost));
	if(commands.Has(Command::CLOAK) && canCloak)
	{
		cloak = min(1., max(0., cloak + cloakingSpeed));
		levels.Damage(cloakCost);
		double cloakingShieldDelay = cache.cloakingShieldDelay;
		double cloakingHullDelay = cache.cloakingHullDelay;
		cloakingShieldDelay = (cloakingShieldDelay < 1.) ?
			(Random::Real() <= cloakingShieldDelay) : cloakingShieldDelay;
		cloakingHullDelay = (cloakingHullDelay < 1.) ?
			(Random::Real() <= cloakingHullDelay) : cloakingHullDelay;

		for(RepairOutfit &repairs : shieldRepairOutfits | views::values)
			repairs.currentDelay += cloakingShieldDelay;
		for(RepairOutfit &repairs : hullRepairOutfits | views::values)
			repairs.currentDelay += cloakingHullDelay;
	}
	else if(cloakingSpeed)
	{
		cloak = max(0., cloak - cloakingSpeed);
		// If you're trying to cloak but are unable to (too little energy or
		// fuel) you're forced to decloak fully for one frame before you can
		// engage cloaking again.
		if(commands.Has(Command::CLOAK))
			cloakDisruption = max(cloakDisruption, 1.);
	}
	else
		cloak = 0.;
}



bool Ship::DoHyperspaceLogic(vector<Visual> &visuals)
{
	if(!hyperspaceSystem && !hyperspaceCount)
		return false;

	// Don't apply external acceleration while jumping.
	acceleration = Point();

	// Enter hyperspace.
	int direction = hyperspaceSystem ? 1 : -1;
	hyperspaceCount += direction;
	// The rate the ship accelerates and decelerates when entering and exiting hyperspace.
	// Scale with the travel time so that ships all have the same exit distance.
	// Kinematics: initial_velocity * time + 1/2 * acceleration * time^2 = travel distance
	// Initial velocity when jumping is practically zero, so just taking the second term:
	// acceleration = 2 * travel distance / time^2
	// The exact exit distance comes from the default travel time of 100 frames and default acceleration of 2.
	static constexpr double HYPER_EXIT_DISTANCE = 10000.;
	const double HYPER_A = 2. * HYPER_EXIT_DISTANCE / (hyperspaceTravelFrames * hyperspaceTravelFrames);
	// The desired stopping distance from the target point.
	constexpr double HYPER_D = 1000.;
	if(hyperspaceSystem)
		levels.fuel -= hyperspaceFuelCost / hyperspaceTravelFrames;

	// Create the particle effects for the jump drive. This may create 100
	// or more particles per ship per turn at the peak of the jump.
	if(isUsingJumpDrive && !forget)
	{
		double sparkAmount = 100. * GetHyperspaceFraction() * Width() * Height() * .000006;
		const map<const Effect *, double> &jumpEffects = attributes.JumpEffects();
		if(jumpEffects.empty())
			CreateSparks(visuals, "jump drive", sparkAmount);
		else
		{
			// Spread the amount of particle effects created among all jump effects.
			sparkAmount /= jumpEffects.size();
			for(const auto &[effect, amount] : jumpEffects)
				CreateSparks(visuals, effect, sparkAmount * min(amount, 1.));
		}
	}

	if(hyperspaceCount == hyperspaceTravelFrames)
	{
		// Track the movements of mission NPCs.
		if(isSpecial && !isYours)
			unhandledEvents.emplace_back(nullptr, shared_from_this(), ShipEvent::JUMP);
		SetSystem(hyperspaceSystem);
		hyperspaceSystem = nullptr;
		targetSystem = nullptr;
		// Check if the target planet is in the destination system or not.
		const Planet *planet = (targetPlanet ? targetPlanet->GetPlanet() : nullptr);
		if(!planet || planet->IsWormhole() || !planet->IsInSystem(currentSystem))
			targetPlanet = nullptr;
		// Check if your parent has a target planet in this system.
		shared_ptr<Ship> parent = GetParent();
		if(!targetPlanet && parent && parent->targetPlanet)
		{
			planet = parent->targetPlanet->GetPlanet();
			if(planet && !planet->IsWormhole() && planet->IsInSystem(currentSystem))
				targetPlanet = parent->targetPlanet;
		}
		direction = -1;

		// If you have a target planet in the destination system, exit
		// hyperspace aimed at it. Otherwise, target the first planet that
		// has a spaceport.
		Point target;
		// Except when you arrive at an extra distance from the target,
		// in that case always use the system-center as target.
		double extraArrivalDistance = isUsingJumpDrive
			? currentSystem->ExtraJumpArrivalDistance() : currentSystem->ExtraHyperArrivalDistance();

		if(extraArrivalDistance == 0)
		{
			if(targetPlanet)
				target = targetPlanet->Position();
			else
			{
				for(const StellarObject &object : currentSystem->Objects())
					if(object.HasSprite() && object.HasValidPlanet()
							&& object.GetPlanet()->HasServices(isYours))
					{
						target = object.Position();
						break;
					}
			}
		}

		if(isUsingJumpDrive)
		{
			Angle arrivalAngle;
			if(parent && parent->GetSystem() == GetSystem())
			{
				Point parentPosition = parent->position - target;
				double maxAngleOffset = HYPER_D / parentPosition.Length() * TO_DEG;
				arrivalAngle = Angle(parentPosition) + Angle::Random(maxAngleOffset) - maxAngleOffset / 2;
			}
			else
				arrivalAngle = Angle::Random();
			position = target + arrivalAngle.Unit() * (300. * (Random::Real() + 1.) + extraArrivalDistance);
			return true;
		}

		// Have all ships exit hyperspace at the same distance so that
		// your escorts always stay with you.
		double distance = HYPER_EXIT_DISTANCE + HYPER_D + extraArrivalDistance;
		position = (target - distance * angle.Unit());
		position += hyperspaceOffset;
		// Make sure your velocity is in exactly the direction you are
		// traveling in, so that when you decelerate there will not be a
		// sudden shift in direction at the end.
		velocity = velocity.Length() * angle.Unit();
	}
	if(!isUsingJumpDrive)
	{
		velocity += (HYPER_A * direction) * angle.Unit();
		if(!hyperspaceSystem)
		{
			// Exit hyperspace far enough from the planet to be able to land.
			// This does not take drag into account, so it is always an over-
			// estimate of how long it will take to stop.
			// We start decelerating after rotating about 150 degrees (that
			// is, about acos(.8) from the proper angle). So:
			// Stopping distance = .5*a*(v/a)^2 + (150/turn)*v.
			// Exit distance = HYPER_D + .25 * v^2 = stopping distance.
			double exitV = max(HYPER_A, MaxVelocity());
			double a = (.5 / Acceleration() - .25);
			double b = 150. / TurnRate();
			double discriminant = b * b - 4. * a * -HYPER_D;
			if(discriminant > 0.)
			{
				double altV = (-b + sqrt(discriminant)) / (2. * a);
				if(altV > 0. && altV < exitV)
					exitV = altV;
			}
			// If current velocity is less than or equal to targeted velocity
			// consider the hyperspace exit done.
			const Point facingUnit = angle.Unit();
			if(velocity.Dot(facingUnit) <= exitV)
			{
				velocity = facingUnit * exitV;
				hyperspaceCount = 0;
			}
		}
	}
	position += velocity;
	if(GetParent() && GetParent()->currentSystem == currentSystem)
	{
		hyperspaceOffset = position - GetParent()->position;
		double length = hyperspaceOffset.Length();
		if(length > 1000.)
			hyperspaceOffset *= 1000. / length;
	}
	// For inertialess flight ships, convert the velocity to the
	// corresponding throttle that creates that much velocity.
	if(InertialessMovement())
	{
		inertialessThrottle = min(1., velocity.Length() / MaxVelocity());
		// The ship starts moving under its own engine power after
		// exiting hyperspace, so remove the velocity that was being
		// applied by this function and let DoMovement take over.
		if(!hyperspaceCount)
		{
			velocity = Point();
			negateThrottle = false;
		}
	}

	return true;
}



bool Ship::DoLandingLogic()
{
	if(!landingPlanet && zoom >= 1.f)
		return false;

	// Don't apply external acceleration while landing.
	acceleration = Point();

	// If a ship was disabled at the very moment it began landing, do not
	// allow it to continue landing.
	if(isDisabled)
		landingPlanet = nullptr;

	float landingSpeed = cache.landingSpeed > 0 ? cache.landingSpeed : .02f;
	// Special ships do not disappear forever when they land; they
	// just slowly refuel.
	if(landingPlanet && zoom)
	{
		// Move the ship toward the center of the planet while landing.
		if(GetTargetStellar())
			position = .97 * position + .03 * GetTargetStellar()->Position();
		zoom -= landingSpeed;
		if(zoom <= 0.f)
		{
			// If this is not a special ship, it ceases to exist when it
			// lands on a true planet. If this is a wormhole, the ship is
			// instantly transported.
			if(landingPlanet->IsWormhole())
			{
				SetSystem(&landingPlanet->GetWormhole()->WormholeDestination(*currentSystem));
				for(const StellarObject &object : currentSystem->Objects())
					if(object.GetPlanet() == landingPlanet)
						position = object.Position();
				SetTargetStellar(nullptr);
				SetTargetSystem(nullptr);
				landingPlanet = nullptr;
			}
			else if(!isSpecial || personality.IsFleeing())
			{
				bool escortsLanded = true;
				for(const auto &it : escorts)
				{
					const auto escort = it.lock();
					// Check if escorts are also landed, destroyed, disabled, or being carried.
					if(!escort || escort->IsDestroyed() || escort->IsDisabled() || escort->zoom == 0.f
							|| !escort->GetSystem())
						continue;
					escortsLanded = false;
					break;
				}
				if(escortsLanded)
					MarkForRemoval();
				return true;
			}

			SetTargetAsteroid(nullptr);
			SetTargetFlotsam(nullptr);
			SetTargetShip(nullptr);
			SetTargetStellar(nullptr);
			inertialessThrottle = 0.;

			zoom = 0.f;
		}
	}
	// Only refuel if this planet has a spaceport.
	else if(levels.fuel >= MaxFuel()
			|| !landingPlanet
			|| !landingPlanet->GetPort().CanRecharge(Port::RechargeType::Fuel, isYours))
	{
		zoom = min(1.f, zoom + landingSpeed);
		landingPlanet = nullptr;
	}
	else
		levels.fuel = min(levels.fuel + 1., MaxFuel());

	// Move the ship at the velocity it had when it began landing, but
	// scaled based on how small it is now.
	if(zoom > 0.f)
		position += velocity * zoom;
	// For inertialess flight ships, convert the launch velocity to the
	// corresponding throttle that creates that much velocity.
	if(InertialessMovement())
	{
		inertialessThrottle = velocity.Length() / MaxVelocity();
		// The ship starts moving under its own engine power after
		// it finishes taking off, so remove the velocity that was being
		// applied by this function and let DoMovement take over.
		if(zoom == 1.)
		{
			velocity = Point();
			negateThrottle = false;
		}
	}

	return true;
}



void Ship::DoInitializeMovement()
{
	// If you're disabled, you can't initiate landing or jumping.
	if(isDisabled)
		return;

	if(commands.Has(Command::LAND) && CanLand())
		landingPlanet = GetTargetStellar()->GetPlanet();
	else if(commands.Has(Command::JUMP) && IsReadyToJump())
	{
		hyperspaceSystem = GetTargetSystem();
		auto [jumpType, fuelCost, travelFrames] = navigation.GetCheapestJump(hyperspaceSystem);
		isUsingJumpDrive = (jumpType == JumpType::JUMP_DRIVE);
		hyperspaceFuelCost = fuelCost;
		hyperspaceTravelFrames = travelFrames;
	}
}



void Ship::StepPilot()
{
	int requiredCrew = RequiredCrew();

	if(pilotError)
		--pilotError;
	else if(pilotOkay)
		--pilotOkay;
	else if(isDisabled)
	{
		// If the ship is disabled, don't show a warning message due to missing crew.
	}
	else if(requiredCrew && static_cast<int>(Random::Int(requiredCrew)) >= Crew())
	{
		pilotError = 30;
		if(isYours || personality.IsEscort())
		{
			if(!parent.lock())
				Messages::Add(*GameData::Messages().Get("undercrewed flagship"));
			else if(Preferences::Has(Preferences::HUD_EXTRA_STATUS_MSGS))
				Messages::Add({"The " + givenName + " is moving erratically because there are not enough crew to pilot it.",
					GameData::MessageCategories().Get("low")});
		}
	}
	else
		pilotOkay = 30;
}



// This ship is not landing or entering hyperspace. So, move it. If it is
// disabled, all it can do is slow down to a stop.
void Ship::DoMovement(bool &isUsingAfterburner)
{
	isUsingAfterburner = false;

	double mass = InertialMass();
	double dragForce = DragForce();
	double maxVelocity = MaxVelocity();
	double slowMultiplier = SlownessModifier();

	bool inertialess = InertialessMovement();
	const ResourceLevels &inertialessFlightCost = cache.inertialessFlightCost;

	// Ships that can't move due to being disabled or a lack of energy should drift to a stop.
	bool drift = isDisabled || NeedsEnergy();
	if(drift)
	{
		velocity *= 1. - dragForce;
		inertialessThrottle = 0.;
	}
	else if(inertialess && inertialessThrottle)
	{
		// Remove the influence that inertialess flight had on the previous frame's velocity.
		// Do this before movement handling this frame changes the throttle or facing angle.
		if(negateThrottle)
			velocity -= maxVelocity * inertialessThrottle * angle.Unit();
		// If the ship doesn't have enough resources to expend on inertialess flight,
		// then force a back command to slow down and reduce the flight cost. If the ship
		// continues to not have enough resources, then this will eventually bring it to
		// a stop.
		if(!AvailableResources().CanExpend(inertialessFlightCost * inertialessThrottle))
		{
			commands.Set(Command::BACK);
			commands.Clear(Command::FORWARD);
		}
	}

	// Handle movement commands.
	if(!drift && !pilotError)
	{
		// Handle turning.
		if(commands.Turn())
		{
			// Check if we are able to turn.
			const ResourceLevels &turnCost = cache.turnCost;
			// This is the maximum amount of throttle that can be sent to the turn
			// given the cost of turning and the available resources.
			double maxTurnThrottle = AvailableResources().FractionalUsage(turnCost);
			// The actual amount of throttle applied is whichever is lower between
			// the max available and the command being received.
			commands.SetTurn(copysign(min(fabs(commands.Turn()), maxTurnThrottle), commands.Turn()));
			if(commands.Turn())
			{
				isSteering = true;
				steeringDirection = commands.Turn();
				IncrementThrusterHeld(steeringDirection < 0. ? ThrustKind::LEFT : ThrustKind::RIGHT);
				// If turning at a fraction of the full rate (either from lack of
				// energy or because of tracking a target), only consume a fraction
				// of the turning energy and produce a fraction of the heat.
				levels.Damage(turnCost, fabs(commands.Turn()));
				Turn(commands.Turn() * TurnRate() * slowMultiplier);
			}
		}

		// Handle thrusting.
		double thrustCommand = commands.Has(Command::FORWARD) - commands.Has(Command::BACK);
		bool hasThrust = false;
		if(thrustCommand)
		{
			if(inertialess)
			{
				hasThrust = true;
				isThrusting = (thrustCommand > 0.);
				isReversing = !isThrusting;
				// The thrust commands increase or decrease the throttle on inertialess thrusters instead
				// of acting on acceleration.
				inertialessThrottle += InertialessThrottleStep(!isThrusting) * slowMultiplier;
				inertialessThrottle = clamp(inertialessThrottle, 0., 1.);
				// Interpret bringing the throttle to 0 as a stop command so that the
				// code further down to cheat off any final velocity runs.
				if(!inertialessThrottle && isReversing)
					commands.Set(Command::STOP);
			}
			else
			{
				// Check if we are able to apply this thrust.
				const ResourceLevels &thrustCost = (thrustCommand > 0.) ? cache.thrustCost : cache.reverseThrustCost;
				thrustCommand *= AvailableResources().FractionalUsage(thrustCost);
				if(thrustCommand)
				{
					// If a reverse thrust is commanded and the capability does not
					// exist, ignore it (do not even slow under drag).
					isThrusting = (thrustCommand > 0.);
					isReversing = !isThrusting && cache.reverseThrust;
					double thrust = isThrusting ? cache.thrust : cache.reverseThrust;
					hasThrust = thrust;
					IncrementThrusterHeld(isReversing ? ThrustKind::REVERSE : ThrustKind::FORWARD);
					if(hasThrust)
					{
						levels.Damage(thrustCost, fabs(thrustCommand));
						acceleration += angle.Unit() * thrustCommand * cache.accelerationMult * thrust / mass;
					}
				}
			}
		}

		// Handle the afterburner. If a forward command was sent and the ship has no forward thrusters,
		// treat it as an afterburner command.
		if((commands.Has(Command::AFTERBURNER) || (isThrusting && !hasThrust)) && !CannotAct(ActionType::AFTERBURNER))
		{
			const ResourceLevels &afterburnerCost = cache.afterburnerThrustCost;
			double thrust = cache.afterburnerThrust;
			if(thrust && AvailableResources().CanExpend(afterburnerCost))
			{
				levels.Damage(afterburnerCost);
				acceleration += angle.Unit() * cache.accelerationMult * thrust / mass;

				// Only create the afterburner effects if the ship is in the player's system.
				isUsingAfterburner = !forget;
			}
		}
	}

	// Apply inertialess thrust prior to applying acceleration, so that the velocity
	// from inertialess throttling can be used in the drag acceleration calculation.
	if(inertialess && !drift)
	{
		// A ship with inertialess movement bleeds any velocity that doesn't come from the
		// inertialess thrusters. Without this, an inertialess ship would continually accrue
		// velocity from external forces due to the inertialess velocity not acting upon
		// acceleration. This is done prior to handling this frame's acceleration so that
		// we're only bleeding last frame's external velocity.
		// This drag force is increased at low throttle.
		velocity *= max(0., 1. - dragForce * (1. + (1. - inertialessThrottle)));
		if(inertialessThrottle)
		{
			// Inertialess thrust is velocity applied toward the facing direction.
			velocity += maxVelocity * inertialessThrottle * angle.Unit();
			// This velocity must be negated next frame.
			negateThrottle = true;
			// The inertialess flight cost is constantly spent and scales with the throttle,
			// even if no movement command was sent this frame. If the ship doesn't have
			// enough resources to fully expend on inertialess movement, then it'll be forced
			// to slow down next frame, as opposed to the speed dropping sharply at the loss of
			// resources.
			double scale = min(inertialessThrottle, AvailableResources().FractionalUsage(inertialessFlightCost));
			levels.Damage(inertialessFlightCost, scale);
		}
	}

	// Apply acceleration accrued from all sources this frame to the ship's velocity.
	if(acceleration)
	{
		acceleration *= slowMultiplier;
		// Acceleration multiplier needs to modify effective drag, otherwise it changes top speeds.
		Point dragAcceleration = acceleration - velocity * dragForce * cache.accelerationMult;
		// Make sure dragAcceleration has nonzero length, to avoid divide by zero.
		if(dragAcceleration)
		{
			// What direction will the net acceleration be if this drag is applied?
			// If the net acceleration will be opposite the thrust, do not apply drag.
			dragAcceleration *= .5 * (acceleration.Unit().Dot(dragAcceleration.Unit()) + 1.);

			// A ship can only "cheat" to stop if it is moving slow enough that
			// it could stop completely this frame. This is to avoid overshooting
			// when trying to stop and ending up headed in the other direction.
			if(commands.Has(Command::STOP))
			{
				if(cache.instantBraking)
				{
					velocity = Point();
					inertialessThrottle = 0.;
					dragAcceleration = Point();
				}
				else
				{
					// How much acceleration would it take to come to a stop in the
					// direction normal to the ship's current facing? This is only
					// possible if the acceleration plus drag vector is in the
					// opposite direction from the velocity vector when both are
					// projected onto the current facing vector, and the acceleration
					// vector is the larger of the two.
					double vNormal = velocity.Dot(angle.Unit());
					double aNormal = dragAcceleration.Dot(angle.Unit());
					if((aNormal > 0.) != (vNormal > 0.) && fabs(aNormal) > fabs(vNormal))
						dragAcceleration = -vNormal * angle.Unit();
				}
			}
			velocity += dragAcceleration;
		}
		acceleration = Point();
	}
}



void Ship::StepTargeting()
{
	// Boarding:
	shared_ptr<const Ship> target = GetTargetShip();
	// If this is a fighter or drone and it is not assisting someone at the
	// moment, its boarding target should be its parent ship.
	// Unless the player uses a fighter as their flagship and is boarding an enemy ship.
	if(CanBeCarried() && !(target && (target == GetShipToAssist() || isYours)))
		target = GetParent();
	if(target && !isDisabled)
	{
		Point dp = (target->position - position);
		double distance = dp.Length();
		Point dv = (target->velocity - velocity);
		double speed = dv.Length();
		isBoarding = (distance < 50. && speed < 1. && commands.Has(Command::BOARD));
		if(isBoarding && !CanBeCarried())
		{
			if(!target->IsDisabled() && government->IsEnemy(target->government))
				isBoarding = false;
			else if(target->IsDestroyed() || target->IsLanding() || target->IsHyperspacing()
					|| target->GetSystem() != GetSystem())
				isBoarding = false;
		}
		if(isBoarding && !pilotError)
		{
			inertialessThrottle = 0.;
			Angle facing = angle;
			bool left = target->Unit().Cross(facing.Unit()) < 0.;
			double turn = left - !left;

			// Check if the ship will still be pointing to the same side of the target
			// angle if it turns by this amount.
			facing += TurnRate() * turn;
			bool stillLeft = target->Unit().Cross(facing.Unit()) < 0.;
			if(left != stillLeft)
				turn = 0.;
			angle += TurnRate() * turn;

			velocity += dv.Unit() * .1;
			position += dp.Unit() * .5;

			if(distance < 10. && speed < 1. && ((CanBeCarried() && government == target->government) || !turn))
			{
				if(cloak && !cache.canBoardWhileCloaked)
				{
					// Allow the player to get all the way to the end of the
					// boarding sequence (including locking on to the ship) but
					// not to actually board, if they are cloaked, except if they have "cloaked boarding".
					if(isYours)
						Messages::Add(*GameData::Messages().Get("cannot board while cloaked"));
				}
				else
				{
					isBoarding = false;
					if(!target->IsYours() && government->IsEnemy(target->government)
						&& Random::Real() < target->BoardSelfDestructChance())
					{
						if(isYours)
							Messages::Add({"The " + target->DisplayModelName() + " \"" + target->GivenName()
								+ "\" has activated its self-destruct mechanism.",
								GameData::MessageCategories().Get("high")});
						GetTargetShip()->SelfDestruct();
					}
					else
						hasBoarded = true;
				}
			}
		}
	}

	// Clear your target if it is destroyed. This is only important for NPCs,
	// because ordinary ships cease to exist once they are destroyed.
	target = GetTargetShip();
	if(target && target->IsDestroyed() && target->explosionEffects.has_value()
			&& target->explosionCount >= target->explosionEffects->TotalWeight())
		targetShip.reset();
}



void Ship::DoEngineVisuals(vector<Visual> &visuals, bool isUsingAfterburner) const
{
	if(isUsingAfterburner && !Attributes().AfterburnerEffects().empty())
	{
		double gimbalDirection = (Commands().Has(Command::FORWARD) || Commands().Has(Command::BACK))
			* -Commands().Turn();

		for(const EnginePoint &point : enginePoints)
		{
			Angle gimbal = Angle(gimbalDirection * point.gimbal.Degrees());
			Angle afterburnerAngle = angle + point.facing + gimbal;
			Point pos = angle.Rotate(point) * Zoom() + position;
			// Stream the afterburner effects outward in the direction the engines are facing.
			Point effectVelocity = velocity - 6. * afterburnerAngle.Unit();
			for(const auto &[effect, count] : Attributes().AfterburnerEffects())
				for(int i = 0; i < count; ++i)
					visuals.emplace_back(*effect, pos, effectVelocity, afterburnerAngle, Point{}, point.zoom);
		}
	}
}



bool Ship::RequiresMovementEnergy() const
{
	bool hasForwardThrust = InertialessMovement() || cache.thrust;
	return (InertialessMovement() ? cache.inertialessFlightCost.energy > 0. : cache.thrustCost.energy > 0.)
		|| (!hasForwardThrust && cache.reverseThrustCost.energy > 0.)
		|| cache.turnCost.energy > 0.
		|| (!hasForwardThrust && !cache.reverseThrust && cache.afterburnerThrustCost.energy > 0.);
}



// Add escorts to this ship. Escorts look to the parent ship for movement
// cues and try to stay with it when it lands or goes into hyperspace.
void Ship::AddEscort(Ship &ship)
{
	escorts.push_back(ship.weak_from_this());
}



void Ship::RemoveEscort(const Ship &ship)
{
	auto it = escorts.begin();
	while(it != escorts.end())
	{
		auto escort = it->lock();
		if(escort.get() == &ship)
		{
			it = escorts.erase(it);
			return;
		}
		++it;
	}
}



void Ship::CreateExplosion(vector<Visual> &visuals, bool spread)
{
	if(!HasSprite() || !GetMask().IsLoaded() || !explosionEffects.has_value() || explosionEffects->empty())
		return;

	// Pick a random point within the ship sprite. If it lands within the ship's
	// collision mask, create the explosion. Bail out if this loops enough times,
	// just in case we keep landing outside of the collision mask.
	for(int i = 0; i < 10; ++i)
	{
		Point point((Random::Real() - .5) * Width(),
			(Random::Real() - .5) * Height());
		if(GetMask().Contains(point, Angle()))
		{
			// Pick an explosion.
			const Effect *explosion = explosionEffects->Get();
			Point effectVelocity = velocity;
			if(spread)
			{
				double scale = .04 * (Width() + Height());
				effectVelocity += Angle::Random().Unit() * (scale * Random::Real());
			}
			visuals.emplace_back(*explosion, angle.Rotate(point) + position, effectVelocity, angle);
			++explosionCount;
			return;
		}
	}
}



double Ship::CalculateAttraction() const
{
	return max(0., .4 * sqrt(cache.cargoSpace) - 1.8);
}



double Ship::CalculateDeterrence() const
{
	double tempDeterrence = 0.;
	for(const Hardpoint &hardpoint : Weapons())
	{
		const Weapon *weapon = hardpoint.GetWeapon();
		if(weapon)
		{
			// 1 DoT damage of type X = 100 damage of type X over an extended period of time
			// (~95 damage after 5 seconds, ~99 damage after 8 seconds). Therefore, multiply
			// DoT damage types by 100. Disruption, scrambling, and slowing don't have an
			// analogous instantaneous damage type, but still just multiply them by 100 to
			// stay consistent.

			// Compare the relative damage types to the strength of the firing ship, since we
			// have nothing else to reasonably compare against.

			// Shield and hull damage are the primary damage types that dictate combat, so
			// consider the full damage dealt by these types for the strength of a weapon.
			double shieldFactor = weapon->ShieldDamage()
					+ weapon->RelativeShieldDamage() * MaxShields()
					+ weapon->DischargeDamage() * 100.;
			double hullFactor = weapon->HullDamage()
					+ weapon->RelativeHullDamage() * MaxHull()
					+ weapon->CorrosionDamage() * 100.;

		// Other damage types don't outright destroy ships, so they aren't considered
		// as heavily in the strength of a weapon.
		double energyFactor = weapon->EnergyDamage()
				+ weapon->RelativeEnergyDamage() * MaxEnergy()
				+ weapon->IonDamage() * 100.;
		double heatFactor = weapon->HeatDamage()
				+ weapon->RelativeHeatDamage() * MaxHeat()
				+ weapon->BurnDamage() * 100.;
		double fuelFactor = weapon->FuelDamage()
				+ weapon->RelativeFuelDamage() * MaxFuel()
				+ weapon->LeakDamage() * 100.;
		double scramblingFactor = weapon->ScramblingDamage() * 100.;
		double slowingFactor = weapon->SlowingDamage() * 100.;
		double disruptionFactor = weapon->DisruptionDamage() * 100.;

			// Disabled and asteroid damage are ignored because they don't matter in combat.

			double strength = shieldFactor + hullFactor + 0.2 * (energyFactor + heatFactor + fuelFactor
					+ scramblingFactor + slowingFactor + disruptionFactor);
			tempDeterrence += .12 * strength / weapon->Reload();
		}
	}
	return tempDeterrence;
}



void Ship::IncrementThrusterHeld(Ship::ThrustKind kind)
{
	uint8_t &heldFrame = thrustHeldFrames[static_cast<size_t>(kind)];
	heldFrame = min(MAX_THRUST_HELD_FRAMES, static_cast<uint8_t>(heldFrame + 2));
}



void Ship::JettisonOutfit(const Outfit *outfit, int count, bool wasAppeasing, PlayerInfo *player)
{
	// Jettisoned cargo must carry some of the ship's heat with it. Otherwise
	// jettisoning cargo would increase the ship's temperature.
	double mass = outfit->Mass();
	levels.heat -= count * mass * MAXIMUM_TEMPERATURE * HeatFraction();

	// If this outfit was jettisoned for the sake of appeasing an aggressor, don't
	// allow other ships of the same government to pick it up so that it can succeed
	// in distracting the aggressor.
	const Government *notForGov = wasAppeasing ? GetGovernment() : nullptr;

	const int perBox = (mass <= 0.) ? count : (mass > Flotsam::TONS_PER_BOX)
		? 1 : static_cast<int>(Flotsam::TONS_PER_BOX / mass);
	while(count > 0)
	{
		Jettison(make_shared<Flotsam>(outfit, (perBox < count) ? perBox : count, notForGov, player));
		count -= perBox;
	}
}



void Ship::Jettison(const shared_ptr<Flotsam> &toJettison)
{
	if(currentSystem)
	{
		jettisoned.emplace_back(toJettison);
		return;
	}
	// If this ship is currently being carried by another, transfer Flotsam to be jettisoned to the carrier.
	shared_ptr<Ship> carrier = parent.lock();
	if(!carrier)
		return;
	size_t bayIndex = 0;
	for(const auto &bay : carrier->Bays())
	{
		if(bay.ship.get() == this)
		{
			carrier->jettisonedFromBay.emplace_back(toJettison, bayIndex);
			break;
		}
		++bayIndex;
	}
}



void Ship::UpdateShieldRepairOutfit(const Outfit *outfit, bool erase)
{
	auto it = shieldRepairOutfits.find(outfit);
	if(it == shieldRepairOutfits.end() && !erase)
	{
		ResourceLevels cost;
		cost.energy = outfit->Get("shield energy");
		cost.heat = outfit->Get("shield heat");
		cost.fuel = outfit->Get("shield fuel");
		shieldRepairOutfits[outfit] = RepairOutfit(outfit->Get("shield generation"), cost, outfit->Get("shield delay"),
			outfit->Get("depleted shield delay"));
	}
	else if(it != shieldRepairOutfits.end() && erase)
		shieldRepairOutfits.erase(it);
}



void Ship::UpdateHullRepairOutfit(const Outfit *outfit, bool erase)
{
	auto it = hullRepairOutfits.find(outfit);
	if(it == hullRepairOutfits.end() && !erase)
	{
		ResourceLevels cost;
		cost.energy = outfit->Get("hull energy");
		cost.heat = outfit->Get("hull heat");
		cost.fuel = outfit->Get("hull fuel");
		hullRepairOutfits[outfit] = RepairOutfit(outfit->Get("hull repair rate"), cost, outfit->Get("repair delay"),
			outfit->Get("disabled repair delay"));
	}
	else if(it != hullRepairOutfits.end() && erase)
		hullRepairOutfits.erase(it);
}
