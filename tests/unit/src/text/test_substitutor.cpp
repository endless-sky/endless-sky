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

	Substitutor::ConditionGetter getter = [](const std::string &name)
	{
		auto found = conditions.find(name);
		return found == conditions.end() ? 0 : found->second;
	};
// #endregion mock data



// #region unit tests
TEST_CASE( "Substitutor::ExpandConditions", "[Substitutor][ExpandConditions]") {
	SECTION( "no format@ specified" ) {
		CHECK( Substitutor::ExpandConditions("__&[zero]__&[negative]__", getter) == "__0__-5__" );
		CHECK( Substitutor::ExpandConditions("__&[zero]__&[negative]", getter) == "__0__-5" );
		CHECK( Substitutor::ExpandConditions("__&[zero]&[negative]__", getter) == "__0-5__" );
		CHECK( Substitutor::ExpandConditions("&[zero]__&[negative]__", getter) == "0__-5__" );
	}
	SECTION( "unbalanced []" ) {
		CHECK( Substitutor::ExpandConditions("&[positive]__&[", getter) == "61__&[" );
		CHECK( Substitutor::ExpandConditions("&[positive]__&[@", getter) == "61__&[@" );
		CHECK( Substitutor::ExpandConditions("&[positive]__&[-@", getter) == "61__&[-@" );
		CHECK( Substitutor::ExpandConditions("&[positive]__&[[[-][]]@", getter) == "61__&[[[-][]]@" );
		CHECK( Substitutor::ExpandConditions("&[positive]__&[[]@[", getter) == "61__&[[]@[" );
	}
	SECTION( "specify the format@" ) {
		CHECK( Substitutor::ExpandConditions("__&[number@negative]__", getter) == "__-5__" );
		CHECK( Substitutor::ExpandConditions("__&[number@big test]__", getter) == "__30,103,010,301__" );
		CHECK( Substitutor::ExpandConditions("__&[raw@raw test]__", getter) == "__1810244__" );
		CHECK( Substitutor::ExpandConditions("__&[tons@mass test]__", getter) == "__4,361,000 tons__" );
		CHECK( Substitutor::ExpandConditions("__&[scaled@scaled test]__", getter) == "__3.361B__" );
		CHECK( Substitutor::ExpandConditions("__&[credits@credits test]__", getter) == "__-2.361M credits__" );
		CHECK( Substitutor::ExpandConditions("__&[playtime@playtime test]__", getter) == "__57d 20h 53m 20s__" );
	}
	SECTION( "balanced []" ) {
		CHECK( Substitutor::ExpandConditions("__&[balanced[][[]][]]__", getter) == "__4,361,000__" );
		CHECK( Substitutor::ExpandConditions("__&[raw@balanced[][[]][]]__", getter) == "__4361000__" );
		CHECK( Substitutor::ExpandConditions("__&[number@balanced[][[]][]]__", getter) == "__4,361,000__" );
		CHECK( Substitutor::ExpandConditions("__&[scaled@balanced[][[]][]]__", getter) == "__4.361M__" );
		CHECK( Substitutor::ExpandConditions("__&[credits@balanced[][[]][]]__", getter) == "__4.361M credits__" );
		CHECK( Substitutor::ExpandConditions("__&[tons@balanced[][[]][]]__", getter) == "__4,361,000 tons__" );
		CHECK( Substitutor::ExpandConditions("__&[playtime@balanced[][[]][]]__", getter) == "__50d 11h 23m 20s__" );
	}
	SECTION( "corner cases" ) {
		CHECK( Substitutor::ExpandConditions("&[]", getter) == "0" );
		CHECK( Substitutor::ExpandConditions("[tons@positive]", getter) == "[tons@positive]" );
		CHECK( Substitutor::ExpandConditions("&tons@positive", getter) == "&tons@positive" );
		CHECK( Substitutor::ExpandConditions("&]tons@positive[", getter) == "&]tons@positive[" );
		CHECK( Substitutor::ExpandConditions("&[@]", getter) == "0" );
		CHECK( Substitutor::ExpandConditions("&[@@]", getter) == "38" );
		CHECK( Substitutor::ExpandConditions("&[[@invalid@]@positive]", getter) == "61" );
		CHECK( Substitutor::ExpandConditions("__&[balanced at [[@]]]__", getter) == "__33,104__" );
		CHECK( Substitutor::ExpandConditions("", getter) == "" );
		CHECK( Substitutor::ExpandConditions("I AM A PRETTY CHICKEN", getter) == "I AM A PRETTY CHICKEN");
	}
	SECTION( "word form" ) {
		CHECK( Substitutor::ExpandConditions("&[words@zero]", getter) == "zero" );
		CHECK( Substitutor::ExpandConditions("&[chicago@zero]", getter) == "zero" );
		CHECK( Substitutor::ExpandConditions("&[mla@zero]", getter) == "zero" );
		CHECK( Substitutor::ExpandConditions("&[words@negative]", getter) == "negative five" );
		CHECK( Substitutor::ExpandConditions("&[chicago@negative]", getter) == "negative five" );
		CHECK( Substitutor::ExpandConditions("&[mla@negative]", getter) == "negative five" );
		CHECK( Substitutor::ExpandConditions("&[words@big test]", getter) ==
			"thirty billion one hundred three million ten thousand three hundred one");
		CHECK( Substitutor::ExpandConditions("&[chicago@big test]", getter) == "30,103,010,301" );
		CHECK( Substitutor::ExpandConditions("&[mla@big test]", getter) == "30,103,010,301" );
		CHECK( Substitutor::ExpandConditions("&[Words@big test]", getter) ==
			"Thirty billion one hundred three million ten thousand three hundred one");
		CHECK( Substitutor::ExpandConditions("&[Chicago@big test]", getter) ==
			"Thirty billion one hundred three million ten thousand three hundred one");
		CHECK( Substitutor::ExpandConditions("&[Mla@big test]", getter) ==
			"Thirty billion one hundred three million ten thousand three hundred one");
		CHECK( Substitutor::ExpandConditions("&[words@twelve thousand]", getter) == "twelve thousand" );
		CHECK( Substitutor::ExpandConditions("&[chicago@twelve thousand]", getter) == "twelve thousand" );
		CHECK( Substitutor::ExpandConditions("&[mla@twelve thousand]", getter) == "12,000" );
		CHECK( Substitutor::ExpandConditions("&[mla@credits test]", getter) == "negative 2.361 million" );
	}
}
// #endregion unit tests

// #region benchmarks

} // test namespace
