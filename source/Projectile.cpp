/* Projectile.cpp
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

#include "Projectile.h"

#include "Collision.h"
#include "CollisionType.h"
#include "Effect.h"
#include "Entity.h"
#include "HitHelper.h"
#include "Minable.h"
#include "pi.h"
#include "Random.h"
#include "Ship.h"
#include "Visual.h"
#include "Weapon.h"

#include <algorithm>
#include <cmath>

using namespace std;

namespace {
	// Get the current power of jamming at a specified range.
	double RangeFraction(double distance, double jamming)
	{
		return 1. - min(1., distance / (500. + sqrt(jamming) * 500.));
	}

	// Given the probability of losing a lock in five tries, check randomly
	// whether it should be lost on this try.
	bool Check(double probability, double base)
	{
		return (Random::Real() < base * probability);
	}

	// Returns if the missile is confused or not.
	bool ConfusedTracking(double tracking, double jamming, double distance)
	{
		if(!jamming)
			return Random::Real() > tracking;
		else
		{
			jamming = sqrt(jamming) * RangeFraction(distance, jamming);
			return Random::Real() > tracking / (1. + jamming);
		}
	}
}



Projectile::Projectile(const Ship &parent, Point position, Angle angle, const Weapon *weapon)
	: Body(weapon->ProjectileSprite(), position, parent.Velocity(), angle),
	weapon(weapon), parentShip(parent.weak_from_this()), lifetime(weapon->Lifetime())
{
	shared_ptr<Ship> targetShip = parent.GetTargetShip();
	target = targetShip ? static_pointer_cast<Entity>(targetShip)
		: static_pointer_cast<Entity>(parent.GetTargetAsteroid());

	government = parent.GetGovernment();
	hitsRemaining = weapon->PenetrationCount();

	// If you are boarding your target, do not fire on it.
	// A fire command sent while boarding is likely the result of
	// AutoFire trying to hit an untargeted hostile nearby while
	// this ship is boarding a friendly.
	if(parent.IsBoarding() || parent.Commands().Has(Command::BOARD))
		target.reset();

	cachedTarget = TargetPtr().get();
	if(cachedTarget)
	{
		targetGovernment = cachedTarget->GetGovernment();
		targetDisabled = cachedTarget->IsDisabled();
	}

	dV = this->angle.Unit() * (weapon->Velocity() + Random::Real() * weapon->RandomVelocity());
	velocity += dV;

	// If a random lifetime is specified, add a random amount up to that amount.
	if(weapon->RandomLifetime())
		lifetime += Random::Int(weapon->RandomLifetime() + 1);

	// Set an initial confusion turn direction.
	if(weapon->Homing() && cachedTarget)
	{
		confusionDirection = Random::Int(2) ? -1 : 1;
		CheckLock(*cachedTarget);
		CheckConfused(*cachedTarget);
	}
}



Projectile::Projectile(const Projectile &parent, const Point &offset, const Angle &angle, const Weapon *weapon)
	: Body(weapon->ProjectileSprite(), parent.position + parent.velocity + parent.angle.Rotate(offset),
	parent.velocity, parent.angle + angle),
	weapon(weapon), parentShip(parent.parentShip), target(parent.target), lifetime(weapon->Lifetime())
{
	government = parent.government;
	targetGovernment = parent.targetGovernment;
	targetDisabled = parent.targetDisabled;
	hitsRemaining = weapon->PenetrationCount();

	cachedTarget = TargetPtr().get();

	// Given that submunitions inherit the velocity of the parent projectile,
	// it is often the case that submunitions don't add any additional velocity.
	// But we still want inaccuracy to have an effect on submunitions. Because of
	// this, we tilt the velocity of submunitions in the direction of the inaccuracy.
	dV = this->angle.Unit() * (parent.dV.Length() + weapon->Velocity() + Random::Real() * weapon->RandomVelocity());
	velocity += dV - parent.dV;

	// If a random lifetime is specified, add a random amount up to that amount.
	if(weapon->RandomLifetime())
		lifetime += Random::Int(weapon->RandomLifetime() + 1);

	// Set an initial confusion turn direction.
	if(weapon->Homing() && cachedTarget)
	{
		confusionDirection = Random::Int(2) ? -1 : 1;
		CheckLock(*cachedTarget);
		CheckConfused(*cachedTarget);
	}
}



// Ship explosion.
Projectile::Projectile(const Point &position, const Angle &angle, const Weapon *weapon)
	: weapon(weapon), isShipExplosion(true)
{
	this->position = position;
	this->angle = angle;
}



// This returns false if it is time to delete this projectile.
void Projectile::Move(vector<Visual> &visuals, vector<Projectile> &projectiles)
{
	if(--lifetime <= 0)
	{
		if(death == DeathType::NATURAL || death == DeathType::ANTI_MISSILE)
		{
			// Create any death effects.
			// Place effects ahead of the projectile by 1.5x velocity. 1x comes from
			// the anticipated movement of the projectile on its frame of death, and
			// 0.5x comes from the behavior of BatchDrawList::Add drawing the projectile sprite
			// half way between its current position and its next position.
			Point effectPosition = position + 1.5 * velocity;
			for(const auto &[effect, count] : weapon->DieEffects())
				for(int i = 0; i < count; ++i)
					visuals.emplace_back(*effect, effectPosition, velocity, angle);
		}

		for(const auto &it : weapon->Submunitions())
		{
			if(!(it.spawnOn & death))
				continue;
			const Weapon *const subWeapon = it.weapon.get();
			if(!subWeapon)
				continue;
			for(size_t i = 0; i < it.count; ++i)
			{
				Angle inaccuracy = Distribution::GenerateInaccuracy(subWeapon->Inaccuracy(),
						subWeapon->InaccuracyDistribution());
				projectiles.emplace_back(*this, it.offset, it.facing + inaccuracy, subWeapon);
			}
		}
		MarkForRemoval();
		return;
	}
	// Spawn live effects. By using the current position of the projectile and not
	// adding any offset from the projectile's velocity, effects will appear to spawn
	// from behind the projectile, as by the time the effect is visible, the projectile
	// will have moved one frame forward from this position.
	for(const auto &[effect, period] : weapon->LiveEffects())
		if(!Random::Int(period))
			visuals.emplace_back(*effect, position, velocity, angle);

	// Check if the lock on the current target should be broken.
	const Entity *currentTarget = cachedTarget;
	if(currentTarget)
	{
		currentTarget = TargetPtr().get();
		if(ShouldBreakTarget(currentTarget))
		{
			BreakTarget();
			currentTarget = nullptr;
		}
	}

	double turn = weapon->Turn();
	double accel = weapon->Acceleration();
	bool homing = weapon->Homing();
	if(currentTarget && homing && !Random::Int(30))
	{
		CheckLock(*currentTarget);
		CheckConfused(*currentTarget);
	}
	if(turn)
	{
		// Update the confusion direction after the projectile turns about
		// 180 degrees away from its target.
		if(!Random::Int(ceil(180 / turn)))
			confusionDirection = Random::Int(2) ? -1 : 1;
		if(homing)
		{
			// Vector d is the direction we want to turn towards.
			Point d;
			bool isFacingAway = false;
			if(currentTarget)
			{
				d = currentTarget->Position() - position;
				isFacingAway = d.Dot(angle.Unit()) < 0.;
			}

			// The very dumbest of homing missiles lose their target if pointed
			// away from it.
			if(isFacingAway && weapon->HasBlindspot())
				target.reset();
			else if(currentTarget && hasLock)
			{
				Point unit = d.Unit();
				double drag = weapon->Drag();
				double trueVelocity = drag ? accel / drag : velocity.Length();
				double stepsToReach = d.Length() / trueVelocity;
				// At the highest homing level, compensate for target motion.
				if(weapon->Leading())
				{
					if(unit.Dot(currentTarget->Velocity()) < 0.)
					{
						// If the target is moving toward this projectile, the intercept
						// course is where the target and the projectile have the same
						// velocity normal to the distance between them.
						Point normal(unit.Y(), -unit.X());
						double vN = normal.Dot(currentTarget->Velocity());
						double vT = sqrt(max(0., trueVelocity * trueVelocity - vN * vN));
						d = vT * unit + vN * normal;
					}
					else
					{
						// Adjust the target's position based on where it will be when we
						// reach it (assuming we're pointed right towards it).
						d += stepsToReach * currentTarget->Velocity();
						stepsToReach = d.Length() / trueVelocity;
					}
					unit = d.Unit();
				}

				double cross = angle.Unit().Cross(unit);

				double desiredTurn = TO_DEG * asin(cross);
				if(fabs(desiredTurn) > turn)
					turn = copysign(turn, desiredTurn);
				else
					turn = desiredTurn;

				// Levels 3 and 4 stop accelerating when facing away.
				if(weapon->ThrottleControl())
				{
					double stepsToFace = desiredTurn / turn;

					// If you are facing away from the target, stop accelerating.
					if(stepsToFace * 1.5 > stepsToReach)
						accel = 0.;
				}
			}
			// Turn in a random direction if this weapon is confused.
			else if(isConfused)
				turn *= confusionDirection;
			// If a weapon is homing but has no target, do not turn it.
			else
				turn = 0.;
		}

		if(turn)
			angle += Angle(turn);
	}

	if(accel)
	{
		double d = 1. - weapon->Drag();
		Point a = accel * angle.Unit();
		velocity *= d;
		velocity += a;
		dV *= d;
		dV += a;
	}

	position += velocity;
	// Only measure the distance that this projectile traveled under its own
	// power, as opposed to including any velocity that came from the firing
	// ship.
	distanceTraveled += dV.Length();

	// If this projectile is now within its "split range," it should split into
	// sub-munitions next turn.
	if(currentTarget && (position - currentTarget->Position()).Length() < weapon->SplitRange())
		lifetime = 0;

	// A projectile will begin to fade out when the remaining lifetime is smaller
	// than the specified "fade out" time.
	if(lifetime < weapon->FadeOut())
		alpha = static_cast<double>(lifetime) / weapon->FadeOut();
}



// This projectile hit something. Create the explosion, if any. This also
// marks the projectile as needing deletion if it has run out of hits.
void Projectile::Collide(vector<Visual> &visuals, const Collision &collision)
{
	// Offset the placement position of effects by the projectile's velocity while
	// also accounting for the intersection clipping. Hit effects should appear from
	// the front of the projectile, and so are shifted forward by the full velocity
	// of the projectile.
	double intersection = collision.IntersectionRange();
	Point effectPosition = position + velocity * intersection;
	Point hitVelocity = collision.HitVelocity();
	for(const auto &[effect, count] : weapon->HitEffects())
		for(int i = 0; i < count; ++i)
			visuals.emplace_back(*effect, effectPosition, velocity, angle, hitVelocity);
	// The projectile dies if it has no hits remaining.
	if(--hitsRemaining == 0)
	{
		clip = intersection;
		lifetime = 0;
		death = collision.GetCollisionType() == CollisionType::EXPLOSION ? DeathType::EXPLOSION : DeathType::COLLISION;
	}
}



// Get the amount of clipping that should be applied when drawing this projectile.
double Projectile::Clip() const
{
	return clip;
}



// Get whether the lifetime on this projectile has run out.
bool Projectile::IsDead() const
{
	return lifetime <= 0;
}



// This projectile was killed, e.g. by an anti-missile system.
void Projectile::Kill()
{
	lifetime = 0;
	death = DeathType::ANTI_MISSILE;
}



// Find out if this is a missile, and if so, how strong it is (i.e. what
// chance an anti-missile shot has of destroying it).
int Projectile::MissileStrength() const
{
	return weapon->MissileStrength();
}



// Get information on the weapon that fired this projectile.
const Weapon &Projectile::GetWeapon() const
{
	return *weapon;
}



// Get information on how this projectile impacted a ship.
Projectile::ImpactInfo Projectile::GetInfo(double intersection) const
{
	// Account for the distance that this projectile traveled before intersecting
	// with the target.
	return ImpactInfo(*weapon, position + velocity * intersection, distanceTraveled + dV.Length() * intersection);
}



const weak_ptr<const Ship> &Projectile::ParentShip() const
{
	return parentShip;
}



const Entity *Projectile::Target() const
{
	return cachedTarget;
}



const Government *Projectile::TargetGovernment() const
{
	return targetGovernment;
}



shared_ptr<Entity> Projectile::TargetPtr() const
{
	return target.lock();
}



// Clear the targeting information on this projectile.
void Projectile::BreakTarget()
{
	target.reset();
	cachedTarget = nullptr;
	targetGovernment = nullptr;
	targetDisabled = false;
}



bool Projectile::ShouldBreakTarget(const Entity *target) const
{
	// The target no longer exists.
	if(!target)
		return true;
	// The target has become untargetable in some way (e.g. jumped out of the system or cloaked).
	if(!target->IsTargetable())
		return true;
	// The target has been captured by a different government.
	if(target->GetGovernment() != targetGovernment)
		return true;
	// The target has become disabled and this projectile shouldn't hit disabled targets.
	shared_ptr<const Ship> parent = parentShip.lock();
	if(target->EntityType() == Entity::Type::SHIP && !targetDisabled && target->IsDisabled()
			&& !HitHelper::IsValid(*static_cast<const Ship *>(target), parent.get(), weapon))
		return true;
	return false;
}



// TODO: add more conditions in the future. For example maybe proximity to stars
// and their brightness could could cause IR missiles to lose their locks more
// often, and dense asteroid fields could do the same for radar and optically
// guided missiles.
void Projectile::CheckLock(const Entity &target)
{
	static constexpr double RELOCK_RATE = .3;
	double base = hasLock ? 1. : RELOCK_RATE;
	hasLock = false;

	// For each tracking type, calculate the probability twice every second that a
	// lock will be lost.
	if(weapon->Tracking())
	{
		double lockChance = (weapon ->Tracking());
		double probability = lockChance / (RELOCK_RATE - (lockChance * RELOCK_RATE) + lockChance);
		hasLock |= Check(probability, base);
	}

	// Optical tracking is about 1.5% for an average interceptor (250 mass),
	// about 50% for an average medium warship (1000 mass),
	// and about 95% for an average heavy warship (2500 mass).
	// Optical jamming decreases the effective size of a ship.
	if(weapon->OpticalTracking())
	{
		double opticalJamming = target.IsDisabled() ? 0. : target.OpticalJamming();
		if(opticalJamming)
			opticalJamming *= RangeFraction(position.Distance(target.Position()), opticalJamming);
		double opticalSize = target.OpticalSize() / (1. + opticalJamming);
		double weight = opticalSize * opticalSize * opticalSize / 1e9;
		double lockChance = weapon->OpticalTracking() * weight / (1. + weight);
		double probability = lockChance / (RELOCK_RATE - (lockChance * RELOCK_RATE) + lockChance);
		hasLock |= Check(probability, base);
	}

	// Infrared tracking is zero when heat is zero and 100% when heat is full.
	// When the missile is at under 1/3 of its maximum range, tracking is
	// linearly increased by up to a factor of 3, representing the fact that the
	// wavelengths of IR radiation are easier to distinguish at closer distances.
	if(weapon->InfraredTracking())
	{
		double distance = position.Distance(target.Position());
		double shortRange = weapon->Range() * 0.33;
		double multiplier = 1.;
		if(distance <= shortRange)
			multiplier = 2. - distance / shortRange;
		double lockChance = weapon->InfraredTracking() * min(1., target.HeatFraction() * multiplier);
		double probability = lockChance / (RELOCK_RATE - (lockChance * RELOCK_RATE) + lockChance);
		hasLock |= Check(probability, base);
	}

	// Radar tracking depends on whether the target ship has jamming capabilities.
	// The jamming effect attenuates with range, and that range is affected by
	// the power of the jamming. Jamming of 2 will cause a sidewinder fired at
	// least 1200 units away from a maneuvering target to miss about 25% of the
	// time. Jamming of 10 will increase that to about 60%.
	if(weapon->RadarTracking())
	{
		double radarJamming = target.IsDisabled() ? 0. : target.RadarJamming();
		if(radarJamming)
			radarJamming *= RangeFraction(position.Distance(target.Position()), radarJamming);
		double lockChance = weapon->RadarTracking() / (1. + radarJamming);
		double probability = lockChance / (RELOCK_RATE - (lockChance * RELOCK_RATE) + lockChance);
		hasLock |= Check(probability, base);
	}
}



// Homing weapons that have lost their lock have a chance to get confused
// and turn in a random direction ("go haywire"). Each tracking method has
// a different haywire condition. Weapons with multiple tracking methods
// only go haywire if all of the tracking methods have gotten confused.
void Projectile::CheckConfused(const Entity &target)
{
	if(hasLock)
	{
		isConfused = false;
		return;
	}

	bool trackingConfused = true;
	bool infraredConfused = true;
	bool opticalConfused = true;
	bool radarConfused = true;

	// Tracking and Infrared: proportional to tracking quality.
	if(weapon->Tracking())
		trackingConfused = Random::Real() > weapon->Tracking();

	if(weapon->InfraredTracking())
		infraredConfused = Random::Real() > weapon->InfraredTracking();

	// Optical and Radar: If the target has no jamming, then proportional to tracking
	// quality. If the target does have jamming, then it's proportional to
	// tracking quality, the strength of target's jamming, and the distance
	// to the target (jamming power attenuates with distance).
	double distance = position.Distance(target.Position());
	if(weapon->OpticalTracking())
	{
		double opticalTracking = weapon->OpticalTracking();
		double opticalJamming = target.OpticalJamming();
		opticalConfused = ConfusedTracking(opticalTracking, opticalJamming, distance);
	}

	if(weapon->RadarTracking())
	{
		double radarTracking = weapon->RadarTracking();
		double radarJamming = target.RadarJamming();
		radarConfused = ConfusedTracking(radarTracking, radarJamming, distance);
	}

	isConfused = trackingConfused && infraredConfused && opticalConfused && radarConfused;
}



double Projectile::DistanceTraveled() const
{
	return distanceTraveled;
}



bool Projectile::Phases(const Ship &ship) const
{
	return phasedShip == &ship;
}



uint16_t Projectile::HitsRemaining() const
{
	return hitsRemaining;
}



void Projectile::SetPhases(const Ship *ship)
{
	phasedShip = ship;
}



bool Projectile::ShouldExplode() const
{
	return isShipExplosion || (weapon->IsFused() && lifetime == 1);
}
