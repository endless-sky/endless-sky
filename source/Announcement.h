/* Announcement.h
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

#include "BookEntry.h"
#include "ConditionSet.h"

#include <optional>
#include <string>
#include <utility>

class ConditionsStore;
class DataNode;



// An Announcement is text and imagery that can be displayed in a BookPanel from the MenuPanel.
class Announcement {
public:
	Announcement() = default;

	void Load(const DataNode &node, const ConditionsStore *conditions);

	const std::string &TrueName() const;
	std::optional<int> PopupPriority() const;
	bool CanDisplay() const;
	const std::pair<std::string, std::string> &Section() const;
	const std::vector<std::pair<std::string, BookEntry>> &Entries() const;

	// Sort announcements by their display order.
	bool operator<(const Announcement &other) const;


private:
	std::string trueName;
	std::optional<int> popupPriority = std::nullopt;
	std::optional<int> order;

	ConditionSet toDisplay;
	std::pair<std::string, std::string> section;
	std::vector<std::pair<std::string, BookEntry>> entries;
};
