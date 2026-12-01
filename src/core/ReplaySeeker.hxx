#pragma once

// What a replay's playback needs of the session to go back (docs/design/beta10/
// replay-seek.md): the states it takes as it plays (core/PlaybackSnapshots.hxx)
// and the moment a takeover began at (core/PlaybackTakeover.hxx), where the
// game it is in begins and ends (core/PlaybackSpan.hxx), and the restore that
// puts one back. Every state a playback keeps is kept here, and all are the
// recording's: none is taken off it (RollbackSession::OffRecording).
//
// The playback's driver (the netplay mode) calls Before for each frame it is
// about to play; the playback (ember/SfvPlayback.cxx) reads Ground for what it
// may ask this engine frame, and goes back with Restore (a seek) or Keep and
// PutBackKept (a takeover). What to seek to, and the transport around it, is
// the playback's; nothing here knows the game.
//
// A forward seek needs none of this: it is the playback played on, a few
// frames to the engine frame.

#include "core/PlaybackSnapshots.hxx"
#include "core/PlaybackSpan.hxx"
#include "core/ReplayFrames.hxx"
#include "core/RollbackSession.hxx"

namespace sfve {

// What the playback sees of the driver each engine frame.
struct SeekGround {
	int frame = 0;                 // the frames played: the next update plays this one
	reach::Span span;           // the game this frame is in (empty on a held frame)
	int ringFirst = -1;            // the earliest state held for this game, -1 for none
	bool canRestore = false;       // a state can be put back now
	size_t snapshots = 0;          // states held
};

class ReplaySeeker {
public:
	// A new playback: nothing is held.
	void Reset();
	// The frame the session is about to play is a fight frame of the
	// recording whose state is due: take it, unless the game no longer is
	// what the layout describes (RollbackSession::GameStateFailure). Every
	// frame, before its update.
	void Before(const RollbackSession& session, const ReplayFrames& frames);
	// `diagnostics`: the playback is a lagged or rollback-checked one (a test's
	// -sfve_replay_lag, -sfve_replay_check), which never seeks.
	SeekGround Ground(const RollbackSession& session, const ReplayFrames& frames, bool diagnostics);
	// Puts back the state nearest before `before`; the frame the session
	// stands at then, or -1 when none could be.
	int Restore(RollbackSession& session, int before);
	// A takeover's moment (takeover::Port::Keep): the state the session stands
	// at, kept apart from the snapshots until the next Keep or Reset; false,
	// nothing kept, where Before would take no state (off the recording, or a
	// game the layout no longer describes).
	bool Keep(const RollbackSession& session);
	int KeptFrame() const { return kept_.frame; } // -1 before any
	// Puts the kept moment back (Retry, Back to the replay); the frame the
	// session stands at then, or -1 when none could be.
	int PutBackKept(RollbackSession& session);

	size_t Taken() const { return taken_; }       // snapshots taken
	size_t Restored() const { return restored_; } // states put back

private:
	// The game `frame` is in, kept while the frame stays in it.
	const reach::Span& SpanAt(const ReplayFrames& frames, int frame);
	// Puts `state` back; the frame the session stands at then, or -1.
	int PutBack(RollbackSession& session, const PlaybackSnapshots::Snapshot* state);
	PlaybackSnapshots snapshots_;
	PlaybackSnapshots::Snapshot kept_{-1, {}};
	reach::Span span_;
	size_t taken_ = 0, restored_ = 0;
};

} // namespace sfve
