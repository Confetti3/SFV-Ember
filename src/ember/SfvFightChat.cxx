#include "ember/SfvFightChat.hxx"

#include "ember/EmberHost.hxx"
#include "ember/SfvTraining.hxx"
#include "ember/SfvTrainingHost.hxx"
#include "overlay/Overlay.hxx"

#include "sf4e/sf4e__FightChat.hxx"
#include "sf4e/sf4e__GameAdapter.hxx"
#include "ui/OverlayPresentation.hxx"

namespace sfve::adapter {

namespace {

namespace facade = sf4e::NetplayFacade;
using Hold = mod::input::FightInputHold;

// Where this copy is in a room's game, as a frame of the runtime's
// presentation shows it.
enum class FightPlace { None, Fighter, Watcher };

FightPlace FightPlaceOf(const facade::PresentationSnapshot& frame)
{
	if (frame.localFighter) return FightPlace::Fighter;
	// A session alone is no watched game: P1's lives on after the game for its
	// watchers (the runtime's drain), at the main menu.
	const bool watching = frame.ggpoSessionActive && frame.runtime && frame.runtime->watchedGame.Active();
	return watching ? FightPlace::Watcher : FightPlace::None;
}

} // namespace

sf4e::ui::FightChatSeat FightChatSeatOf(const facade::PresentationSnapshot& frame, bool shellShown,
	const sf4e::ui::MatchStripBox& strip)
{
	const FightPlace place = FightPlaceOf(frame);
	sf4e::ui::FightChatSeat seat;
	seat.fighting = place != FightPlace::None;
	seat.fighter = place == FightPlace::Fighter;
	seat.clear = sf4e::ui::PassiveOverlayShown(shellShown, TrainingControls().Open(), TrainingPaused());
	seat.focused = overlay::GameWindowFocused();
	seat.open = sf4e::overlay::FightChat().Box().Open();
	seat.strip = strip;
	return seat;
}

Hold FightChatPad::Update(sf4e::input::FightChatInput& chat, bool live, bool captured, std::uint32_t buttons)
{
	chat.SetQuickLinesLive(live);
	const sf4e::input::QuickChatSample sample = chord_.Update(live && !captured, buttons);
	for (int slot = 0; slot < sf4e::quickchat::Slots; ++slot) {
		if (sample.slots & (1u << slot)) chat.PostQuickLine(slot);
	}
	// The fighter stands still while Ember holds the game's input, the message
	// box's typing as its menu over a Practice match (MenuPads); the chord's
	// own (sample.native) is only ever its directions and Back, and Back is no
	// bit of SFV's fight input.
	if (captured) return Hold::All;
	return sample.native ? Hold::Directions : Hold::None;
}

void UpdateFightChatPad(bool captured)
{
	static FightChatPad pad;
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
	mod::input::HoldFightInput(pad.Update(sf4e::overlay::FightChat(), live, captured, directions | buttons));
}

} // namespace sfve::adapter
