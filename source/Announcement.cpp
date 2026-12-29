/* Announcement.cpp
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

#include "Announcement.h"

#include "DataNode.h"

using namespace std;

namespace {
	// Unless explicitly given a display order, announcements display in the order they were defined,
	// instead of alphabetical by trueName.
	int globalOrder = 0;
}



void Announcement::Load(const DataNode &node, const ConditionsStore *conditions)
{
	trueName = node.Token(1);
	if(node.Size() >= 3)
		section.first = node.Token(2);
	else
		section.first = trueName;
	if(node.Size() >= 4)
		section.second = node.Token(3);
	else
		section.second = trueName;

	for(const DataNode &child : node)
	{
		const string &key = child.Token(0);
		bool hasValue = child.Size() >= 2;

		if(key == "popup")
			popupPriority = hasValue ? child.Value(1) : 0;
		else if(key == "to" && hasValue && child.Token(1) == "display")
			toDisplay.Load(node, conditions);
		else if(key == "display order" && hasValue)
			order = child.Value(1);
		else if(key == "entry" && hasValue)
			entries.emplace_back(child.Token(1), BookEntry(child));
		else
			child.PrintTrace("Skipping unrecognized attribute:");
	}

	if(!order.has_value())
		order = globalOrder++;
}



const string &Announcement::TrueName() const
{
	return trueName;
}



optional<int> Announcement::PopupPriority() const
{
	return popupPriority;
}



bool Announcement::CanDisplay() const
{
	return toDisplay.Test();
}



const pair<string, string> &Announcement::Section() const
{
	return section;
}



const vector<pair<string, BookEntry>> &Announcement::Entries() const
{
	return entries;
}



bool Announcement::operator<(const Announcement &other) const
{
	return order < other.order;
}
