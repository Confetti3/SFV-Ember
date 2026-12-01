#include "ember/SfvFightChat.hxx"

#include "ember/EmberHost.hxx"
#include "overlay/Overlay.hxx"

#include "sf4e/sf4e__FightChat.hxx"
#include "sf4e/sf4e__GameAdapter.hxx"

namespace sfve::adapter {

namespace {

namespace facade = sf4e::NetplayFacade;
using Hold = mod::input::FightInputHold;

} // namespace

FightPlace FightPlaceOf(const facade::PresentationSnapshot& frame)
{
	if (frame.localFighter) return FightPlace::Fighter;
	// A session alone is no watched game: P1's lives on after the game for its
	// watchers (the runtime's drain), at the main menu.
	const bool watching = frame.ggpoSessionActive && frame.runtime && frame.runtime->watchedGame.Active();
	return watching ? FightPlace::Watcher : FightPlace::None;
}

sf4e::ui::FightChatSeat FightChatSeatOf(const facade::PresentationSnapshot& frame, bool clear, const sf4e::ui::MatchStripBox& strip)
{
	const FightPlace place = FightPlaceOf(frame);
	sf4e::ui::FightChatSeat seat;
	seat.fighting = place != FightPlace::None;
	seat.fighter = place == FightPlace::Fighter;
	seat.clear = clear;
	seat.focused = overlay::GameWindowFocused();
	seat.open = sf4e::overlay::FightChat().Box().Open();
	seat.strip = strip;
	return seat;
}

Hold FightInputHoldOf(bool captured, const sf4e::input::QuickChatSample& chord)
{
	if (captured) return Hold::All;
	return chord.native ? Hold::Directions : Hold::None;
}

void UpdateFightChatPad(bool captured)
{
	bool live = false;
	unsigned directions = 0, buttons = 0;
	if (EmberRuntimeRunning()) {
		const auto frame = facade::GetPresentationSnapshotShared();
		if (frame && frame->runtime) {
			const facade::RuntimeSnapshot& snapshot = *frame->runtime;
			// Chat in matches Off turns the quick lines off with the rest.
			live = FightPlaceOf(*frame) == FightPlace::Fighter && snapshot.preferences.fightChat.QuickLinesOn();
			// The gameplay pad as the runtime reads it (SfvInput::ReadController):
			// the D-pad or the left stick as the directions, in the physical
			// word's Up, Down, Left and Right, and the buttons, Back among them.
			const sf4e::input::Device& device = snapshot.inputDevice;
			ember::game::Game().input.ReadController(device.type, device.index, directions, &buttons);
		}
	}
	const sf4e::input::QuickChatSample chord = sf4e::overlay::FightChat().SamplePad(live, captured, directions | buttons);
	mod::input::HoldFightInput(FightInputHoldOf(captured, chord));
}

} // namespace sfve::adapter
