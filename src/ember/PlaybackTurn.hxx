#pragma once

// What a replay's playback asks of one engine frame of its battle
// (PlaybackTurnFor, ember/SfvReplays.hxx), and how the session plays a turn's
// one frame (StepFor), for the netplay mode and the tests alike. A header of
// its own, so the netplay mode's header names a turn without the Replays
// screen's.

#include "core/RollbackSession.hxx"

#include <variant>

namespace sfve::adapter {

namespace turn {
// Nothing: paused but for a step, a slower speed's held call, a takeover's
// round over, or its moment just put back.
struct Hold {};
// One frame of the recording, by the transport (for a watcher of a room's
// game, the next frame of P1's stream).
struct Recording {};
// One frame of a takeover, on these inputs in place of the recording's.
struct Taken {
	FrameInputs inputs;
};
// The one frame a turn plays.
using Frame = std::variant<Recording, Taken>;
// A seek on its way: play on to `goal`, at most
// sf4e::replaytransport::kMostSeekFrames updates this engine frame.
struct Seek {
	int goal = 0;
};
} // namespace turn
using PlaybackTurn = std::variant<turn::Hold, turn::Frame, turn::Seek>;

// Plays `frame` on `session`: the next frame as the session has it
// (RollbackSession::Step), or a takeover's on its inputs (StepTaken).
inline RollbackSession::StepResult StepFor(RollbackSession& session, const turn::Frame& frame)
{
	if (const auto* taken = std::get_if<turn::Taken>(&frame)) return session.StepTaken(taken->inputs);
	return session.Step(0);
}

} // namespace sfve::adapter
