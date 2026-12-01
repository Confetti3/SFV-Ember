#pragma once

// Fight chat over SFV's room games (EMBER_LIBRARY.md section 68; the
// library's docs/design/FIGHT_CHAT.md): the room's chat over a fight this
// copy plays or watches, the message box the message key opens there
// (Settings > Interface > Room layout: Enter, T, Y or Off), and the quick
// lines, the pad's Back with a direction or F1 to F4, in a fight this copy
// plays. The feed, the box, the lines, the room's rules and the player's
// choices are the library's: the shell draws them (ShellHost's Draw and
// Background, at the seat below), the window's keys reach them through the
// library's one fight chat input (sf4e::overlay::FightChat(), whose TakeKey
// SfvShell's TakesMessage calls), and the chord is the library's
// (FightChatInput::SamplePad). This is where SFV meets them:
//   - where this copy is in a room's game (FightPlaceOf), which the pointer
//     over the game reads too (SfvShell);
//   - the seat (FightChatSeatOf): the fight the render thread's frame shows,
//     and whether anything is over it;
//   - the pad (UpdateFightChatPad): once a game frame, before the battle's,
//     the chord on the gameplay pad as the game last read it, so a pad that
//     is unplugged while Back is held leaves nothing held;
//   - what the fight's input gives up (mod/FightInputHold.hxx), which the
//     netplay mode clears from this copy's input before it is shared: all of
//     it while Ember holds the game's input (the message box is one of its
//     owners, input::CapturesInput), so the fighter stands still, and the
//     directions while the chord's Back is held.
// With Chat in matches Off none of it acts: the library's choices, read from
// each frame's snapshot, leave no message key and no quick lines
// (FightChatPreferences::KeyInEffect and QuickLinesOn), so Enter, F1 to F4
// and Back with a direction are the game's.
//
// A watcher has the feed and the box, and neither quick lines nor a fighter.
// A replay's playback has no fight chat: no battle is in play for the runtime
// then.

#include "mod/FightInputHold.hxx"

#include "common/QuickChatPad.hxx"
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

// What the fight's input gives up after the pad's update: all of it while
// Ember holds the game's input (`captured`, as the update read it), and the
// directions while the chord holds Back (`chord.native`). SFV's fight input
// has no Back of its own.
mod::input::FightInputHold FightInputHoldOf(bool captured, const sf4e::input::QuickChatSample& chord);

// Game thread, once a game frame before the battle's (SfvShell): the
// library's pad update (FightChatInput::SamplePad) on the gameplay pad as the
// game last read it, quick lines live in a room's game this copy fights with
// the player's quick lines on (this frame's snapshot), and the hold it gives
// the fight (mod::input::HoldFightInput). `captured`: Ember holds the game's
// input (input::CapturesInput).
void UpdateFightChatPad(bool captured);

} // namespace sfve::adapter
