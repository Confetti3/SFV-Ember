// Fight chat over SFV's room games (SfvFightChat, mod/FightInputHold.hxx),
// checked without the game: what each hold keeps of the fight's input; the
// pad's quick line chord, the hold it gives the fight and the F keys that
// follow its decision; and the seat the shell draws fight chat at, for a
// fighter, a watcher, P1's session kept for its watchers and a replay.

#include <doctest/doctest.h>

#include "ember/SfvFightChat.hxx"
#include "mod/FightInputHold.hxx"
#include "mod/IntroSkip.hxx"

#include <windows.h>

#include <memory>

using sfve::PackedInput;
using sfve::adapter::FightChatPad;
using sfve::adapter::FightChatSeatOf;
using sfve::mod::input::FightInputHold;
using sfve::mod::input::Withhold;
namespace in = sfve::mod::input;
namespace pad = sf4e::input;

namespace {

namespace facade = sf4e::NetplayFacade;

// A frame of the runtime's presentation: a session or none, this copy its
// fighter or not, and the room's game the runtime says it watches.
facade::PresentationSnapshot Frame(bool session, bool fighter, bool watched)
{
	auto runtime = std::make_shared<facade::RuntimeSnapshot>();
	if (watched) runtime->watchedGame = {0, 7};
	facade::PresentationSnapshot frame;
	frame.runtime = runtime;
	frame.ggpoSessionActive = session;
	frame.localFighter = session && fighter;
	return frame;
}

} // namespace

TEST_CASE("a hold keeps all of the player's input, its directions, or nothing")
{
	const PackedInput played = in::kUp | in::kRight | in::kLP | in::kHK;
	CHECK(Withhold(played, FightInputHold::None) == played);
	CHECK(Withhold(played, FightInputHold::Directions) == (in::kLP | in::kHK));
	CHECK(Withhold(in::kUp | in::kDown | in::kLeft | in::kRight, FightInputHold::Directions) == 0u);
	CHECK(Withhold(played, FightInputHold::All) == 0u);
	// In the scenes only the skip request counts: the chord leaves it, and a
	// press made while typing skips nothing.
	CHECK(Withhold(sfve::mod::intro_skip::kSkipBit | in::kDown, FightInputHold::Directions) == sfve::mod::intro_skip::kSkipBit);
	CHECK(Withhold(sfve::mod::intro_skip::kSkipBit | in::kLP, FightInputHold::All) == 0u);
}

TEST_CASE("Back and a direction send that slot's line once, and the directions are the chord's while Back is held")
{
	pad::FightChatInput chat;
	FightChatPad chord;
	CHECK(chord.Update(chat, true, false, 0) == FightInputHold::None);
	CHECK(chord.Update(chat, true, false, pad::PhysicalBack) == FightInputHold::Directions);
	CHECK(chat.TakeQuickLines() == 0u);
	CHECK(chord.Update(chat, true, false, pad::PhysicalBack | pad::PhysicalUp) == FightInputHold::Directions);
	CHECK(chat.TakeQuickLines() == (1u << 0));
	// Held, it sends nothing more; Left goes down beside it and sends slot 3.
	CHECK(chord.Update(chat, true, false, pad::PhysicalBack | pad::PhysicalUp) == FightInputHold::Directions);
	CHECK(chat.TakeQuickLines() == 0u);
	CHECK(chord.Update(chat, true, false, pad::PhysicalBack | pad::PhysicalUp | pad::PhysicalLeft) == FightInputHold::Directions);
	CHECK(chat.TakeQuickLines() == (1u << 3));
	// Back let go: a direction still held is the fighter's again.
	CHECK(chord.Update(chat, true, false, pad::PhysicalUp) == FightInputHold::None);
	CHECK(chat.TakeQuickLines() == 0u);
}

TEST_CASE("with quick lines off, Back and a direction are the game's, and so are F1 to F4")
{
	// A watcher, a fight this copy does not play, or Chat in matches Off
	// (FightChatPreferences::QuickLinesOn): not live.
	pad::FightChatInput chat;
	FightChatPad chord;
	CHECK(chord.Update(chat, false, false, pad::PhysicalBack) == FightInputHold::None);
	CHECK(chord.Update(chat, false, false, pad::PhysicalBack | pad::PhysicalRight) == FightInputHold::None);
	CHECK(chat.TakeQuickLines() == 0u);
	CHECK_FALSE(chat.TakeKey(WM_KEYDOWN, VK_F2, 0, true));
	CHECK(chat.TakeQuickLines() == 0u);
	// Live, F2 sends slot 1 and never reaches the game.
	chord.Update(chat, true, false, 0);
	CHECK(chat.TakeKey(WM_KEYDOWN, VK_F2, 0, true));
	CHECK(chat.TakeQuickLines() == (1u << 1));
}

TEST_CASE("while Ember holds the game's input the fight gets nothing, and the chord sends no line")
{
	pad::FightChatInput chat;
	FightChatPad chord;
	CHECK(chord.Update(chat, true, true, 0) == FightInputHold::All);
	CHECK(chord.Update(chat, true, true, pad::PhysicalBack | pad::PhysicalDown) == FightInputHold::All);
	CHECK(chat.TakeQuickLines() == 0u);
	// A Back still down when Ember lets go is no chord until it is pressed again.
	CHECK(chord.Update(chat, true, false, pad::PhysicalBack | pad::PhysicalDown) == FightInputHold::None);
	CHECK(chord.Update(chat, true, false, pad::PhysicalDown) == FightInputHold::None);
	CHECK(chord.Update(chat, true, false, pad::PhysicalBack | pad::PhysicalDown) == FightInputHold::Directions);
	CHECK(chat.TakeQuickLines() == 0u);
	CHECK(chord.Update(chat, true, false, pad::PhysicalBack) == FightInputHold::Directions);
	CHECK(chord.Update(chat, true, false, pad::PhysicalBack | pad::PhysicalDown) == FightInputHold::Directions);
	CHECK(chat.TakeQuickLines() == (1u << 2));
}

TEST_CASE("fight chat's seat: a room's game this copy fights or watches, clear while the shell is not over it")
{
	const sf4e::ui::MatchStripBox strip{10, 20, 30, 40, true};
	const sf4e::ui::FightChatSeat fought = FightChatSeatOf(Frame(true, true, false), false, strip);
	CHECK(fought.fighting);
	CHECK(fought.fighter);
	CHECK(fought.clear);
	CHECK(fought.strip.valid);
	CHECK(fought.strip.x1 == 30);
	const sf4e::ui::FightChatSeat watched = FightChatSeatOf(Frame(true, false, true), false, {});
	CHECK(watched.fighting);
	CHECK_FALSE(watched.fighter);
	CHECK_FALSE(watched.strip.valid);
	// The shell over the fight (the post-match prompt, a Practice match's menu): nothing shows.
	CHECK_FALSE(FightChatSeatOf(Frame(true, true, false), true, strip).clear);
}

TEST_CASE("no fight chat for P1's session kept for its watchers, nor for a replay's playback")
{
	// After the game P1's session lives on for its watchers, with the main menu in front.
	CHECK_FALSE(FightChatSeatOf(Frame(true, false, false), false, {}).fighting);
	// A replay's playback is no battle in play for the runtime: no session.
	CHECK_FALSE(FightChatSeatOf(Frame(false, false, false), false, {}).fighting);
	// A watched game whose session has not started, or has ended.
	CHECK_FALSE(FightChatSeatOf(Frame(false, false, true), false, {}).fighting);
}
