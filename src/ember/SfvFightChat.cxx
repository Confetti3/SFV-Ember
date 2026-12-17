#include "ember/SfvFightChat.hxx"

#include "overlay/Overlay.hxx"

#include "sf4e/sf4e__FightChat.hxx"

namespace sfve::adapter {

FightPlace FightPlaceOf(const sf4e::NetplayFacade::PresentationSnapshot& frame)
{
	if (frame.localFighter) return FightPlace::Fighter;
	// A session alone is no watched game: P1's lives on after the game for its
	// watchers (the runtime's drain), at the main menu.
	const bool watching = frame.ggpoSessionActive && frame.runtime && frame.runtime->watchedGame.Active();
	return watching ? FightPlace::Watcher : FightPlace::None;
}

sf4e::ui::FightChatSeat FightChatSeatOf(const sf4e::NetplayFacade::PresentationSnapshot& frame, bool clear, const sf4e::ui::MatchStripBox& strip)
{
	const FightPlace place = FightPlaceOf(frame);
	sf4e::ui::FightChatSeat seat;
	seat.fighting = place != FightPlace::None;
	seat.fighter = place == FightPlace::Fighter;
	seat.clear = clear;
	seat.focused = overlay::GameWindowFocused();
	seat.open = sf4e::overlay::FightChat().Open();
	seat.strip = strip;
	return seat;
}

} // namespace sfve::adapter
