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

#include <cstdint>
#include <functional>
#include <map>
#include <string>

class ConditionsStore;
class PlayerInfo;



// A class that handles all the different ways in which text
// replacements/substitutions can be populated within a given text.
class Substitutor {
public:
	// Function to retrieve a condition's value. Receives a string that contains
	// the condition name, and the start & size of the substring with the condition
	// name.
	using ConditionGetter = std::function<int64_t(const std::string &name)>;


public:
	// Replace a set of "keys," which must be strings in the form "<name>", with
	// a new set of strings, and return the result.
	static std::string Replace(const std::string &text, const std::map<std::string, std::string> &substitutions);
	// Recursively expand substitutions in all key/value pairs. Will detect
	// infinite recursion; offending substitutions will not be expanded.
	static void Expand(std::map<std::string, std::string> &keys);
	// Replace all occurrences ${phrase name} with the expanded phrase from GameData::Phrases()
	static std::string ExpandPhrases(const std::string &source);
	// Finds &[condition] and &[format@condition] in strings and expands them
	static std::string ExpandConditions(const std::string &source, const ConditionGetter &getter);
	// Replace all occurrences of "target" with "replacement" in-place.
	static void ReplaceAll(std::string &text, const std::string &target, const std::string &replacement);


public:
	explicit Substitutor(const PlayerInfo *player = nullptr);
	explicit Substitutor(const std::map<std::string, std::string> &subs, const PlayerInfo *player = nullptr);

	// Use the player for future calls to expand text from this substitutor.
	void AddPlayer(const PlayerInfo *player);
	// Store substitutions.
	void Add(const std::map<std::string, std::string> &add);
	void Add(const std::string &from, const std::string &to);
	// Get a stored substitution. Returns an empty string for substitutions that don't exist.
	const std::string &Get(const std::string &sub) const;
	// Checked if a stored substitution is present.
	bool Has(const std::string &sub) const;
	// Clear any stored substitutions and associations to the player.
	void Clear();

	// Apply all substitutions to the given text.
	// If a piece of text is instantiated and displayed at separate times, it should
	// be expanded at instantiation time without the player and then be expanded again
	// at display time with the player, as player-based substitutions may have different
	// values at display time.
	std::string Expand(const std::string &text) const;


private:
	const PlayerInfo *player = nullptr;
	std::map<std::string, std::string> substitutions;
};
