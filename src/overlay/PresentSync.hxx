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
// The rate is read when the window or its monitor changes and again once a
// second while they stay put: a display's mode can change under a window that
// does not move. An unknown rate (0) is not settled either; it is retried the
// same way, and Present keeps the game's interval until a rate is read.
//
// In exclusive full screen no sync tears. Below 60 Hz that is accepted: the
// right speed matters more than a tear-free picture there.
//
// Skipping is on only in a process whose mode rolls back (mod::RollsBack);
// the flag comes in with InstallOverlay. A player build always runs in the
// netplay mode (ModConfig.hxx, near ChooseCrtMath), so there it applies for
// the whole process, Training and the other offline modes included.

#include <windows.h>

#include <vector>

namespace sfve::overlay {

// The interval to give the swap chain's Present: 0 when the display
// refreshes below 59 Hz, else `asked` (including an unknown rate, 0, and a
// caller that asked for 0 itself). Pure.
inline constexpr UINT SyncIntervalFor(UINT asked, int displayHz)
{
	return displayHz > 0 && displayHz < 59 ? 0u : asked;
}

// How often the display's rate is read again while the window and its
// monitor stay put: a refresh change on the same monitor is seen within this.
inline constexpr unsigned long long kDisplayReadEveryMs = 1000;

// What the display's rate means for Present: the decision the log follows.
enum class RefreshBucket {
	Unknown,   // no rate could be read (0 Hz): Present keeps the game's interval
	Below59,   // Present presents without sync; the engine's limiter paces it
	AtLeast59, // Present keeps the game's interval
};

inline constexpr RefreshBucket RefreshBucketFor(int displayHz)
{
	return displayHz <= 0 ? RefreshBucket::Unknown : displayHz < 59 ? RefreshBucket::Below59 : RefreshBucket::AtLeast59;
}

// What the field log needs from a Present's swap chain beside the display's
// rate: its SwapEffect and Windowed flag (a windowed flip-model chain may
// still be paced by DWM at the display's rate). `chain` is only an identity,
// IDXGISwapChain* kept opaque here, for logging once per swap chain.
struct SwapChainInfo {
	const void* chain = nullptr;
	UINT swapEffect = 0;
	bool windowed = false;
};

// The display facts Present decides with: the monitor holding the game's
// window, its refresh rate (read through EnumDisplaySettingsW), and the
// state of logging those. Render thread only.
class PresentSync {
public:
	using MonitorOf = HMONITOR (*)(HWND window);
	using ReadHz = int (*)(HMONITOR monitor);

	// The real display: MonitorFromWindow and the monitor's current mode.
	PresentSync();
	// A test's display: the same state machine with its own readers.
	PresentSync(MonitorOf monitorOf, ReadHz readHz);

	// `asked` is the interval the game gave Present for `window`'s swap chain.
	// `nowMs` is GetTickCount64(). Returns the interval Present should pass
	// on; logs when the display's bucket changes, and once per swap chain
	// its SwapEffect and Windowed facts next to the display's line.
	UINT Interval(HWND window, UINT asked, unsigned long long nowMs, const SwapChainInfo& chain = {});

private:
	struct LoggedChain {
		const void* chain;
		UINT swapEffect;
		bool windowed;
	};

	bool FirstSightOf(const SwapChainInfo& chain);

	MonitorOf monitorOf_;
	ReadHz readHz_;
	HWND window_ = nullptr;
	HMONITOR monitor_ = nullptr;
	unsigned long long readAtMs_ = 0;
	int hz_ = 0;
	bool haveRead_ = false;
	bool logged_ = false;
	RefreshBucket loggedBucket_ = RefreshBucket::Unknown;
	std::vector<LoggedChain> chains_;
};

} // namespace sfve::overlay
