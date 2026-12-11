/* SpaceportPanel.cpp
Copyright (c) 2014 by Michael Zahniser

Endless Sky is free software: you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later version.

Endless Sky is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
PARTICULAR PURPOSE. See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with
this program. If not, see <https://www.gnu.org/licenses/>.
*/

#include "SpaceportPanel.h"

#include "text/FontSet.h"
#include "text/Format.h"
#include "GameData.h"
#include "Government.h"
#include "Interface.h"
#include "News.h"
#include "Planet.h"
#include "PlayerInfo.h"
#include "Preferences.h"
#include "Random.h"
#include "Screen.h"
#include "text/Substitutor.h"
#include "TextArea.h"
#include "UI.h"

using namespace std;



SpaceportPanel::SpaceportPanel(PlayerInfo &player)
	: player(player), planet(*player.GetPlanet()), port(player.GetPlanet()->GetPort())
{
	SetTrapAllEvents(false);

	description = make_shared<TextArea>();
	description->SetFont(FontSet::Get(Preferences::GetFontSize()));
	description->SetColor(*GameData::Colors().Get("bright"));
	description->SetAlignment(Preferences::GetTextAlignment());
	AddChild(description);
}



void SpaceportPanel::UpdateNews()
{
	const News *news = PickNews();
	if(!news)
		return;
	hasNews = true;
	if(!newsMessage)
		InitNewsTextArea();

	// Randomly pick which portrait, if any, is to be shown. Depending on if
	// this news has a portrait, different interface information gets filled in.
	auto portrait = news->Portrait();
	// Cache the randomly picked results until the next update is requested.
	hasPortrait = portrait;
	newsInfo.SetSprite("portrait", portrait);
	newsInfo.SetString("name", news->SpeakerName() + ':');
	Substitutor substitutor(&player);
	substitutor.Add("<planet>", planet.DisplayName());
	if(planet.GetGovernment())
		substitutor.Add("<government>", planet.GetGovernment()->DisplayName());
	newsMessage->SetText(substitutor.Expand(news->Message()));
}



void SpaceportPanel::Step()
{
	if(GetUI().IsTop(this) && port.HasService(Port::ServicesType::OffersMissions))
	{
		Mission *mission = player.MissionToOffer(Mission::SPACEPORT);
		// Special case: if the player somehow got to the spaceport before all
		// landing missions were offered, they can still be offered here:
		if(!mission)
			mission = player.MissionToOffer(Mission::LANDING);
		if(mission)
			mission->Do(Mission::OFFER, player, &GetUI());
		else
			player.HandleBlockedMissions(Mission::SPACEPORT, GetUI());
	}
}



void SpaceportPanel::Draw()
{
	if(player.IsDead())
		return;

	// The description text needs to be updated, because player conditions can be changed
	// in the meantime, for example if the player accepts a mission on the Job Board.
	Substitutor substitutor(&player);
	substitutor.Add("<planet>", planet.DisplayName());
	if(planet.GetGovernment())
		substitutor.Add("<government>", planet.GetGovernment()->DisplayName());
	description->SetText(substitutor.Expand(port.Description().ToString()));

	if(port.Landscape())
	{
		Information info;
		info.SetSprite("port", port.Landscape());
		const Interface *ui = GameData::Interfaces().Get(Screen::Width() < 1280 ?
			"spaceport (small screen)" : "spaceport");
		ui->Draw(info);
	}

	if(hasNews)
	{
		const Interface *newsUi = GameData::Interfaces().Get(Screen::Width() < 1280 ?
			"news (small screen)" : "news");
		newsUi->Draw(newsInfo);
	}
}



void SpaceportPanel::UpdateTextDisplay()
{
	description->SetAlignment(Preferences::GetTextAlignment());
	description->SetFont(FontSet::Get(Preferences::GetFontSize()));
	if(newsMessage)
	{
		newsMessage->SetAlignment(Preferences::GetTextAlignment());
		newsMessage->SetFont(FontSet::Get(Preferences::GetFontSize()));
	}
}



void SpaceportPanel::Resize()
{
	const Interface *ui = GameData::Interfaces().Get(Screen::Width() < 1280 ?
		"spaceport (small screen)" : "spaceport");
	description->SetRect(ui->GetBox("content"));

	ResizeNewsTextArea();
}



void SpaceportPanel::InitNewsTextArea()
{
	newsMessage = make_shared<TextArea>();
	newsMessage->SetFont(FontSet::Get(Preferences::GetFontSize()));
	newsMessage->SetColor(*GameData::Colors().Get("bright"));
	newsMessage->SetAlignment(Preferences::GetTextAlignment());
	AddChild(newsMessage);

	ResizeNewsTextArea();
}



void SpaceportPanel::ResizeNewsTextArea() const
{
	if(!newsMessage)
		return;
	// TODO: Allow Interface to handle wrapped text directly.
	const Interface *newsUi = GameData::Interfaces().Get(Screen::Width() < 1280 ? "news (small screen)" : "news");
	Rectangle portraitWidth = newsUi->GetBox("message portrait");
	Rectangle normalWidth = newsUi->GetBox("message");
	newsMessage->SetRect(hasPortrait ? portraitWidth : normalWidth);
}



// Pick a random news object that applies to the player's planets and conditions.
// If there is no applicable news, this returns null.
const News *SpaceportPanel::PickNews() const
{
	if(!port.HasNews())
		return nullptr;

	vector<const News *> matches;
	const Planet *planet = player.GetPlanet();
	for(const auto &news : GameData::SpaceportNews() | views::values)
		if(!news.IsEmpty() && news.Matches(planet))
			matches.push_back(&news);

	return matches.empty() ? nullptr : matches[Random::Int(matches.size())];
}
