/* Subsitutor.cpp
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

using namespace std;



Substitutor::Substitutor(const PlayerInfo *player)
	: player(player)
{
}



Substitutor::Substitutor(const map<string, string> &subs, const PlayerInfo *player)
	: player(player), substitutions(subs)
{
}



void Substitutor::AddSubstitutions(const map<string, string> &add)
{
	for(const auto &[from, to] : add)
		substitutions[from] = to;
}



void Substitutor::AddSubstitution(const string &from, const string &to)
{
	substitutions[from] = to;
}



void Substitutor::Clear()
{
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
	// Lastly, get the player and command substitutions, which always overwrite everything else.
	if(player)
		player->AddPlayerSubstitutions(subs);
	Command::AddSubstitutions(subs);

	// Expand all phrases within the substitutions.
	for(const auto &[from, to] : subs)
		subs[from] = Phrase::ExpandPhrases(to);
	// Expand nested substitutions.
	Format::Expand(subs);

	// Expand all phrases, substitutions, and conditions within the given message.
	// Phrases are done first since they could contain nested substitutions.
	// Conditions can't contain nested substitutions, but a substitution could
	// contain a condition, so do them last.
	string message = Format::Replace(Phrase::ExpandPhrases(text), subs);
	if(player)
	{
		const ConditionsStore &conditions = player->Conditions();
		return Format::ExpandConditions(message, [&conditions](const string &name) -> int64_t
		{
			return conditions.Get(name);
		});
	}
	return message;
}



string Substitutor::ExpandDisplay(const string &text) const
{
	if(text.empty() || !player)
		return text;

	map<string, string> subs;
	for(const auto &[from, to] : substitutions)
		subs[from] = to;
	player->AddPlayerSubstitutions(subs);
	const ConditionsStore &conditions = player->Conditions();
	return Format::ExpandConditions(Format::Replace(text, subs), [&conditions](const string &name) -> int64_t
	{
		return conditions.Get(name);
	});
}
