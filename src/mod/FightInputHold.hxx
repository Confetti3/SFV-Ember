#pragma once

// What Ember keeps of this copy's input to a room's fight, between Ember's
// shell, which decides it once a game frame before the battle's frame
// (ember/SfvFightChat), and the netplay mode, which clears it from the local
// player's input before the session shares it (NetplayMode::LocalInput).
//
// Fight chat is why (EMBER_LIBRARY.md section 68): while Ember holds the
// game's input (its menu, the Training lab's controls, or the message box a
// player types in over the fight) the fighter stands still, and while the
// pad's Back is held in a quick line chord the directions choose the line,
// not the fighter's moves. SFV's pad filter can only hide a whole pad from the
// game, and the keyboard plays through the game's pad 0 too, so the fight's
// input word is where both are kept. The netplay mode knows nothing of fight
// chat, only this.

#include "mod/GameInput.hxx"

#include <atomic>

namespace sfve::mod::input {

enum class FightInputHold {
	None,       // the fight has all of the player's input
	Directions, // the quick line chord's: Back is held, and the directions choose a line
	All,        // Ember holds the game's input: nothing reaches the fighter
};

// `local` without what `hold` keeps. All takes the scenes' skip request too:
// a press made while typing skips nothing.
constexpr PackedInput Withhold(PackedInput local, FightInputHold hold)
{
	switch (hold) {
	case FightInputHold::None: return local;
	case FightInputHold::Directions: return local & ~(kUp | kDown | kLeft | kRight);
	case FightInputHold::All: return 0;
	}
	return local;
}

inline std::atomic<FightInputHold> g_fightInputHold{FightInputHold::None};

// Game thread: Ember's shell sets the hold once a game frame, before the
// battle's frame, and the netplay mode reads it in that frame.
inline void HoldFightInput(FightInputHold hold)
{
	g_fightInputHold.store(hold, std::memory_order_relaxed);
}

inline FightInputHold FightInputHeld()
{
	return g_fightInputHold.load(std::memory_order_relaxed);
}

} // namespace sfve::mod::input
