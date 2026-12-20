/* ListDialogPanel.h
Copyright (c) 2026 by xobes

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

#include "DialogPanel.h"

#include "ClickZone.h"
#include "GameData.h"
#include "ScrollVar.h"
#include "Tooltip.h"

#include <string>

class RenderBuffer;



// A dialog that provides a list of selectable items.
class ListDialogPanel : public DialogPanel {
public:
	template<class T>
	static ListDialogPanel *ShowList(T *t, const std::string &title,
		const std::vector<std::string> &options, const std::string &initialSelection,
		DialogPanel::FunctionButton buttonOne,
		DialogPanel::FunctionButton buttonThree,
		std::string (T::*hoverFun)(const std::string&));

	template<class T>
	static ListDialogPanel *ShowList(T *t, const std::string &title,
		const std::vector<std::string> &options, const std::string &initialSelection,
		DialogPanel::FunctionButton buttonOne,
		DialogPanel::FunctionButton buttonTwo,
		DialogPanel::FunctionButton buttonThree,
		DialogPanel::FunctionButton buttonFour,
		std::string (T::*hoverFun)(const std::string&),
		int minHeight = -1, bool forceWide = false, int closeButton = 1);

	static ListDialogPanel *ShowList(const std::string &title,
		const std::vector<std::string> &options, const std::string &initialSelection,
		const DialogPanel::FunctionButton &buttonOne, const DialogPanel::FunctionButton &buttonThree);

	void UpdateList(const std::vector<std::string> &newOptions);

	virtual void Draw() override;


protected:
	class ListDialogInit {
	public:
		std::string title;
		std::vector<std::string> options;
		std::function<std::string (const std::string &)> hoverFun;
		// Note: tooltip must be fully initialized as it has no default constructor.
		Tooltip tooltip;
	};


protected:
	explicit ListDialogPanel(DialogInit &init, const ListDialogInit &listInit);

	bool AcceptsInput() const override;

	// Only override the ones you need; the default action is to return false.
	virtual bool KeyDown(SDL_Keycode key, Uint16 mod, const Command &command, bool isNewPress) override;
	virtual bool Click(int x, int y, MouseButton button, int clicks) override;
	virtual void Resize() override;
	virtual bool Hover(int x, int y) override;
	virtual bool Drag(double dx, double dy) override;
	virtual bool Scroll(double dx, double dy) override;
	void ScrollToSelection();
	void DrawTooltips();


private:
	std::string title;
	std::vector<std::string> options;

	// Height will resolve to a number of extensionCount middle panels and is not exact.
	int height = 100;
	int forceWide = false;

	Rectangle selectionListBox;

	int inputIndex = 0;
	std::string hoverItem;
	std::function<std::string (const std::string &)> hoverFun;

	Tooltip tooltip;

	std::vector<ClickZone<std::string>> optionZones;
	std::unique_ptr<RenderBuffer> listClip;
	ScrollVar<double> listScroll;
};



template<class T>
ListDialogPanel *ListDialogPanel::ShowList(T *t, const std::string &title, const std::vector<std::string> &options,
	const std::string &initialSelection, DialogPanel::FunctionButton buttonOne, DialogPanel::FunctionButton buttonThree,
	std::string(T::*hoverFun)(const std::string &))
{
	DialogInit init;
	init.buttonOne = buttonOne;
	init.buttonThree = buttonThree;
	init.initialValue = std::move(initialSelection);
	init.hasInputType = NO_INPUT;

	ListDialogInit listInit = {
		std::move(title),
		std::move(options),
		std::bind(hoverFun, t, std::placeholders::_1),
		{130, Alignment::CENTER, Tooltip::Direction::DOWN_LEFT, Tooltip::Corner::TOP_LEFT,
			GameData::Colors().Get("tooltip background"), GameData::Colors().Get("medium")}
	};

	return new ListDialogPanel(init, listInit);
}



template<class T>
ListDialogPanel *ListDialogPanel::ShowList(T *t, const std::string &title, const std::vector<std::string> &options,
	const std::string &initialSelection,
	DialogPanel::FunctionButton buttonOne, DialogPanel::FunctionButton buttonTwo,
	DialogPanel::FunctionButton buttonThree, DialogPanel::FunctionButton buttonFour,
	std::string(T::*hoverFun)(const std::string &),
	int minHeight, bool forceWide, int closeButton)
{
	DialogInit init;
	init.buttonOne = buttonOne;
	init.buttonTwo = buttonTwo;
	init.buttonThree = buttonThree;
	init.buttonFour = buttonFour;
	init.initialValue = std::move(initialSelection);
	init.hasInputType = NO_INPUT;
	init.minHeight = minHeight;
	init.forceWide = forceWide;
	init.closeButton = closeButton;

	ListDialogInit listInit = {
		std::move(title),
		std::move(options),
		std::bind(hoverFun, t, std::placeholders::_1),
		{forceWide ? 260 : 130, Alignment::CENTER, Tooltip::Direction::DOWN_LEFT, Tooltip::Corner::TOP_LEFT,
			GameData::Colors().Get("tooltip background"), GameData::Colors().Get("medium")}
	};

	return new ListDialogPanel(init, listInit);
}
