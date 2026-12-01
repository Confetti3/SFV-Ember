#pragma once

// Inputs that bring the mock fighters together and make them trade hits, so
// every code path (movement, jumps, hits, hitstun, RNG) runs in a few hundred
// frames. A function of (player, frame, seed) only, so both peers of a
// loopback session can produce the other's inputs for comparison. And a
// replay's frames played on them (RecordMock), and what a takeover of its
// playback sees (MockSight), for the playback's tests.

#include "core/PlaybackTakeover.hxx"
#include "core/ReplayFrames.hxx"
#include "testbed/MockFighter.hxx"

namespace sfve::testbed {

inline PackedInput ScriptedInput(int player, int frame, uint32_t seed)
{
	uint32_t h = seed ^ (uint32_t)(frame * 2654435761u) ^ (uint32_t)(player * 40503u);
	h ^= h >> 13;
	h *= 0x5bd1e995u;
	h ^= h >> 15;
	PackedInput in = 0;
	const bool approach = (h % 10) < 7;
	if (approach) in |= kForward;
	else if ((h % 10) == 7) in |= kBack;
	if ((h >> 4) % 17 == 0) in |= kUp;
	if ((h >> 9) % 4 == 0) in |= kPunch;
	return in;
}

inline FrameInputs ScriptedFrame(int frame, uint32_t seed)
{
	FrameInputs f;
	for (int p = 0; p < kPlayers; p++) f.p[p] = ScriptedInput(p, frame, seed);
	return f;
}

// A replay's frames made by playing a MockFighter on the scripted inputs
// (seed 3), frames [ignoreFrom, ignoreTo) reading none: what each frame gave
// the game, and whether it read the inputs, as a session records them.
inline ReplayFrames RecordMock(int frames, int ignoreFrom, int ignoreTo)
{
	MockFighter game;
	game.IgnoreInputsBetween(ignoreFrom, ignoreTo);
	ReplayFrames out;
	for (int f = 0; f < frames; f++) {
		RecordedFrame frame;
		frame.flags = game.InputsMatter() ? RecordedFrame::kFight : 0;
		frame.inputs = GivenInputs(game, ScriptedFrame(f, 3), f);
		game.Advance(frame.inputs, false);
		out.push_back(frame);
	}
	return out;
}

// What a replay takeover sees of a MockFighter before its next frame
// (core/PlaybackTakeover.hxx), `pad` the player's.
inline PlaybackTakeover::Sight MockSight(const MockFighter& game, PackedInput pad)
{
	PlaybackTakeover::Sight sight;
	sight.fight = game.InputsMatter();
	sight.pad = pad;
	for (int side = 0; side < kPlayers; side++) sight.stageX[side] = (float)game.X(side);
	return sight;
}

} // namespace sfve::testbed
