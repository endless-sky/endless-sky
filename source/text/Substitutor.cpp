/* Substitutor.cpp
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

#include "Substitutor.h"

#include "../Command.h"
#include "Format.h"
#include "../GameData.h"
#include "../Phrase.h"
#include "../PlayerInfo.h"

#include <unordered_set>

using namespace std;

namespace {
	string StringSubstituter(const string &source, const function<const string *(const string &)> &SubstitutionFor)
	{
		string target;
		target.reserve(source.length());

		string key;
		size_t start = 0;
		size_t search = start;
		while(search < source.length())
		{
			size_t left = source.find('<', search);
			if(left == string::npos)
				break;

			size_t right = source.find('>', left);
			if(right == string::npos)
				break;

			++right;
			size_t length = right - left;
			key.assign(source, left, length);
			const string *sub = SubstitutionFor(key);
			if(sub)
			{
				target.append(source, start, left - start);
				target.append(*sub, 0, string::npos);
				start = right;
				search = start;
			}
			else
				search = left + 1;
		}

		target.append(source, start, source.length() - start);
		return target;
	}

	// Helper function for Substitutor::Expand, to recursively expand one key,
	// detecting cycles in the graph (and thus avoiding infinite recursion).
	void ExpandInto(const string &key, const string &oldValue, const map<string, string> &source,
			map<string, string> &result, unordered_set<string> &keysBeingExpanded)
	{
		// Optimization for a common case: no substitutions in the substitution.
		if(oldValue.find('<') == string::npos)
		{
			result.emplace(key, oldValue);
			return;
		}

		// Declare our intention to process this key so a later attempt will
		// detect recursion.
		auto inserted = keysBeingExpanded.insert(key);

		auto SubstitutionFor = [&](const string &request) -> const string *
		{
			auto hasResult = result.find(request);
			// Already finished this one.
			if(hasResult != result.end())
				return &hasResult->second;
			// Refuse to traverse a cycle in the graph.
			if(keysBeingExpanded.contains(request))
				return nullptr;
			auto hasSource = source.find(request);
			// Undefined key.
			if(hasSource == source.end())
				return nullptr;
			// This key-value pair has not been expanded yet.
			ExpandInto(request, hasSource->second, source, result, keysBeingExpanded);
			hasResult = result.find(request);
			return hasResult == result.end() ? nullptr : &hasResult->second;
		};

		string newValue = StringSubstituter(oldValue, SubstitutionFor);

		// Success! Indicate we're done expanding this key, and provide its value.
		keysBeingExpanded.erase(inserted.first);
		result.emplace(key, newValue);
	}

	// Helper function for ExpandConditions.
	//
	// source.substr(formatStart, formatSize) contains the format (credits, mass, etc.)
	// source.substr(conditionStart, conditionSize) contains the condition name
	//
	// If formatStart or formatSize are string::npos, then there is no formatting.
	//
	// The getter() acts like ConditionsStore.Get(), providing condition values.
	// These are passed through Format::Whatever(), and appended to the result.
	void AppendCondition(string &result, const string &source, const Substitutor::ConditionGetter &getter,
		size_t formatStart, size_t formatSize, size_t conditionStart, size_t conditionSize)
	{
		int64_t value = getter(source.substr(conditionStart, conditionSize));

		auto IsFormat = [&source, formatStart, formatSize](const char *format)
		{
			return !source.compare(formatStart, formatSize, format);
		};

		if(formatStart == string::npos || formatSize == string::npos)
			result.append(Format::Number(value));
		else if(IsFormat("raw"))
			result.append(to_string(value));
		else if(IsFormat("credits"))
			result.append(Format::CreditString(value)); // 1 credit, 2 credits, etc.
		else if(IsFormat("scaled"))
			result.append(Format::AbbreviatedNumber(value)); // 35, 35k, 35M, etc.
		else if(IsFormat("tons"))
			result.append(Format::MassString(value)); // X tons or X ton
		else if(IsFormat("playtime"))
			result.append(Format::PlayTime(value)); // 3d 19h 24m 8s
		else if(IsFormat("chicago"))
			result.append(Format::ChicagoForm(value, false)); // thirty-three or 101
		else if(IsFormat("Chicago"))
			result.append(Format::ChicagoForm(value, true)); // Thirty-three or One hundred one
		else if(IsFormat("mla"))
			result.append(Format::MLAForm(value, false)); // thirty-three or 101
		else if(IsFormat("Mla"))
			result.append(Format::MLAForm(value, true)); // Thirty-three or One hundred one
		else if(IsFormat("words"))
			result.append(Format::WordForm(value, false)); // thirty-three or one hundred one
		else if(IsFormat("Words"))
			result.append(Format::WordForm(value, true)); // Thirty-three or One hundred one
		else
			// "number" or unsupported format
			result.append(Format::Number(value));
	}
}



string Substitutor::Replace(const string &text, const map<string, string> &substitutions)
{
	auto SubstitutionFor = [&](const string &key) -> const string *
	{
		auto found = substitutions.find(key);
		return (found == substitutions.end()) ? nullptr : &found->second;
	};

	return StringSubstituter(text, SubstitutionFor);
}



void Substitutor::ExpandSubs(map<string, string> &keys)
{
	map<string, string> newKeys;
	unordered_set<string> keysBeingExpanded;
	for(auto it = keys.begin(); it != keys.end(); ++it)
		if(!newKeys.contains(it->first))
			ExpandInto(it->first, it->second, keys, newKeys, keysBeingExpanded);
	keys.swap(newKeys);
}



string Substitutor::ExpandPhrases(const string &source)
{
	string result;
	size_t next = 0;
	while(next < source.length())
	{
		size_t var = source.find("${", next);
		if(var == string::npos)
			break;
		else if(var > next)
			result.append(source, next, var - next);
		next = source.find('}', var);
		if(next == string::npos)
			break;
		++next;
		string phraseName = string{source, var + 2, next - var - 3};
		const Phrase *phrase = GameData::Phrases().Find(phraseName);
		result.append(phrase ? phrase->Get() : phraseName);
	}
	// Optimization for most common case: no phrase in string:
	if(!next)
		return source;
	else if(next < source.length())
		result.append(source, next, string::npos);
	return result;
}



string Substitutor::ExpandConditions(const string &source, const ConditionGetter &getter)
{
	// Optimization for most common case: no conditions
	if(source.find('&') == string::npos)
		return source;

	string result;
	result.reserve(source.size());

	size_t formatStart = string::npos;
	size_t formatSize = string::npos;
	size_t conditionStart = string::npos;
	size_t conditionSize = string::npos;

	// Hand-coded regular grammar parser for:
	//	&[format@condition]
	//	&[condition]
	// Using these states:
	//	state = _ ----- outside of all &[] regions
	//	state = & ----- just read & and hoping to see a [
	//	state = [ ----- read &[ but haven't seen @ or ] yet
	//	state = N ----- inside a nested [] of depth `depth`
	//	state = @ ----- read &[...@ but haven't seen ] yet. Have format start & size.

	// Anything inside a &[...] is sent to AppendCondition

	static constexpr char OUTER = '_';
	static constexpr char PREFIX = '&';
	static constexpr char LPAREN = '[';
	static constexpr char RPAREN = ']';
	static constexpr char DIVIDER = '@';
	static constexpr char NESTED = 'N';

	char state = OUTER;
	// Depth of nested [] within the &[...]
	int depth = 0;
	// State before entering the nested []
	char oldState = LPAREN;
	// "start" is the beginning of the text that has not yet been sent to result.
	size_t start = 0;
	for(size_t look = 0; look < source.size(); ++look)
	{
		char next = source[look];
		// This would be faster with a nested select, but that would be
		// harder to read, and I don't expect this to be performance-critical.
		if(state == OUTER && next == PREFIX)
		{
			if(look > start)
			{
				result.append(source, start, look - start);
				start = look;
			}
			state = PREFIX;
		}
		else if(state == OUTER || (state == PREFIX && next != LPAREN))
			// Accumulate one character to print outside of any &[@]
			state = OUTER;
		else if(state == PREFIX && next == LPAREN)
		{
			formatStart = formatSize = conditionStart = conditionSize = string::npos;
			state = LPAREN;
		}
		else if(state == LPAREN && next == DIVIDER)
		{
			formatStart = start + 2;
			formatSize = look - formatStart;
			state = DIVIDER;
		}
		else if(state == DIVIDER && next == RPAREN)
		{
			conditionStart = formatStart + formatSize + 1;
			conditionSize = look - conditionStart;
			AppendCondition(result, source, getter, formatStart, formatSize,
				conditionStart, conditionSize);
			start = look + 1;
			state = OUTER;
		}
		else if((state == LPAREN || state == DIVIDER) && next == LPAREN)
		{
			oldState = state;
			state = NESTED;
			depth = 1;
		}
		else if(state == NESTED && next == LPAREN)
			depth++;
		else if(state == NESTED && next == RPAREN && depth > 1)
			depth--;
		else if(state == NESTED && next == RPAREN && depth == 1)
			state = oldState;
		else if(state == LPAREN && next == RPAREN)
		{
			conditionStart = start + 2;
			conditionSize = look - conditionStart;
			AppendCondition(result, source, getter, formatStart, formatSize,
				conditionStart, conditionSize);
			start = look + 1;
			state = OUTER;
		}
		else if(!(state == LPAREN || state == DIVIDER || state == NESTED))
		{
			// Error in format string.
			result.append(source, start, look - start + 1);
			start = look + 1;
			state = OUTER;
		}
	}
	if(start < source.size())
		result.append(source, start, string::npos);
	return result;
}



void Substitutor::ReplaceAll(string &text, const string &target, const string &replacement)
{
	// If the searched string is an empty string, do nothing.
	if(target.empty())
		return;

	string newString;
	newString.reserve(text.length());

	// Index at which to begin searching for the target string.
	size_t start = 0;
	size_t matchLength = target.length();
	// Index at which the target string was found.
	size_t findPos = string::npos;
	while((findPos = text.find(target, start)) != string::npos)
	{
		newString.append(text, start, findPos - start);
		newString += replacement;
		start = findPos + matchLength;
	}

	// Add the remaining text.
	newString += text.substr(start);

	text.swap(newString);
}



Substitutor::Substitutor(const PlayerInfo *player)
	: player(player)
{
}



Substitutor::Substitutor(const map<string, string> &subs, const PlayerInfo *player)
	: player(player), substitutions(subs)
{
}



void Substitutor::AddPlayer(const PlayerInfo *player)
{
	this->player = player;
}



void Substitutor::Add(const map<string, string> &add)
{
	for(const auto &[from, to] : add)
		substitutions[from] = to;
}



void Substitutor::Add(const string &from, const string &to)
{
	substitutions[from] = to;
}



const string &Substitutor::Get(const string &sub) const
{
	static const string EMPTY;
	auto it = substitutions.find(sub);
	return it != substitutions.end() ? it->second : EMPTY;
}



bool Substitutor::Has(const string &sub) const
{
	return substitutions.contains(sub);
}



void Substitutor::Clear()
{
	player = nullptr;
	substitutions.clear();
}



string Substitutor::Expand(const string &text) const
{
	if(text.empty())
		return text;

	// First get global substitutions.
	map<string, string> subs;
	GameData::GetTextReplacements().Substitutions(subs);
	// Then get any substitutions provided to this substitutor. These will overwrite
	// global substitutions that have the same from text.
	for(const auto &[from, to] : substitutions)
		subs[from] = to;
	// Lastly, get the player and command substitutions, which always overwrite everything else
	// (excluding <ship> and <model>, which may have been populated with an NPC).
	if(player)
		player->AddPlayerSubstitutions(subs);
	Command::AddSubstitutions(subs);

	// Expand all phrases within the substitutions, which may themselves contain substitutions.
	for(const auto &[from, to] : subs)
		subs[from] = Substitutor::ExpandPhrases(to);
	// Expand nested substitutions.
	Substitutor::ExpandSubs(subs);

	// Expand all phrases, substitutions, and conditions within the given message.
	// Phrases are done first since they could contain nested substitutions.
	// Conditions can't contain nested substitutions, but a substitution could
	// contain a condition, so do them last.
	string message = Substitutor::Replace(Substitutor::ExpandPhrases(text), subs);
	if(player)
	{
		const ConditionsStore &conditions = player->Conditions();
		return Substitutor::ExpandConditions(message, [&conditions](const string &name) -> int64_t
		{
			return conditions.Get(name);
		});
	}
	return message;
}
