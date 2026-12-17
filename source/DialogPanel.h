/* DialogPanel.h
Copyright (c) 2014-2020 by Michael Zahniser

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

#include "Panel.h"

#include "text/Format.h"
#include "Point.h"
#include "text/Truncate.h"

#include <array>
#include <functional>
#include <optional>
#include <string>

class PlayerInfo;
class System;
class TextArea;



// A dialog box displays a given message to the player. The box will expand to
// fit the message, and may also include a text input field. The box may have
// only an "ok" button, or may also have a "cancel" button. If this dialog is
// introducing a mission, the buttons are instead "accept" and "decline". A
// callback function can be given to receive the player's response.
// There can be up to three buttons. They will appear right-to-left.
// Button 1 = OK / Accept
// Button 2 = Cancel / Decline
// Button 3 = Infrequently used, e.g.
// [Random ] [Cancel] [ OK ]
// [Discard] [Cancel] [ OK ]
//
// Dialogs can also accept text input:
// Text
// [input field                   ]
// [Button 3] [Button 2] [Button 1]
class DialogPanel : public Panel {
public:
	// The functions are all used in DialogPanel::DoCallback
	class FunctionButton {
	public:
		FunctionButton() = default;
		~FunctionButton() = default;

		FunctionButton(const std::string &buttonLabel, SDL_Keycode buttonKey,
			std::function<bool(const std::string &)> buttonAction,
			std::function<bool(const std::string &)> validateFun);
		FunctionButton(const std::string &buttonLabel, SDL_Keycode buttonKey,
			std::function<bool(const std::string &)> buttonAction);
		FunctionButton(const std::string &buttonLabel, SDL_Keycode buttonKey,
			std::function<bool(std::string *input, int *activeButton)> buttonActionPtr);

		template<class T>
		FunctionButton(T *panel, const std::string &buttonLabel, SDL_Keycode buttonKey,
			bool (T::*buttonAction)(const std::string &),
			bool (T::*validateFun)(const std::string &));
		template <class T>
		FunctionButton(T *panel, const std::string &buttonLabel, SDL_Keycode buttonKey,
			bool (T::*buttonAction)(const std::string &));


	public:
		std::string buttonLabel;
		SDL_Keycode buttonKey{};

		std::function<void()> voidFun;
		std::function<void(bool)> boolFun;
		std::function<void(int)> intFun;
		std::function<void(double)> doubleFun;
		std::function<void(const std::string &)> stringFun;
		std::function<bool(const std::string &)> buttonAction;
		std::function<bool(std::string *input, int *activeButton)> buttonActionPtr;

		std::function<bool(int)> validateIntFun;
		std::function<bool(double)> validateDoubleFun;
		std::function<bool(const std::string &)> validateStringFun;
	};

	enum InputType {
		NONE,
		STRING,
		INTEGER,
		DOUBLE
	};


public:
	// TODO: delete this if not used
	// Clear the input. Reset to default activeButton so that <Enter> does the expected thing.
	// static inline FunctionButton CLEAR_BUTTON = {"Clear", '_',
	// 	[](std::string *input, int *activeButton) -> bool
	// 	{
	// 		// *input = "";
	// 		// *activeButton = 1;
	// 		// Don't close the Dialog.
	// 		return false;
	// 	}};
	// TODO: ---- cut ----
	// Cancel Button: Get Out.
	static inline FunctionButton CANCEL_BUTTON = {"Cancel", SDLK_ESCAPE, [](const std::string &) -> bool{return true;}};

public:
	virtual ~DialogPanel() override;

	// An OK dialog that has no callback or cancel button. Only used for displaying information.
	static DialogPanel *Info(std::string message, Truncate truncate = Truncate::NONE, bool allowsFastForward = false);

	// OK / Cancel dialog.
	// The callback is always called with the value of what button the user clicked (ok == true, cancel == false).
	template<class T>
	static DialogPanel *CallFunctionOnExit(T *t, void (T::*fun)(bool),
		std::string message,
		Truncate truncate = Truncate::NONE,
		bool allowsFastForward = false);
	static DialogPanel *CallFunctionOnExit(std::function<void(bool)> exitFunction,
		std::string message,
		Truncate truncate = Truncate::NONE,
		bool allowsFastForward = false);
	// OK / Cancel dialogs.
	// If the user selects "ok", the callback is called with no parameters.
	template<class T>
	static DialogPanel *CallFunctionIfOk(T *t, void (T::*fun)(),
		std::string message,
		Truncate truncate = Truncate::NONE,
		bool allowsFastForward = false,
		int minHeight = -1, bool forceWide = false);
	static DialogPanel *CallFunctionIfOk(std::function<void()> okFunction,
		std::string message,
		int activeButton,
		Truncate truncate = Truncate::NONE,
		bool allowsFastForward = false);

	// Accept / Decline dialog for missions.
	// Calls PlayerInfo::MissionCallback with the respective Endpoint of the selected button as input.
	static DialogPanel *MissionOfferDialog(std::string message,
		PlayerInfo &player,
		const System *system = nullptr,
		Truncate truncate = Truncate::NONE,
		bool allowsFastForward = false);

	// OK / Cancel dialogs that request input of differing types.
	// If the user selects "ok", the callback is called with the input.
	template<class T>
	static DialogPanel *RequestString(T *t, void (T::*fun)(const std::string &),
		std::string message,
		std::string initialValue = "",
		Truncate truncate = Truncate::NONE,
		bool allowsFastForward = false);
	template<class T>
	static DialogPanel *RequestInteger(T *t, void (T::*fun)(int),
		std::string message,
		std::optional<int> initialValue = std::nullopt,
		Truncate truncate = Truncate::NONE,
		bool allowsFastForward = false);
	template<class T>
	static DialogPanel *RequestDouble(T *t, void (T::*fun)(double),
		std::string message,
		std::optional<double> initialValue = std::nullopt,
		Truncate truncate = Truncate::NONE,
		bool allowsFastForward = false);

	// OK / Cancel dialogs that request input but with validation.
	// The "ok" button is disabled if the validation callback returns false.
	// If the user selects "ok", the callback is called with the input.
	template<class T>
	static DialogPanel *RequestStringWithValidation(T *t, void (T::*fun)(const std::string &),
		std::function<bool(const std::string &)> validate,
		std::string message,
		std::string initialValue = "",
		Truncate truncate = Truncate::NONE,
		bool allowsFastForward = false,
		int minHeight = -1, bool forceWide = false);
	template<class T>
	static DialogPanel *RequestStringWithCharFilter(T *t, void (T::*fun)(const std::string &),
		std::function<bool(const std::string &, char)> filter,
		std::string message,
		std::string initialValue = "",
		Truncate truncate = Truncate::NONE,
		bool allowsFastForward = false);
	template<class T>
	static DialogPanel *RequestIntegerWithValidation(T *t, void (T::*fun)(int),
		std::function<bool(int)> validate,
		std::string message,
		std::optional<int> initialValue = std::nullopt,
		Truncate truncate = Truncate::NONE,
		bool allowsFastForward = false);
	static DialogPanel *RequestIntegerWithValidation(std::function<void(int)> fun,
		std::function<bool(int)> validate,
		std::string message,
		std::optional<int> initialValue = std::nullopt,
		Truncate truncate = Truncate::NONE,
		bool allowsFastForward = false);
	template<class T>
	static DialogPanel *RequestDoubleWithValidation(T *t, void (T::*fun)(double),
		std::function<bool(double)> validate,
		std::string message,
		std::optional<double> initialValue = std::nullopt,
		Truncate truncate = Truncate::NONE,
		bool allowsFastForward = false);
	static DialogPanel *RequestDoubleWithValidation(std::function<void(double)> fun,
		std::function<bool(double)> validate,
		std::string message,
		std::optional<double> initialValue = std::nullopt,
		Truncate truncate = Truncate::NONE,
		bool allowsFastForward = false);

	// An OK / Cancel dialog that requests that the user inputs an integer that is greater than zero.
	template<class T>
	static DialogPanel *RequestPositiveInteger(T *t, void (T::*fun)(int),
		std::string message,
		std::optional<int> initialValue = std::nullopt,
		Truncate truncate = Truncate::NONE,
		bool allowsFastForward = false);

	// An OK / Cancel / Third / ... dialog that requests the user input a string, OK button provided as FunctionButton
	template<class T>
	static DialogPanel *MultiButtonDialog(T *t, std::string message, std::string initialValue,
		const FunctionButton &buttonOne,
		const std::optional<FunctionButton> &buttonTwo = std::nullopt,
		const std::optional<FunctionButton> &buttonThree = std::nullopt,
		const std::optional<FunctionButton> &buttonFour = std::nullopt,
		int minHeight = -1, bool forceWide = false, InputType hasInputType = STRING,
		int closeButton = 2);

	virtual void Draw() override;

	// Some dialogs allow fast-forward to stay active.
	bool AllowsFastForward() const noexcept final;

	virtual void UpdateTextDisplay() override;


protected:
	class DialogInit {
	public:
		void Ready();


	public:
		std::string message;
		std::string initialValue;
		Truncate truncate = Truncate::NONE;

		InputType hasInputType = STRING;

		// TODO: incorporate this change
		std::function<bool(const std::string &, char)> filterCharFun;

		bool canCancel = true;
		int numButtons = 2;
		// Default is 0, "not defined", and may be dynamically determined in Ready
		int closeButton = 0;
		int activeButton = 1;
		bool allowsFastForward = false;

		bool isInterruptable = false;
		bool forceWide = false;
		int minHeight = -1;

		DialogPanel::FunctionButton buttonOne;
		DialogPanel::FunctionButton buttonTwo;
		DialogPanel::FunctionButton buttonThree;
		DialogPanel::FunctionButton buttonFour;

		const System *system = nullptr;
		PlayerInfo *player = nullptr;
	};


protected:
	explicit DialogPanel(DialogInit &init);

	// The user can click "ok" or "cancel", or use the tab key to toggle which
	// button is highlighted and the enter key to select it.
	virtual bool KeyDown(SDL_Keycode key, Uint16 mod, const Command &command, bool isNewPress) override;
	virtual bool Click(int x, int y, MouseButton button, int clicks) override;

	bool HasAction(int buttonNum) const;
	bool DoCallback(int buttonNum);

	virtual void Resize() override;
	// The width of the dialog, excluding margins.
	int Width() const;
	// Whether this dialog accepts typed input from the player.
	virtual bool AcceptsInput() const;
	// Return true if the validation function passes when given the current input,
	// or if there is no validation function.
	bool ValidateInput(int buttonNum) const;
	void OnInputChange();


protected:
	// The width of the margin on the right/left sides of the dialog. This area is part of the sprite,
	// but shouldn't have any text or other graphics rendered over it. (It's mostly transparent.)
	const double LEFT_MARGIN = 20;
	const double RIGHT_MARGIN = 20;
	const double HORIZONTAL_MARGIN = LEFT_MARGIN + RIGHT_MARGIN;
	// The margin on the right/left sides of the button sprite. The bottom segment also includes a button
	// that uses the same value.
	const double BUTTON_LEFT_MARGIN = 10;
	const double BUTTON_RIGHT_MARGIN = 10;
	const double BUTTON_HORIZONTAL_MARGIN = BUTTON_LEFT_MARGIN + BUTTON_RIGHT_MARGIN;
	// The margin on the top/bottom sides of the button sprite. The bottom segment also includes a button
	// that uses the same value.
	const double BUTTON_TOP_MARGIN = 10;
	const double BUTTON_BOTTOM_MARGIN = 10;
	const double BUTTON_VERTICAL_MARGIN = BUTTON_TOP_MARGIN + BUTTON_BOTTOM_MARGIN;
	// The width of the padding used on the left/right sides of each segment, in pixels.
	const double LEFT_PADDING = 10;
	const double RIGHT_PADDING = 10;
	const double HORIZONTAL_PADDING = RIGHT_PADDING + LEFT_PADDING;
	// The height of the padding used by the top/bottom segment, in pixels.
	const double TOP_PADDING = 10;
	const double BOTTOM_PADDING = 10;
	const double VERTICAL_PADDING = TOP_PADDING + BOTTOM_PADDING;
	// The width of the padding at the beginning/end of an input field.
	const double INPUT_LEFT_PADDING = 5;
	const double INPUT_RIGHT_PADDING = 5;
	const double INPUT_HORIZONTAL_PADDING = INPUT_LEFT_PADDING + INPUT_RIGHT_PADDING;
	// The height of the padding at the top/bottom of an input field.
	const double INPUT_TOP_PADDING = 2;
	const double INPUT_BOTTOM_PADDING = 2;
	const double INPUT_VERTICAL_PADDING = INPUT_TOP_PADDING + INPUT_BOTTOM_PADDING;
	// The height of an input field in pixels.
	const double INPUT_HEIGHT = 20;


protected:
	std::shared_ptr<TextArea> text;
	int minHeight;
	// The number of extra segments in this dialog.
	int extensionCount;

	// TODO: what to do with this:
	std::function<bool(const std::string &, char)> filterCharFun;
	// TODO: ---- cut ----

	bool allowsFastForward;
	bool forceWide;
	bool isWide;
	int flickerTime = 0;

	Rectangle textRect;
	std::string input;
	InputType hasTextEntry;

	std::array<bool, 4> isButtonDisabled{};
	std::array<FunctionButton, 4> buttonList;
	std::array<Point, 4> buttonPos;
	int activeButton;
	int closeButton;
	int numButtons;

	const System *system = nullptr;
	PlayerInfo *player = nullptr;
};



template <class T>
DialogPanel::FunctionButton::FunctionButton(T *panel, const std::string &buttonLabel, SDL_Keycode buttonKey,
	bool(T:: *buttonAction)(const std::string &), bool(T:: *validateFun)(const std::string &))
	: buttonLabel(buttonLabel), buttonKey(buttonKey),
	buttonAction(std::bind(buttonAction, panel, std::placeholders::_1)),
	validateStringFun(std::bind(validateFun, panel, std::placeholders::_1))
{
}



template <class T>
DialogPanel::FunctionButton::FunctionButton(T *panel, const std::string &buttonLabel, SDL_Keycode buttonKey,
	bool(T:: *buttonAction)(const std::string &))
	: buttonLabel(buttonLabel), buttonKey(buttonKey),
	buttonAction(std::bind(buttonAction, panel, std::placeholders::_1))
{
}

//
//
// template <class T>
// DialogPanel::FunctionButton::FunctionButton(T *panel, const std::string &buttonLabel, SDL_Keycode buttonKey,
// 	bool(T:: *buttonActionPtr)(std::string *))
// 	: buttonLabel(buttonLabel), buttonKey(buttonKey),
// 	buttonActionPtr(std::bind(buttonActionPtr, panel, std::placeholders::_1))
// {
// }



template<class T>
DialogPanel *DialogPanel::CallFunctionOnExit(T *t, void (T::*fun)(bool), std::string message,
	Truncate truncate, bool allowsFastForward)
{
	DialogInit init;
	init.message = std::move(message);
	init.buttonOne.boolFun = std::bind(fun, t, std::placeholders::_1);
	init.truncate = truncate;
	init.allowsFastForward = allowsFastForward;
	return new DialogPanel(init);
}



template<class T>
DialogPanel *DialogPanel::CallFunctionIfOk(T *t, void (T::*fun)(), std::string message,
	Truncate truncate, bool allowsFastForward, int minHeight, bool forceWide)
{
	DialogInit init;
	init.message = std::move(message);
	init.buttonOne.voidFun = std::bind(fun, t);
	init.truncate = truncate;
	init.allowsFastForward = allowsFastForward;
	init.hasInputType = NONE;
	init.minHeight = minHeight;
	init.forceWide = forceWide;
	return new DialogPanel(init);
}



template<class T>
DialogPanel *DialogPanel::RequestString(T *t, void (T::*fun)(const std::string &), std::string message,
	std::string initialValue, Truncate truncate, bool allowsFastForward)
{
	DialogInit init;
	init.message = std::move(message);
	init.initialValue = std::move(initialValue);
	init.buttonOne.stringFun = std::bind(fun, t, std::placeholders::_1);
	init.truncate = truncate;
	init.allowsFastForward = allowsFastForward;
	return new DialogPanel(init);
}



template<class T>
DialogPanel *DialogPanel::RequestInteger(T *t, void (T::*fun)(int), std::string message,
	std::optional<int> initialValue, Truncate truncate, bool allowsFastForward)
{
	DialogInit init;
	init.message = std::move(message);
	if(initialValue.has_value())
		init.initialValue = std::to_string(initialValue.value());
	init.buttonOne.intFun = std::bind(fun, t, std::placeholders::_1);
	init.truncate = truncate;
	init.allowsFastForward = allowsFastForward;
	return new DialogPanel(init);
}



template<class T>
DialogPanel *DialogPanel::RequestDouble(T *t, void (T::*fun)(double), std::string message,
	std::optional<double> initialValue, Truncate truncate,
	bool allowsFastForward)
{
	DialogInit init;
	init.message = std::move(message);
	if(initialValue.has_value())
		init.initialValue = Format::StripCommas(Format::Number(initialValue.value(), 5));
	init.buttonOne.doubleFun = std::bind(fun, t, std::placeholders::_1);
	init.truncate = truncate;
	init.allowsFastForward = allowsFastForward;
	return new DialogPanel(init);
}



template<class T>
DialogPanel *DialogPanel::RequestStringWithValidation(T *t, void (T::*fun)(const std::string &),
	std::function<bool(const std::string &)> validate, std::string message, std::string initialValue,
	Truncate truncate, bool allowsFastForward, int minHeight, bool forceWide)
{
	DialogInit init;
	init.message = std::move(message);
	init.initialValue = std::move(initialValue);
	init.hasInputType = STRING;
	init.buttonOne.stringFun = std::bind(fun, t, std::placeholders::_1);
	init.buttonOne.validateStringFun = std::move(validate);
	init.truncate = truncate;
	init.allowsFastForward = allowsFastForward;
	init.minHeight = minHeight;
	init.forceWide = forceWide;
	return new DialogPanel(init);
}



template<class T>
DialogPanel *DialogPanel::RequestStringWithCharFilter(T *t, void (T::*fun)(const std::string &),
	std::function<bool(const std::string &, char)> filter, std::string message, std::string initialValue,
	Truncate truncate, bool allowsFastForward)
{
	DialogInit init;
	init.message = std::move(message);
	init.initialValue = std::move(initialValue);
	init.hasInputType = STRING;
	init.buttonOne.stringFun = std::bind(fun, t, std::placeholders::_1);
	init.filterCharFun = std::move(filter);
	init.truncate = truncate;
	init.allowsFastForward = allowsFastForward;
	return new DialogPanel(init);
}



template<class T>
DialogPanel *DialogPanel::RequestIntegerWithValidation(T *t, void (T::*fun)(int),
	std::function<bool(int)> validate, std::string message, std::optional<int> initialValue,
	Truncate truncate, bool allowsFastForward)
{
	DialogInit init;
	init.message = std::move(message);
	if(initialValue.has_value())
		init.initialValue = std::to_string(initialValue.value());
	init.hasInputType = INTEGER;
	init.buttonOne.intFun = std::bind(fun, t, std::placeholders::_1);
	init.buttonOne.validateIntFun = std::move(validate);
	init.truncate = truncate;
	init.allowsFastForward = allowsFastForward;
	return new DialogPanel(init);
}



template<class T>
DialogPanel *DialogPanel::RequestDoubleWithValidation(T *t, void (T::*fun)(double),
	std::function<bool(double)> validate, std::string message, std::optional<double> initialValue,
	Truncate truncate, bool allowsFastForward)
{
	DialogInit init;
	init.message = std::move(message);
	if(initialValue.has_value())
		init.initialValue = Format::StripCommas(Format::Number(initialValue.value(), 5));
	init.hasInputType = DOUBLE;
	init.buttonOne.doubleFun = std::bind(fun, t, std::placeholders::_1);
	init.buttonOne.validateDoubleFun = std::move(validate);
	init.truncate = truncate;
	init.allowsFastForward = allowsFastForward;
	return new DialogPanel(init);
}



template<class T>
DialogPanel *DialogPanel::RequestPositiveInteger(T *t, void (T::*fun)(int), std::string message,
	std::optional<int> initialValue, Truncate truncate, bool allowsFastForward)
{
	return DialogPanel::RequestIntegerWithValidation(t, fun, [](int value) -> bool { return value > 0; },
		message, initialValue, truncate, allowsFastForward);
}

template <class T>
DialogPanel *DialogPanel::MultiButtonDialog(T *t, std::string message, std::string initialValue,
	const FunctionButton &buttonOne, const std::optional<FunctionButton> &buttonTwo,
	const std::optional<FunctionButton> &buttonThree, const std::optional<FunctionButton> &buttonFour,
	int minHeight, bool forceWide, InputType inputType, int closeButton)
{
	DialogInit init;
	init.message = std::move(message);
	init.initialValue = std::move(initialValue);
	init.hasInputType = inputType;
	init.buttonOne = buttonOne;
	if(buttonTwo.has_value())
		init.buttonTwo = buttonTwo.value();
	if(buttonThree.has_value())
		init.buttonThree = buttonThree.value();
	if(buttonFour.has_value())
		init.buttonFour = buttonFour.value();
	init.minHeight = minHeight;
	init.forceWide = forceWide;
	init.closeButton = closeButton;
	return new DialogPanel(init);
}

