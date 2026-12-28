/* test_substitutor.cpp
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

#include "es-test.hpp"

// Include only the tested class's header.
#include "../../../../source/text/Substitutor.h"

// ... utility classes
#include "../../../../source/ConditionsStore.h"
#include "../../../../source/PlayerInfo.h"

// ... and any system includes needed for the test file.
#include <map>
#include <string>

namespace { // test namespace

// #region mock data

// Insert file-local data here, e.g. classes, structs, or fixtures that will be useful
// to help test this class/method.
	std::map<std::string, int64_t> conditions = {
		{ "zero", 0 }, // "0"
		{ "negative", -5 }, // "-5"
		{ "positive", 61 }, // "61"
		{ "twelve thousand", 12000 }, // "twelve thousand", "12,000"
		{ "mass test", 4361000 }, // "4,361,000 tons"
		{ "scaled test", 3361000000 }, // "3.361B"
		{ "raw test", 1810244 }, // "1810224"
		{ "big test", 30103010301 }, // "30,103,010,301"
		{ "credits test", -2361000 }, // "-2.361M credits"
		{ "playtime test", 5000000 }, // "50d 11h 23m 20s"
		{ "balanced[][[]][]", 4361000 }, // 4361000, 4,361,000, 4.361M, 4.361M credits, 4,361,000 tons, 50d 11h 23m 20s
		{ "balanced at [[@]]", 33104 }, // "33,104"
		{ "@", 38 } // "38"
	};
// #endregion mock data



// #region unit tests
TEST_CASE( "Substitutor::Expand", "[Substitutor][ExpandConditions]") {
	// Create a dummy player with populated conditions.
	PlayerInfo player;
	ConditionsStore &store = player.Conditions();
	for(const auto &[condition, value] : conditions)
		store[condition] = value;

	Substitutor substitutor(&player);
	SECTION( "no format@ specified" ) {
		CHECK( substitutor.Expand("__&[zero]__&[negative]__") == "__0__-5__" );
		CHECK( substitutor.Expand("__&[zero]__&[negative]") == "__0__-5" );
		CHECK( substitutor.Expand("__&[zero]&[negative]__") == "__0-5__" );
		CHECK( substitutor.Expand("&[zero]__&[negative]__") == "0__-5__" );
	}
	SECTION( "unbalanced []" ) {
		CHECK( substitutor.Expand("&[positive]__&[") == "61__&[" );
		CHECK( substitutor.Expand("&[positive]__&[@") == "61__&[@" );
		CHECK( substitutor.Expand("&[positive]__&[-@") == "61__&[-@" );
		CHECK( substitutor.Expand("&[positive]__&[[[-][]]@") == "61__&[[[-][]]@" );
		CHECK( substitutor.Expand("&[positive]__&[[]@[") == "61__&[[]@[" );
	}
	SECTION( "specify the format@" ) {
		CHECK( substitutor.Expand("__&[number@negative]__") == "__-5__" );
		CHECK( substitutor.Expand("__&[number@big test]__") == "__30,103,010,301__" );
		CHECK( substitutor.Expand("__&[raw@raw test]__") == "__1810244__" );
		CHECK( substitutor.Expand("__&[tons@mass test]__") == "__4,361,000 tons__" );
		CHECK( substitutor.Expand("__&[scaled@scaled test]__") == "__3.361B__" );
		CHECK( substitutor.Expand("__&[credits@credits test]__") == "__-2.361M credits__" );
		CHECK( substitutor.Expand("__&[playtime@playtime test]__") == "__57d 20h 53m 20s__" );
	}
	SECTION( "balanced []" ) {
		CHECK( substitutor.Expand("__&[balanced[][[]][]]__") == "__4,361,000__" );
		CHECK( substitutor.Expand("__&[raw@balanced[][[]][]]__") == "__4361000__" );
		CHECK( substitutor.Expand("__&[number@balanced[][[]][]]__") == "__4,361,000__" );
		CHECK( substitutor.Expand("__&[scaled@balanced[][[]][]]__") == "__4.361M__" );
		CHECK( substitutor.Expand("__&[credits@balanced[][[]][]]__") == "__4.361M credits__" );
		CHECK( substitutor.Expand("__&[tons@balanced[][[]][]]__") == "__4,361,000 tons__" );
		CHECK( substitutor.Expand("__&[playtime@balanced[][[]][]]__") == "__50d 11h 23m 20s__" );
	}
	SECTION( "corner cases" ) {
		CHECK( substitutor.Expand("&[]") == "0" );
		CHECK( substitutor.Expand("[tons@positive]") == "[tons@positive]" );
		CHECK( substitutor.Expand("&tons@positive") == "&tons@positive" );
		CHECK( substitutor.Expand("&]tons@positive[") == "&]tons@positive[" );
		CHECK( substitutor.Expand("&[@]") == "0" );
		CHECK( substitutor.Expand("&[@@]") == "38" );
		CHECK( substitutor.Expand("&[[@invalid@]@positive]") == "61" );
		CHECK( substitutor.Expand("__&[balanced at [[@]]]__") == "__33,104__" );
		CHECK( substitutor.Expand("") == "" );
		CHECK( substitutor.Expand("I AM A PRETTY CHICKEN") == "I AM A PRETTY CHICKEN");
	}
	SECTION( "word form" ) {
		CHECK( substitutor.Expand("&[words@zero]") == "zero" );
		CHECK( substitutor.Expand("&[chicago@zero]") == "zero" );
		CHECK( substitutor.Expand("&[mla@zero]") == "zero" );
		CHECK( substitutor.Expand("&[words@negative]") == "negative five" );
		CHECK( substitutor.Expand("&[chicago@negative]") == "negative five" );
		CHECK( substitutor.Expand("&[mla@negative]") == "negative five" );
		CHECK( substitutor.Expand("&[words@big test]") ==
			"thirty billion one hundred three million ten thousand three hundred one");
		CHECK( substitutor.Expand("&[chicago@big test]") == "30,103,010,301" );
		CHECK( substitutor.Expand("&[mla@big test]") == "30,103,010,301" );
		CHECK( substitutor.Expand("&[Words@big test]") ==
			"Thirty billion one hundred three million ten thousand three hundred one");
		CHECK( substitutor.Expand("&[Chicago@big test]") ==
			"Thirty billion one hundred three million ten thousand three hundred one");
		CHECK( substitutor.Expand("&[Mla@big test]") ==
			"Thirty billion one hundred three million ten thousand three hundred one");
		CHECK( substitutor.Expand("&[words@twelve thousand]") == "twelve thousand" );
		CHECK( substitutor.Expand("&[chicago@twelve thousand]") == "twelve thousand" );
		CHECK( substitutor.Expand("&[mla@twelve thousand]") == "12,000" );
		CHECK( substitutor.Expand("&[mla@credits test]") == "negative 2.361 million" );
	}
}
// #endregion unit tests

// #region benchmarks

} // test namespace
