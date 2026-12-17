// Fight chat over SFV's room games (SfvFightChat, mod/FightInputHold.hxx),
// checked without the game: what each hold keeps of the fight's input, the
// library's message box that takes the message key, and the seat the shell
// draws fight chat at, for a fighter, a watcher, P1's session kept for its
// watchers and a replay.

#include <doctest/doctest.h>

#include "ember/SfvFightChat.hxx"
#include "common/FightCompose.hxx"
#include "common/WindowKey.hxx"
#include "mod/FightInputHold.hxx"
#include "mod/IntroSkip.hxx"
#include "sf4e/sf4e__FightChat.hxx"

#include <memory>

using sfve::PackedInput;
using sfve::adapter::FightChatSeatOf;
using sfve::mod::input::FightInputHold;
using sfve::mod::input::Withhold;
namespace in = sfve::mod::input;
namespace input = sf4e::input;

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

TEST_CASE("a hold keeps all of the player's input or nothing")
{
	const PackedInput played = in::kUp | in::kRight | in::kLP | in::kHK;
	CHECK(Withhold(played, FightInputHold::None) == played);
	CHECK(Withhold(played, FightInputHold::All) == 0u);
	// In the scenes only the skip request counts: a press made while typing
	// skips nothing.
	CHECK(Withhold(sfve::mod::intro_skip::kSkipBit | in::kDown, FightInputHold::None) == (sfve::mod::intro_skip::kSkipBit | in::kDown));
	CHECK(Withhold(sfve::mod::intro_skip::kSkipBit | in::kLP, FightInputHold::All) == 0u);
	in::HoldFightInput(FightInputHold::All);
	CHECK(in::FightInputHeld() == FightInputHold::All);
	in::HoldFightInput(FightInputHold::None);
	CHECK(in::FightInputHeld() == FightInputHold::None);
}

TEST_CASE("the fight chat message box takes its key only while nothing of Ember's holds the window")
{
	input::FightCompose& chat = sf4e::overlay::FightChat();
	chat.Offer(0);
	CHECK_FALSE(chat.Open());
	constexpr unsigned long long Enter = 0x0D; // VK_RETURN
	// Offered on Enter: its key opens the box only while nothing of Ember's
	// holds the window's keys. Releases and other keys are not the box's.
	chat.Offer(static_cast<unsigned>(Enter));
	CHECK_FALSE(chat.TakeMessage(input::WindowKeyUp, Enter, 1, true));
	CHECK_FALSE(chat.TakeMessage(input::WindowKeyDown, 0x41, 1, true));
	CHECK_FALSE(chat.TakeMessage(input::WindowKeyDown, Enter, 1, false));
	CHECK(chat.TakeMessage(input::WindowKeyDown, Enter, 1, true));
	CHECK(chat.Open());
	chat.Offer(0);
	CHECK_FALSE(chat.Open());
}

TEST_CASE("fight chat's seat: a room's game this copy fights or watches, clear while nothing is over it")
{
	const sf4e::ui::MatchStripBox strip{10, 20, 30, 40, true};
	const sf4e::ui::FightChatSeat fought = FightChatSeatOf(Frame(true, true, false), true, strip);
	CHECK(fought.fighting);
	CHECK(fought.fighter);
	CHECK(fought.clear);
	CHECK(fought.strip.valid);
	CHECK(fought.strip.x1 == 30);
	const sf4e::ui::FightChatSeat watched = FightChatSeatOf(Frame(true, false, true), true, {});
	CHECK(watched.fighting);
	CHECK_FALSE(watched.fighter);
	CHECK_FALSE(watched.strip.valid);
	// Something over the fight (the post-match prompt, a Practice match's menu): nothing shows.
	CHECK_FALSE(FightChatSeatOf(Frame(true, true, false), false, strip).clear);
}

TEST_CASE("no fight chat for P1's session kept for its watchers, nor for a replay's playback")
{
	// After the game P1's session lives on for its watchers, with the main menu in front.
	CHECK_FALSE(FightChatSeatOf(Frame(true, false, false), true, {}).fighting);
	// A replay's playback is no battle in play for the runtime: no session.
	CHECK_FALSE(FightChatSeatOf(Frame(false, false, false), true, {}).fighting);
	// A watched game whose session has not started, or has ended.
	CHECK_FALSE(FightChatSeatOf(Frame(false, false, true), true, {}).fighting);
}
