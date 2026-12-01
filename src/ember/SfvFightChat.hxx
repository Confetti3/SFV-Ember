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
// (input::QuickChatChord). This is where SFV meets them:
//   - the seat (FightChatSeatOf): the fight the render thread's frame shows,
//     and whether anything is over it;
//   - the pad (FightChatPad, UpdateFightChatPad): once a game frame, before
//     the battle's, the chord on the gameplay pad as the game last read it,
//     so a pad that is unplugged while Back is held leaves nothing held;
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

#include "common/FightChatInput.hxx"
#include "common/QuickChatPad.hxx"
#include "sf4e/sf4e__NetplayFacade.hxx"
#include "ui/FightChatBox.hxx"

#include <cstdint>

namespace sfve::adapter {

// Render thread, inside ImGui's frame: where fight chat finds the fight this
// frame (ui::FightChatSeat). A room's game this copy fights (its session's
// fighter) or watches (a session, and the game the runtime says it watches);
// not P1's session kept for its watchers after a game, with the main menu in
// front. Clear while neither Ember's menu (`shellShown`), the Training lab's
// controls nor the game's pause is over it; `strip`: where the match HUD drew
// its strip's panel (DrawSfvMatchHud), which fight chat keeps off.
sf4e::ui::FightChatSeat FightChatSeatOf(const sf4e::NetplayFacade::PresentationSnapshot& frame, bool shellShown,
	const sf4e::ui::MatchStripBox& strip);

// The gameplay pad's part of fight chat, as SF4 Ember's pad update has it
// (the library's sf4e__Pad.cxx).
class FightChatPad {
public:
	// One game frame. `live`: quick lines can be sent (a room's game this
	// copy fights, with the player's quick lines on); `captured`: Ember holds
	// the game's input (input::CapturesInput), read once for the chord and
	// the hold, so a message box opening meanwhile is the next frame's;
	// `buttons`: the gameplay pad's, in the physical word (PadKind.hxx) with
	// its directions. Tells `chat` whether quick lines are live, which F1 to
	// F4 follow (FightChatInput::TakeKey), posts the lines the chord chose,
	// and returns what the fight's input gives up.
	mod::input::FightInputHold Update(sf4e::input::FightChatInput& chat, bool live, bool captured, std::uint32_t buttons);

private:
	sf4e::input::QuickChatChord chord_;
};

// Game thread, once a game frame before the battle's (SfvShell): the pad's
// part of fight chat on the gameplay pad as the game last read it, with the
// player's choices from this frame's snapshot, and the hold it gives the
// fight (mod::input::HoldFightInput). `captured` as FightChatPad::Update has it.
void UpdateFightChatPad(bool captured);

} // namespace sfve::adapter
