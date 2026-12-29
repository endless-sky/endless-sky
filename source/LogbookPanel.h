/* LogbookPanel.h
Copyright (c) 2017 by Michael Zahniser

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

#include "MapPanel.h"

#include "BookPanel.h"
#include "PlayerInfo.h"

#include <memory>

class BookPanel;
class System;



// A user interface panel that displays the entries in the player's logbook.
// Entries can be associated with systems, so the right side of the panel
// is a map with limited functionality.
class LogbookPanel : public MapPanel {
public:
	explicit LogbookPanel(PlayerInfo &player);

	virtual void Draw() override;


protected:
	// Place the BookPanel on top of this panel when the UI is received.
	virtual void SetUI(UI *ui) override;

	virtual bool KeyDown(SDL_Keycode key, Uint16 mod, const Command &command, bool isNewPress) override;


private:
	void SelectEntry(const BookEntry *entry);

	void DrawSelectedEntry() const;


private:
	std::shared_ptr<BookPanel> logbook;
	// The previously selected entry. Used for determining if the player has selected
	// a new entry.
	const BookEntry *previousEntry = nullptr;
	// The system from the selected entry that is currently being centered on.
	const System *centeredSystem = nullptr;
};
