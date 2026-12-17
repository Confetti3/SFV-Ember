// Present's sync interval against the display's refresh rate
// (overlay/PresentSync.hxx): below 59 Hz Present skips vsync so the engine's
// 60 fps limiter paces the game; 59 Hz and up keeps what the game asked.

#include <doctest/doctest.h>

#include "overlay/PresentSync.hxx"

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
