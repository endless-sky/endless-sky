/* Ship.h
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

#include "Entity.h"

#include "Angle.h"
#include "Armament.h"
#include "CargoHold.h"
#include "Command.h"
#include "Confusion.h"
#include "Drawable.h"
#include "EsUuid.h"
#include "FireCommand.h"
#include "Outfit.h"
#include "Paragraphs.h"
#include "Personality.h"
#include "Point.h"
#include "Port.h"
#include "ship/ShipAICache.h"
#include "ship/ShipAttributeCache.h"
#include "ShipEvent.h"
#include "ShipJumpNavigation.h"
#include "data_structures/WeightedList.h"

#include <array>
#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

class ConditionsStore;
class DamageDealt;
class DataNode;
class DataWriter;
class DrawList;
class Effect;
class Flotsam;
class FormationPattern;
class Government;
class Minable;
class Phrase;
class Planet;
class PlayerInfo;
class Projectile;
class StellarObject;
class Swizzle;
class System;
class Visual;



// Class representing a ship (either a model for sale or an instance of it). A
// ship's information can be saved to a file, so that it can later be read back
// in exactly the same state. The same class is used for the player's ship as
// for all other ships, so their capabilities are exactly the same  within the
// limits of what the AI knows how to command them to do.
class Ship : public Entity, public std::enable_shared_from_this<Ship> {
public:
	class Bay {
	public:
		Bay(double x, double y, std::string category) : point(x * .5, y * .5), category(std::move(category)) {}
		Bay(Bay &&) = default;
		Bay &operator=(Bay &&) = default;
		~Bay() = default;

		// Copying a bay does not copy the ship inside it.
		Bay(const Bay &b) : point(b.point), category(b.category), side(b.side),
			facing(b.facing), launchEffects(b.launchEffects) {}
		Bay &operator=(const Bay &b) { return *this = Bay(b); }

		Point point;
		std::shared_ptr<Ship> ship;
		std::string category;

		uint8_t side = 0;
		static constexpr uint8_t INSIDE = 0;
		static constexpr uint8_t OVER = 1;
		static constexpr uint8_t UNDER = 2;

		// The angle at which the carried ship will depart, relative to the carrying ship.
		Angle facing;

		// The launch effect(s) to be simultaneously played when the bay's ship launches.
		std::vector<const Effect *> launchEffects;
	};

	class EnginePoint : public Point {
	public:
		EnginePoint(Point pos, double zoom) : Point(pos), zoom(zoom) {}

		uint8_t side = 0;
		static constexpr uint8_t UNDER = 0;
		static constexpr uint8_t OVER = 1;

		uint8_t steering = 0;
		static constexpr uint8_t NONE = 0;
		static constexpr uint8_t LEFT = 1;
		static constexpr uint8_t RIGHT = 2;

		double zoom;
		Angle facing;
		Angle gimbal;
	};

	enum class ThrustKind {
		LEFT = 0,
		RIGHT = 1,
		FORWARD = 2,
		REVERSE = 3,
	};

	enum class CanFireResult {
		// Having no ammo or fuel may result in a sound effect being played.
		NO_AMMO,
		NO_FUEL,
		// Any other missing resource has no special effect.
		NO_RESOURCES,
		CAN_FIRE,
	};

	enum class PlacementSide {
		OVER = 0,
		UNDER
	};

	enum PlacementActivity {
		// The NONE value should be replaced with a default value if it wasn't replaced during loading.
		NONE = 0u,
		WHEN_ACTIVE = (1u << 0u),
		WHEN_DISABLED = (1u << 1u),
		WHEN_EXPLODING = (1u << 2u),
		ALWAYS_ON = WHEN_ACTIVE | WHEN_DISABLED | WHEN_EXPLODING,
	};

	enum class DecorBehavior {
		STATIC = 0,
		ROTATING,
		MOVING,
		TARGETING
	};

	// Decor is a sprite that appears somewhere on a ship, similar to a weapon hardpoint,
	// but without any functionality aside from aesthetics.
	class Decor {
	public:
		explicit Decor(const DataNode &node);
		void Save(DataWriter &out) const;

		Drawable sprite;
		Point position;
		Angle angle;
		DecorBehavior behavior = DecorBehavior::STATIC;
		PlacementSide side = PlacementSide::OVER;
		unsigned activity = PlacementActivity::NONE;
		double rotationSpeed = 0.;
		bool synced = false;
		int tick = 0;
		int delay = 0;
	};


public:
	// If a ship's velocity is below this value, the ship is considered stopped.
	static constexpr double VELOCITY_ZERO = .001;


public:
	Ship() = default;
	// Construct and Load() at the same time.
	Ship(const DataNode &node, const ConditionsStore *playerConditions);

	// Load data for a type of ship:
	void Load(const DataNode &node, const ConditionsStore *playerConditions);
	// When loading a ship, some of the outfits it lists may not have been
	// loaded yet. So, wait until everything has been loaded, then call this.
	void FinishLoading(bool isNewInstance);
	// Check that this ship model and all its outfits have been loaded.
	bool IsValid() const;
	// Save a full description of this ship, as currently configured.
	void Save(DataWriter &out) const;

	// Get the sprites referenced by this ship so that they can be loaded
	// if they aren't already.
	std::set<const Sprite *> WorldAssets() const;

	const EsUuid &UUID() const noexcept;
	// Explicitly set this ship's ID.
	void SetUUID(const EsUuid &id) const;

	// Get the name of this particular ship.
	const std::string &GivenName() const;
	void SetGivenName(const std::string &name);

	// Set / Get the name of this model of ship.
	void SetTrueModelName(const std::string &model);
	const std::string &TrueModelName() const;
	const std::string &DisplayModelName() const;
	const std::string &PluralModelName() const;
	// Get the name of this ship as a variant.
	const std::string &VariantName() const;
	// Get the variant name to be displayed on the Shipyard tab of the Map screen.
	const std::string &VariantMapShopName() const;
	// Get the generic noun (e.g. "ship") to be used when describing this ship.
	const std::string &Noun() const;
	// Get this ship's description.
	std::string Description() const;
	// Get the shipyard thumbnail for this ship.
	const Drawable &Thumbnail() const;
	// Get this ship's cost.
	int64_t Cost() const;
	int64_t ChassisCost() const;
	int64_t Strength() const;
	// Get the attraction and deterrence of this ship, for pirate raids.
	// This is only useful for the player's ships.
	double Attraction() const;
	double Deterrence() const;
	// Get whether this ship should be locked when captured, as well as
	// any factors altering its ability to be rewired.
	bool CannotUnlock() const;
	bool NeverLocked() const;
	// Set / Get whether this ship was damaged as a result of boarding,
	// as well as the cost to repair that damage.
	void SetLock(bool lock);
	bool IsLocked() const;
	double RewiringMultiplier() const;
	int64_t RewiringCost() const;

	// Check if this ship is configured in such a way that it would be difficult
	// or impossible to fly.
	std::vector<std::string> FlightCheck() const;

	void SetPosition(Point position);
	void SetVelocity(Point velocity);
	void SetFacing(Angle angle);
	// When creating a new ship, you must set the following:
	void Place(Point position = Point(), Point velocity = Point(), Angle angle = Angle(), bool isDeparting = true);
	void SetSystem(const System *system);
	void SetPlanet(const Planet *planet);
	void SetGovernment(const Government *government);
	void SetIsSpecial(bool special = true);
	bool IsSpecial() const;
	void SetIsPlaced(bool placed = true);
	bool IsPlaced() const;
	void SetSkipRecharging(bool skipRecharging = true);
	bool IsSkipRecharging() const;

	// If a ship belongs to the player, the player can give it commands.
	void SetIsYours(bool yours = true);
	bool IsYours() const;
	// A parked ship stays on a planet and requires no daily salary payments.
	void SetIsParked(bool parked = true);
	bool IsParked() const;
	// The player can selectively deploy their carried ships, rather than just all / none.
	void SetDeployOrder(bool shouldDeploy = true);
	bool HasDeployOrder() const;
	// Deployed ships may automatically recall themselves when damaged, unless the player
	// force deploys them.
	void SetForceDeploy(bool forceDeploy = true);
	bool HasForceDeploy() const;

	// Access the ship's personality, which affects how the AI behaves.
	const Personality &GetPersonality() const;
	void SetPersonality(const Personality &other);
	// Access the ship's confusion.
	const Confusion &GetConfusion() const;
	// If this ship changes governments, its confusion also needs to be updated.
	// Confusion from personality takes precedence over confusion from government.
	void ResetConfusion();
	// Get a random hail message, or set the object used to generate them. If no
	// object is given the government's default will be used.
	const Phrase *GetHailPhrase() const;
	void SetHailPhrase(const Phrase &phrase);
	std::string GetHail() const;
	bool CanSendHail(const PlayerInfo &player, bool allowUntranslated = false) const;

	// Access the ship's AI cache, containing the range and expected AI behavior for this ship.
	const ShipAICache &GetAICache() const;
	// Updates the AI and navigation caches. If the ship's mass hasn't changed,
	// reuses some of the previous values.
	void UpdateCaches(bool massLessChange = false);

	// Set the commands for this ship to follow this timestep.
	void SetCommands(const Command &command);
	void SetCommands(const FireCommand &firingCommand);
	const Command &Commands() const;
	const FireCommand &FiringCommands() const noexcept;
	// Move this ship. A ship may create effects as it moves, in particular if
	// it is in the process of blowing up.
	void Move(std::vector<Visual> &visuals, std::list<std::shared_ptr<Flotsam>> &flotsam);
	// Each ship is drawn as an entire stack of sprites, including hardpoint sprites,
	// engine flares, and any fighters it is carrying externally.
	// This first function uses the ship's position in space. The second uses the given positioning.
	// Provide a nullopt visuals optional to the second function for drawing a ship in the UI.
	void Draw(DrawList &draw, std::vector<Visual> &visuals) const;
	// TODO: std::reference_wrapper<T> can be replaced with T& in C++26.
	void Draw(DrawList &draw, std::optional<std::reference_wrapper<std::vector<Visual>>> visuals, const Point &pos,
		const Angle &facing, float zoom, std::optional<double> parentCloakState = std::nullopt) const;

	// Launch any ships that are ready to launch.
	void Launch(std::list<std::shared_ptr<Ship>> &ships, std::vector<Visual> &visuals);
	// Check if this ship is boarding another ship. If it is, it either plunders
	// it or, if this is a player ship, returns the ship it is plundering so a
	// plunder dialog can be displayed.
	std::shared_ptr<Ship> Board(bool autoPlunder, bool nonDocking);
	// The odds of this ship self destructing when boarded
	// or when starting a capture attempt against it.
	double BoardSelfDestructChance() const;
	double CaptureSelfDestructChance() const;
	// Scan the target, if able and commanded to. Return a ShipEvent bitmask
	// giving the types of scan that succeeded.
	int Scan(const PlayerInfo &player);
	// Find out what fraction of the scan is complete.
	double CargoScanFraction() const;
	double OutfitScanFraction() const;

	// Fire any primary or secondary weapons that are ready to fire. Determines
	// if any special weapons (e.g. anti-missile, tractor beam) are ready to fire.
	// The firing of special weapons is handled separately.
	void Fire(std::vector<Projectile> &projectiles, std::vector<Visual> &visuals, std::vector<int> *emptySoundsTimer);
	// Return true if any anti-missile or tractor beam systems are ready to fire.
	bool HasAntiMissile() const;
	bool HasTractorBeam() const;
	// Fire an anti-missile at the given missile. Returns true if the missile was killed.
	bool FireAntiMissile(const Projectile &projectile, std::vector<Visual> &visuals);
	// Fire tractor beams at the given flotsam. Returns a Point representing the net
	// pull on the flotsam from this ship's tractor beams.
	Point FireTractorBeam(const Flotsam &flotsam, std::vector<Visual> &visuals);

	// Get the system this ship is in. Set to nullptr if the ship is being carried.
	const System *GetSystem() const;
	// Get the system this ship is in. If being carried, gets the parent's system.
	const System *GetActualSystem() const;
	// If the ship is landed, get the planet it has landed on.
	const Planet *GetPlanet() const;

	// Check the status of this ship.
	bool IsCapturable() const;
	virtual bool IsTargetable() const override;
	bool IsOverheated() const;
	bool IsIonized() const;
	virtual bool IsDisabled() const override;
	bool IsBoarding() const;
	bool IsLanding() const;
	bool IsFleeing() const;
	// Check if this ship is currently able to begin landing on its target.
	bool CanLand() const;
	// What kind of action this is we are trying to do.
	enum class ActionType {AFTERBURNER, BOARD, COMMUNICATION, FIRE, PICKUP, SCAN};
	// Check if some condition is keeping this ship from acting. (That is, it is
	// landing, hyperspacing, cloaking without "cloaked ActionType", disabled, or under-crewed.)
	bool CannotAct(ActionType actionType) const;
	// Get the degree to which this ship is cloaked. 1 means fully cloaked; 0 means fully visible.
	// Depending on its "cloaking ..." attributes the ship will be unable to shoot, will not be seen on radar...
	double Cloaking() const override;
	bool IsCloaked() const override;
	// If this ship is capable of cloaking, make it fully cloaked.
	void SetCloaked();
	// The amount of cloaking this ship can do, per frame.
	double CloakingSpeed() const;
	// If this ship should be immune to the next damage caused.
	bool Phases(Projectile &projectile) const;
	// Check if this ship is entering (rather than leaving) hyperspace.
	bool IsEnteringHyperspace() const;
	// Check if this ship is entering or leaving hyperspace.
	bool IsHyperspacing() const;
	double GetHyperspaceFraction() const;
	// Check if this ship is hyperspacing, specifically via a jump drive.
	bool IsUsingJumpDrive() const;
	// Fuel already used for ongoing hyperspace movement.
	double FuelUsedForHyperspacing() const;
	// Check if this ship is currently able to enter hyperspace to it target.
	bool IsReadyToJump(bool waitingIsReady = false) const;
	// Check if this ship is allowed to land on this planet, accounting for its personality.
	bool IsRestrictedFrom(const Planet &planet) const;
	// Check if this ship is allowed to enter this system, accounting for its personality.
	bool IsRestrictedFrom(const System &system) const;
	// Get this ship's custom swizzle.
	const Swizzle *CustomSwizzle() const;

	// Check if the ship is thrusting. If so, the engine sound should be played.
	bool IsThrusting() const;
	bool IsReversing() const;
	bool IsSteering() const;
	// The direction that the ship is steering. If positive, the ship is steering right.
	// If negative, the ship is steering left.
	double SteeringDirection() const;
	// Get the points from which engine flares should be drawn.
	const std::vector<EnginePoint> &EnginePoints() const;
	const std::vector<EnginePoint> &ReverseEnginePoints() const;
	const std::vector<EnginePoint> &SteeringEnginePoints() const;

	const std::vector<Decor> &Decorations() const;

	// Make a ship disabled or destroyed, or bring back a destroyed ship.
	void Disable();
	void Destroy();
	void SelfDestruct();
	void Restore();
	bool IsDamaged() const;
	// Recharge and repair this ship (e.g. because it has landed).
	void Recharge(int rechargeType = Port::RechargeType::All, bool hireCrew = true);
	// Check if this ship is able to give the given ship enough fuel to jump.
	bool CanRefuel(const Ship &other) const;
	// Check if this ship can transfer sufficient energy to the other ship.
	bool CanGiveEnergy(const Ship &other) const;
	// Give the other ship enough fuel for it to jump.
	double TransferFuel(double amount, Ship *to);
	// Give the other ship some energy.
	double TransferEnergy(double amount, Ship *to);
	// Mark this ship as property of the given ship. Returns the number of crew transferred from the capturer.
	int WasCaptured(const std::shared_ptr<Ship> &capturer);
	// Clear all orders and targets this ship has (after capture or transfer of control).
	void ClearTargetsAndOrders();
	// Return events that happened recently, but haven't been handled by the Engine yet.
	// Events should be removed from the given list after they are handled.
	std::list<ShipEvent> &HandleEvents();

	// Returns the remaining damage timer, for the damage overlay.
	int DamageOverlayTimer() const;
	// Get this ship's jump navigation, which contains information about how
	// much it costs for this ship to jump, how far it can jump, and its possible
	// jump methods.
	const ShipJumpNavigation &JumpNavigation() const;
	// Get the number of jumps this ship can make before running out of fuel.
	// This depends on how much fuel it has and what sort of hyperdrive it uses.
	// This does not show accurate number of jumps remaining beyond 1.
	// If followParent is false, this ship will not follow the parent.
	int JumpsRemaining(bool followParent = true) const;
	bool NeedsFuel(bool followParent = true) const;
	// Checks whether this ship needs energy to function.
	bool NeedsEnergy() const;
	// Get the amount of fuel missing for the next jump (smart refueling)
	double JumpFuelMissing() const;
	// Get the heat level at idle.
	double IdleHeat() const;
	// Get the maximum heat level, in heat units (not temperature).
	double MaxHeat() const override;
	// Calculate the multiplier for cooling efficiency.
	double CoolingEfficiency() const;
	// Calculate the drag on this ship. The drag can be no greater than the mass.
	double Drag() const;
	// Calculate the drag force that this ship experiences. The drag force is the drag
	// divided by the mass, up to a value of 1.
	double DragForce() const;

	// How much this ship counts toward the player's fleet capacity.
	int FleetCost() const;
	// Access how many crew members this ship has or needs.
	int Crew() const;
	int RequiredCrew() const;
	// Get the reputational value of this ship's crew, which depends
	// on its crew size and "crew equivalent" attribute.
	int CrewValue() const;
	void AddCrew(int count);
	// Check if this is a ship that can be used as a flagship.
	bool CanBeFlagship() const;

	// Get this ship's combat width. Combat width determines how many
	// crew are involved in a single round of boarding combat.
	int CombatWidth() const;
	// Get any modifiers this ship applies to combat width.
	int AttackingWidth() const;
	int DefendingWidth() const;

	// Get this ship's movement characteristics.
	double Mass() const override;
	double InertialMass() const;
	double TurnRate() const;
	double MaxVelocity(bool withAfterburner = false) const;
	double MaxReverseVelocity() const;
	double Acceleration() const;
	double ReverseAcceleration() const;
	double ReverseThrust() const;
	// The rate at which low crew will cause piloting errors.
	// Used for estimating movement under the influence of low crew.
	double CrewErrorRate() const;
	// The reduction in this ship's acceleration and turn rate caused by accrued slowing.
	double SlownessModifier() const;
	// Inertialess flight characteristics:
	bool InertialessMovement() const;
	double InertialessThrottle() const;
	double InertialessThrottleStep(bool isBraking) const;

	double ThrustHeldFraction(ThrustKind kind) const;
	uint8_t ThrustHeldFrames(ThrustKind kind) const;

	// Apply a force to this ship, accelerating it. This might be from a weapon
	// impact, or from firing a weapon, for example.
	void ApplyForce(const Point &force, bool gravitational = false);

	// Check if this ship has bays to carry other ships.
	bool HasBays() const;
	// Check how many bays are not occupied at present. This does not check
	// whether one of your escorts plans to use that bay.
	int BaysFree(const std::string &category) const;
	// Check how many bays this ship has of a given category.
	int BaysTotal(const std::string &category) const;
	// Check if this ship has a bay free for the given other ship, and the
	// bay is not reserved for one of its existing escorts.
	bool CanCarry(const Ship &ship) const;
	// Check if this is a ship of a type that can be carried.
	bool CanBeCarried() const;
	// Move the given ship into one of the bays, if possible.
	bool Carry(const std::shared_ptr<Ship> &ship);
	// Empty the bays. If the carried ships are not special ships that are
	// saved in the player data, they will be deleted. Otherwise, they become
	// visible as ships landed on the same planet as their parent.
	void UnloadBays();
	// Get a list of any ships this ship is carrying.
	const std::vector<Bay> &Bays() const;
	// Adjust the positions and velocities of any visible carried fighters or
	// drones. If any are visible, return true.
	bool PositionFighters() const;

	// Get cargo information.
	CargoHold &Cargo();
	const CargoHold &Cargo() const;
	// Display box effects from jettisoning cargo or installed outfits.
	void Jettison(const std::string &commodity, int tons, bool wasAppeasing = false);
	void Jettison(const Outfit *outfit, int count, bool wasAppeasing = false, PlayerInfo *player = nullptr);
	void JettisonInstalled(const Outfit *outfit, int count, bool wasAppeasing = false, PlayerInfo *player = nullptr);

	// Get the attributes of this ship chassis before any outfits were added.
	const Outfit &BaseAttributes() const;
	// Get the list of all outfits installed in this ship.
	const std::map<const Outfit *, int> &Outfits() const;
	// Find out how many outfits of the given type this ship contains.
	int OutfitCount(const Outfit *outfit) const;
	// Add or remove outfits. (To remove, pass a negative number.)
	// Guards against removing more outfits than the ship has. Returns the number actually added or removed.
	int AddOutfit(const Outfit *outfit, int count);

	// Get the list of weapons.
	Armament &GetArmament();
	const std::vector<Hardpoint> &Weapons() const;
	// Check if we are able to fire the given weapon (i.e. there is enough
	// energy, ammo, and fuel to fire it).
	// Assume the weapon is valid.
	CanFireResult CanFire(const Weapon *weapon) const;
	// Fire the given weapon (i.e. deduct whatever energy, ammo, or fuel it uses
	// and add whatever heat it generates). Assume that CanFire() is true.
	void ExpendAmmo(const Weapon &weapon);

	// Each ship can have a target system (to travel to), a target planet (to
	// land on) and a target ship (to move to, and attack if hostile).
	std::shared_ptr<Ship> GetTargetShip() const;
	std::shared_ptr<Ship> GetShipToAssist() const;
	const StellarObject *GetTargetStellar() const;
	// Get ship's target system (it should always be one jump / wormhole pass away).
	const System *GetTargetSystem() const;
	// Mining target.
	std::shared_ptr<Minable> GetTargetAsteroid() const;
	std::shared_ptr<Flotsam> GetTargetFlotsam() const;
	const std::set<const Flotsam *> &GetTractorFlotsam() const;
	// Pattern to use when flying in a formation.
	const FormationPattern *GetFormationPattern() const;

	// Get a list of ships targeting this one.
	const std::vector<std::weak_ptr<Ship>> &GetShipsTargetingThis() const;
	// Get and update the total ship strength targeting this ship.
	double GetTargeterStrength() const;
	void UpdateTargeterStrength();

	// Mark this ship as fleeing.
	void SetFleeing(bool fleeing = true);

	// Set this ship's targets.
	void SetTargetShip(const std::shared_ptr<Ship> &ship);
	void SetShipToAssist(const std::weak_ptr<Ship> &ship);
	void SetTargetStellar(const StellarObject *object);
	// Set ship's target system (it should always be one jump / wormhole pass away).
	void SetTargetSystem(const System *system);
	// Mining target.
	void SetTargetAsteroid(const std::shared_ptr<Minable> &asteroid);
	void SetTargetFlotsam(const std::shared_ptr<Flotsam> &flotsam);
	// Pattern to use when flying in a formation (nullptr to clear formation).
	void SetFormationPattern(const FormationPattern *formation);

	bool CanPickUp(const Flotsam &flotsam) const;

	// Manage escorts. When you set this ship's parent, it will automatically
	// register itself as an escort of that ship, and unregister itself from any
	// previous parent it had.
	void SetParent(const std::shared_ptr<Ship> &ship);
	std::shared_ptr<Ship> GetParent() const;
	const std::vector<std::weak_ptr<Ship>> &GetEscorts() const;

	// How many AI steps has this ship been lingering?
	int GetLingerSteps() const;
	// The AI wants the ship to linger for one AI step.
	void Linger();

	// Check if this ship looks the same as another, based on model display names and outfits.
	bool Imitates(const Ship &other) const;

	// Access to various cached attributes
	double CargoScanPower() const;
	double OutfitScanPower() const;
	double AsteroidScanPower() const;
	double AtmosphereScan() const;
	bool Inscrutable() const;
	bool CanCommunicateWhileCloaked() const;

	// Whether this ship has an afterburner installed and it can be used. Does not consider
	// the resource cost of using the afterburner.
	bool CanUseAfterburner() const;
	bool ShouldUseAfterburner() const;

	bool SilentJumps() const;

	double CloakFuelCost() const;
	bool HasFuelForCloak() const;
	bool CanRecoverHullWhileCloaked() const;
	bool CanRecoverShieldsWhileCloaked() const;

	double TurretTurnMultiplier() const;

	// Whether this ship has decent enough fuel generation to support frequent usage of
	// weapons that require fuel to fire.
	bool SupportsFuelWeaponUsage() const;


protected:
	virtual void CacheAttributes() override;
	virtual int DoTakeDamage(const DamageDealt &damage, const Government *hitBy, bool wasDisabled,
		bool wasDestroyed) override;


private:
	// The hull may spring a "leak" (venting atmosphere, flames, blood, etc.)
	// when the ship is dying. Some leaks may also be for aesthetic purposes
	// while flying.
	class Leak {
	public:
		explicit Leak(const Effect *effect = nullptr) : effect(effect) {}

		const Effect *effect = nullptr;
		Point location;
		Angle angle;
		int openPeriod = 60;
		int closePeriod = 60;
		unsigned activity = PlacementActivity::NONE;
	};

	// A live spark is an effect which periodically appears over the surface of a ship.
	class LiveSpark {
	public:
		explicit LiveSpark(const DataNode &node);
		void Save(DataWriter &out) const;

		const Effect *effect = nullptr;
		int period = 1;
		int random = 0;
		double amount = 1;
		PlacementSide side = PlacementSide::OVER;
		unsigned activity = PlacementActivity::NONE;

		int tick = 0;
		int delay = 0;
	};

	// A live effect is an effect which periodically appears at a specific point on a ship.
	class LiveEffect {
	public:
		explicit LiveEffect(const DataNode &node);
		void Save(DataWriter &out) const;

		const Effect *effect = nullptr;
		Point position;
		Angle angle;
		int period = 1;
		int random = 0;
		int amount = 1;
		PlacementSide side = PlacementSide::OVER;
		unsigned activity = PlacementActivity::NONE;

		int tick = 0;
		int delay = 0;
	};

	// An outfit that triggers repairs to shield or hull, possibly with corresponding delays.
	class RepairOutfit {
	public:
		RepairOutfit() = default;
		RepairOutfit(double rate, const ResourceLevels &cost, int hitDelay, int longDelay)
			: rate(rate), cost(cost), hitDelay(hitDelay), longDelay(longDelay) {}

		void UpdateDelay(bool isLong);

		// The rate at which this outfit repairs the ship, and the cost of those repairs.
		double rate = 0.;
		ResourceLevels cost;
		// The delays until the repair outfit activates.
		// hitDelay is triggered when the ship takes damage, and longDelay when
		// shields are depleted (shield gen) or the ship is disabled (hull repair)
		int hitDelay = 0;
		int longDelay = 0;
		// This is the amount of delay that this outfit presently has. It is decremented
		// every frame that the ship tries to repair itself until reaching 0, at which
		// point this outfit becomes eligible to contribute to repairs.
		// All outfits of the same type share the same delay.
		int currentDelay = 0;
	};


private:
	// Various steps of Ship::Move:

	// Check if this ship has been in a different system from the player for so
	// long that it should be "forgotten." Also eliminate ships that have no
	// system set because they just entered a fighter bay. Clear the hyperspace
	// targets of ships that can't enter hyperspace.
	bool StepFlags();
	// Step ship destruction logic. Returns 1 if the ship has been destroyed, -1 if it is being
	// destroyed, or 0 otherwise.
	int StepDestroyed(std::vector<Visual> &visuals, std::list<std::shared_ptr<Flotsam>> &flotsam);
	void StepLeaks(PlacementActivity state);
	void StepLiveEffects();
	void StepDecorations(PlacementActivity state);
	void DoGeneration();
	void DoJettison(std::list<std::shared_ptr<Flotsam>> &flotsam);
	void DoCloakDecision();
	// Step hyperspace enter/exit logic. Returns true if ship is hyperspacing in or out.
	bool DoHyperspaceLogic(std::vector<Visual> &visuals);
	// Step landing logic. Returns true if the ship is landing or departing.
	bool DoLandingLogic();
	void DoInitializeMovement();
	void StepPilot();
	void DoMovement(bool &isUsingAfterburner);
	void StepTargeting();
	void DoEngineVisuals(std::vector<Visual> &visuals, bool isUsingAfterburner) const;

	// Whether this ship requires energy for movement.
	bool RequiresMovementEnergy() const;

	// Add or remove a ship from this ship's list of escorts.
	void AddEscort(Ship &ship);
	void RemoveEscort(const Ship &ship);
	// Create one of this ship's explosions, within its mask. The explosions can
	// either stay over the ship, or spread out if this is the final explosion.
	void CreateExplosion(std::vector<Visual> &visuals, bool spread = false);

	// Calculate the attraction and deterrence of this ship, for pirate raids.
	// This is only useful for the player's ships.
	double CalculateAttraction() const;
	double CalculateDeterrence() const;

	// Increment the duration a thruster direction has been held.
	void IncrementThrusterHeld(ThrustKind kind);

	// Helper functions for jettisoning flotsam.
	void JettisonOutfit(const Outfit *outfit, int count, bool wasAppeasing = false, PlayerInfo *player = nullptr);
	void Jettison(const std::shared_ptr<Flotsam> &toJettison);

	// Helper functions to update repair outfits.
	void UpdateShieldRepairOutfit(const Outfit *outfit, bool erase = false);
	void UpdateHullRepairOutfit(const Outfit *outfit, bool erase = false);


private:
	// Characteristics of the chassis:
	bool isDefined = false;
	const Ship *base = nullptr;
	std::string trueModelName;
	std::string displayModelName;
	std::string pluralModelName;
	std::string variantName;
	std::string variantMapShopName;
	std::string noun;
	Paragraphs description;
	Drawable thumbnail;
	// Characteristics of this particular ship:
	EsUuid uuid;
	std::string givenName;
	bool canBeCarried = false;
	bool cannotUnlock = false;
	bool neverLocked = false;
	std::optional<double> baseRewiringMultiplier;
	bool locked = false;

	bool isInSystem = true;
	// "Special" ships cannot be forgotten, and if they land on a planet, they
	// continue to exist and refuel instead of being deleted.
	bool isSpecial = false;
	// NPC, Fleet, and Engine can all update the placement of a ship when it is spawned.
	// By setting this to true, Engine won't overwrite the placements made by NPC or Fleet.
	bool isPlaced = false;
	// Engine will recharge ships when they are placed, but NPC or another class may have dealt
	// damage to the ship that should remain there. If this is true, Engine won't recharge the ship.
	bool isSkipRecharging = false;
	bool isYours = false;
	bool isParked = false;
	bool shouldDeploy = false;
	bool forceDeployed = false;
	bool isOverheated = false;
	bool isBoarding = false;
	bool hasBoarded = false;
	bool isFleeing = false;
	bool isThrusting = false;
	bool isReversing = false;
	bool isSteering = false;
	double steeringDirection = 0.;
	bool isCapturable = true;
	bool isInvisible = false;
	const Swizzle *customSwizzle = nullptr;
	double cloak = 0.;
	double cloakDisruption = 0.;
	// Cached values for figuring out when anti-missiles or tractor beams are in range.
	double antiMissileRange = 0.;
	double tractorBeamRange = 0.;
	double weaponRadius = 0.;
	// Cargo and outfit scanning takes time.
	double cargoScan = 0.;
	double outfitScan = 0.;

	double attraction = 0.;
	double deterrence = 0.;

	// Number of AI steps this ship has spent lingering
	int lingerSteps = 0;

	Command commands;
	FireCommand firingCommands;

	Personality personality;
	Confusion confusion;
	const Phrase *hail = nullptr;

	ShipAICache aiCache;
	ShipAttributeCache cache;
	ShipJumpNavigation navigation;

	// Installed outfits, cargo, etc.:
	Outfit baseAttributes;
	bool addAttributes = false;
	const Weapon *explosionWeapon = nullptr;
	std::map<const Outfit *, int> outfits;
	CargoHold cargo;
	std::list<std::shared_ptr<Flotsam>> jettisoned;
	std::list<std::pair<std::shared_ptr<Flotsam>, size_t>> jettisonedFromBay;

	std::vector<Bay> bays;
	// Cache the mass of carried ships to avoid repeatedly recomputing it.
	double carriedMass = 0.;

	std::vector<EnginePoint> enginePoints;
	std::vector<EnginePoint> reverseEnginePoints;
	std::vector<EnginePoint> steeringEnginePoints;
	Armament armament;

	// Timer for a disabled ship to repair itself.
	int disabledRecoveryCounter = 0;
	// Repair and generation outfits equipped (and their delays).
	std::map<const Outfit *, RepairOutfit> shieldRepairOutfits;
	std::map<const Outfit *, RepairOutfit> hullRepairOutfits;
	// Timer for a disabled ship to self destruct. When the ship is disabled,
	// this becomes a positive value and is decremented each frame until reaching
	// 0 and triggering the self destruct.
	int selfDestructCounter = 0;
	// Number of frames the damage overlay should be displayed, if any.
	int damageOverlayTimer = 0;
	// Acceleration can be created by engines, firing weapons, or weapon impacts.
	Point acceleration;
	// If the ship uses inertialess thrust, this is how much throttle is currently applied.
	// A value from 0 to 1 measuring how much of the maximum velocity should be applied
	// to the ship in its facing direction.
	double inertialessThrottle = 0.;
	// Each frame that inertialess thrust is provided, the influence of inertialess thrust
	// from the prior frame is removed before re-adding it with the latest facing angle.
	// This step is skipped if there was no inertialess thrust added in the previous frame,
	// such as when taking off from a planet or exiting hyperspace.
	bool negateThrottle = false;
	// The amount of time in frames that an engine has been on for.
	std::array<uint8_t, 4> thrustHeldFrames = {};

	std::optional<int> administrativeCost;
	int crew = 0;
	int pilotError = 0;
	int pilotOkay = 0;

	// Current status of this particular ship:
	const System *currentSystem = nullptr;
	// A Ship can be locked into one of three special states: landing,
	// hyperspacing, and exploding. Each one must track some special counters:
	const Planet *landingPlanet = nullptr;

	int hyperspaceCount = 0;
	const System *hyperspaceSystem = nullptr;
	bool isUsingJumpDrive = false;
	double hyperspaceFuelCost = 0.;
	int hyperspaceTravelFrames = 100;
	Point hyperspaceOffset;

	std::vector<Leak> leaks;
	std::vector<Leak> activeLeaks;

	bool syncedEffects = false;
	std::vector<LiveSpark> liveSparks;
	std::vector<LiveEffect> liveEffects;
	std::vector<Decor> decorations;

	// Explosions that happen when the ship is dying. The base effects come from the ship's hull.
	std::map<const Effect *, int> baseExplosionEffects;
	std::map<const Effect *, int> baseFinalExplosions;
	// The currently in-use explosions as the ship is dying. Can be populated by external sources
	// to overwrite the base effects, or will be populated from the base effects and effects from
	// installed outfits when the ship is destroyed.
	std::optional<WeightedList<const Effect *>> explosionEffects;
	std::optional<std::map<const Effect *, int>> finalExplosions;
	// The rate at which explosion effects are created. Increases every frame
	// that a ship is in the process of being destroyed but hasn't finished exploding.
	unsigned explosionRate = 0;
	// The explosions that have occurred so far. A ship creates explosions until
	// this count reaches the total weight of the explosion effects list above.
	unsigned explosionCount = 0;

	// Target ships, planets, systems, etc.
	std::weak_ptr<Ship> targetShip;
	std::weak_ptr<Ship> shipToAssist;
	const StellarObject *targetPlanet = nullptr;
	const System *targetSystem = nullptr;
	std::weak_ptr<Minable> targetAsteroid;
	std::weak_ptr<Flotsam> targetFlotsam;
	std::set<const Flotsam *> tractorFlotsam;
	const FormationPattern *formationPattern = nullptr;

	// Links between escorts and parents.
	std::vector<std::weak_ptr<Ship>> escorts;
	std::weak_ptr<Ship> parent;

	// List of enemy ships targeting this one.
	std::vector<std::weak_ptr<Ship>> targetingList;
	double targeterStrength = 0.;

	bool removeBays = false;

	// If this ship is disabled or dies as a result of something like corrosion damage,
	// attribute the event to the last government that hit this ship.
	const Government *lastHitBy = nullptr;
	std::list<ShipEvent> unhandledEvents;
};
