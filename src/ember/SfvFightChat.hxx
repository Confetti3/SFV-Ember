#pragma once

// Fight chat over SFV's room games (EMBER_LIBRARY.md section 68; the
// library's docs/design/FIGHT_CHAT.md): the room's chat over a fight this
// copy plays or watches, and the message box the message key opens there
// (Settings > Interface > Room layout: Enter, T, Y or Off). The feed, the
// box, the room's rules and the player's choices are the library's: the
// shell draws them (ShellHost's Draw and Background, at the seat below), the
// window's keys reach the box through the library's one fight chat object
// (sf4e::overlay::FightChat(), a FightCompose whose TakeMessage SfvShell's
// TakesMessage calls), and what an open box holds from the fight is the
// library's (input::CapturesInput). This is where SFV meets them:
//   - where this copy is in a room's game (FightPlaceOf), which the pointer
//     over the game reads too (SfvShell);
//   - the seat (FightChatSeatOf): the fight the render thread's frame shows,
//     and whether anything is over it.
//
// With Chat in matches Off the library's choices, read from each frame's
// snapshot, leave no message key (FightChatPreferences::KeyInEffect), so
// Enter, T and Y are the game's.
//
// A watcher has the feed and the box, and no fighter. A replay's playback
// has no fight chat: no battle is in play for the runtime then.

#include "sf4e/sf4e__NetplayFacade.hxx"
#include "ui/FightChatBox.hxx"

namespace sfve::adapter {

// Where this copy is in a room's game, as a frame of the runtime's
// presentation shows it: its session's fighter, or a watcher (a session, and
// the game the runtime says it watches). Neither for P1's session kept for
// its watchers after a game, with the main menu in front, nor for a replay's
// playback, which puts no battle in play for the runtime.
enum class FightPlace { None, Fighter, Watcher };
FightPlace FightPlaceOf(const sf4e::NetplayFacade::PresentationSnapshot& frame);

// Render thread, inside ImGui's frame: where fight chat finds the fight this
// frame (ui::FightChatSeat): a room's game this copy fights or watches
// (FightPlaceOf), `clear` when nothing is over it (ui::PassiveOverlayShown),
// and `strip`, where the match HUD drew its strip's panel (DrawSfvMatchHud),
// which fight chat keeps off.
sf4e::ui::FightChatSeat FightChatSeatOf(const sf4e::NetplayFacade::PresentationSnapshot& frame, bool clear,
	const sf4e::ui::MatchStripBox& strip);

} // namespace sfve::adapter
