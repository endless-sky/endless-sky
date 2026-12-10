/* Substitutor.h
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

#include <map>
#include <string>

class ConditionsStore;
class PlayerInfo;



// A class that handles all the different ways in which text
// replacements/substitutions can be populated within a given text.
class Substitutor {
public:
	explicit Substitutor(const PlayerInfo *player = nullptr);
	explicit Substitutor(const std::map<std::string, std::string> &subs, const PlayerInfo *player = nullptr);

	// Store substitutions in this substitutor.
	void AddSubstitutions(const std::map<std::string, std::string> &add);
	void AddSubstitution(const std::string &from, const std::string &to);
	// Clear any stored substitutions.
	void Clear();

	// Apply all substitutions to the given text. If the player is provided,
	// then player-level substitutions and condition substitutions will be made.
	// If expanding instantiation text, the player should not be provided, as
	// player substitutions should only be made at the time that the text is displayed.
	std::string Expand(const std::string &text) const;
	// Expand only the player and stored substitutions. Used for strings that expanded
	// everything except for the player substitutions at instantiation time, and now
	// need the player substitutions at display time.
	std::string ExpandDisplay(const std::string &text) const;


private:
	const PlayerInfo *player = nullptr;
	std::map<std::string, std::string> substitutions;
};
