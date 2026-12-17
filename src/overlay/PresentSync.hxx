#pragma once

// Present's wait for vertical blank against the display's refresh rate.
//
// A rollback session advances one battle frame per game frame, and a
// Present that waits for vertical blank cannot run faster than the display:
// on a 50 Hz display each game frame takes 20 ms, so that PC falls 10 frames
// a second behind the other and the session stalls or rolls back. SFV's
// engine has its own 60 fps limiter (mod/FramePacer.cxx: "The engine's
// limiter has already waited out this frame's period"), so on a display
// below 59 Hz Present passes no sync interval and the limiter paces the game
// at 60 instead. 59 Hz (59.94 Hz TVs) keeps vsync: the frame pacer absorbs
// that small difference. At 60 Hz and up, and when the rate is unknown (0),
// Present keeps the interval the game asked for.
//
// In exclusive full screen no sync tears. Below 60 Hz that is accepted: the
// right speed matters more than a tear-free picture there.
//
// Skipping is on only in a process whose mode rolls back (mod::RollsBack);
// the flag comes in with InstallOverlay. A player build always runs in the
// netplay mode (ModConfig.hxx, near ChooseCrtMath), so there it applies for
// the whole process, Training and the other offline modes included.

#include <windows.h>

namespace sfve::overlay {

// The interval to give the swap chain's Present: 0 when the display
// refreshes below 59 Hz, else `asked` (including an unknown rate, 0, and a
// caller that asked for 0 itself). Pure.
inline constexpr UINT SyncIntervalFor(UINT asked, int displayHz)
{
	return displayHz > 0 && displayHz < 59 ? 0u : asked;
}

// The refresh rate of the monitor holding the game's window, read when the
// window or its monitor changes (EnumDisplaySettingsW), not every frame.
// Render thread only. `Interval` also logs what the display means for
// Present once per change.
class PresentSync {
public:
	// `asked` is the interval the game gave Present for `window`'s swap chain;
	// returns the interval Present should pass on.
	UINT Interval(HWND window, UINT asked);

private:
	HWND window_ = nullptr;
	HMONITOR monitor_ = nullptr;
	int hz_ = 0;
	bool known_ = false;
};

} // namespace sfve::overlay
