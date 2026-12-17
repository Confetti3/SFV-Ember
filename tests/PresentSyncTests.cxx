// Present's sync interval against the display's refresh rate
// (overlay/PresentSync.hxx): below 59 Hz Present skips vsync so the engine's
// 60 fps limiter paces the game; 59 Hz and up keeps what the game asked.
// The rate is read when the window or monitor changes and once a second
// otherwise, so a change on the same monitor is seen and an unknown rate is
// retried.

#include <doctest/doctest.h>

#include "overlay/PresentSync.hxx"

namespace {

// A display the test drives: one window on one of two monitors, a reported
// rate and the number of reads.
struct FakeDisplay {
	int hz = 60;
	int reads = 0;
	int monitorLookups = 0;
	int monitorIndex = 0;
};

FakeDisplay s_display;
int s_monitorStorage[2];
int s_windowStorage[2];

HMONITOR FakeMonitorOf(HWND)
{
	++s_display.monitorLookups;
	return reinterpret_cast<HMONITOR>(&s_monitorStorage[s_display.monitorIndex]);
}

int FakeReadHz(HMONITOR monitor)
{
	++s_display.reads;
	return monitor == reinterpret_cast<HMONITOR>(&s_monitorStorage[s_display.monitorIndex]) ? s_display.hz : 0;
}

const HWND kFirstWindow = reinterpret_cast<HWND>(&s_windowStorage[0]);
const HWND kSecondWindow = reinterpret_cast<HWND>(&s_windowStorage[1]);

} // namespace

TEST_CASE("Present skips vsync below 59 Hz and keeps the game's interval from 59 up")
{
	using sfve::overlay::SyncIntervalFor;
	CHECK(SyncIntervalFor(1, 50) == 0);
	CHECK(SyncIntervalFor(1, 59) == 1); // a 59.94 Hz TV
	CHECK(SyncIntervalFor(1, 60) == 1);
	CHECK(SyncIntervalFor(1, 75) == 1);
	CHECK(SyncIntervalFor(1, 144) == 1);
	CHECK(SyncIntervalFor(1, 0) == 1);  // unknown rate
	CHECK(SyncIntervalFor(0, 50) == 0); // the game already asked for no sync
	CHECK(SyncIntervalFor(2, 60) == 2); // the game's own interval passes through
}

TEST_CASE("a refresh change on the same monitor is seen after a second, not before")
{
	s_display = FakeDisplay{};
	s_display.hz = 50;
	sfve::overlay::PresentSync sync(FakeMonitorOf, FakeReadHz);
	CHECK(sync.Interval(kFirstWindow, 1, 1000) == 0);
	CHECK(s_display.reads == 1);
	// Still within the second: the 50 Hz reading stands, though the display
	// has changed to 60.
	s_display.hz = 60;
	CHECK(sync.Interval(kFirstWindow, 1, 1999) == 0);
	CHECK(s_display.reads == 1);
	// A second after the last read it is read again and the new rate applies.
	CHECK(sync.Interval(kFirstWindow, 1, 2000) == 1);
	CHECK(s_display.reads == 2);
	// Presents after that reuse the fresh reading.
	CHECK(sync.Interval(kFirstWindow, 1, 2999) == 1);
	CHECK(s_display.reads == 2);
}

TEST_CASE("a changed window or monitor is read at once")
{
	s_display = FakeDisplay{};
	s_display.hz = 60;
	sfve::overlay::PresentSync sync(FakeMonitorOf, FakeReadHz);
	CHECK(sync.Interval(kFirstWindow, 1, 0) == 1);
	CHECK(s_display.reads == 1);
	// The window moves to the other monitor, whose rate is below 59: read
	// now, without waiting for the second.
	s_display.monitorIndex = 1;
	s_display.hz = 50;
	CHECK(sync.Interval(kFirstWindow, 1, 1) == 0);
	CHECK(s_display.reads == 2);
	// A different window is read now too.
	s_display.hz = 60;
	CHECK(sync.Interval(kSecondWindow, 1, 2) == 1);
	CHECK(s_display.reads == 3);
}

TEST_CASE("a zero refresh reading is unknown, kept as the game asked, and retried after a second")
{
	s_display = FakeDisplay{};
	s_display.hz = 0;
	sfve::overlay::PresentSync sync(FakeMonitorOf, FakeReadHz);
	CHECK(sync.Interval(kFirstWindow, 1, 0) == 1); // unknown: the game's interval
	CHECK(s_display.reads == 1);
	CHECK(sync.Interval(kFirstWindow, 1, 999) == 1);
	CHECK(s_display.reads == 1);
	// A later read can still find the display: 0 was not settled.
	s_display.hz = 50;
	CHECK(sync.Interval(kFirstWindow, 1, 1000) == 0);
	CHECK(s_display.reads == 2);
	// And a later 0 goes back to the game's interval and is retried as well.
	s_display.hz = 0;
	CHECK(sync.Interval(kFirstWindow, 1, 2000) == 1);
	CHECK(s_display.reads == 3);
}
