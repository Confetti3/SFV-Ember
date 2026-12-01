#pragma once

// Replay takeover over a replay's playback (SF4 Ember 1.7.0's: the library's
// common/ReplayTakeover.hxx and docs/design/REPLAY_TAKEOVER.md). A player
// takes one fighter of the battle a session plays from its recording
// (RollbackSession's Config::replay) and plays on from that moment with their
// own pad, while the other fighter follows the recording or stands in as a
// training dummy that stands, blocks or blocks low. The moment is kept: Retry
// puts it back and plays on taken; Back to the replay puts it back and plays
// the recording on from there. A takeover lasts its round: once the battle
// stops reading inputs (a knockout, the time) it holds there until Retry or
// Back.
//
// This is the takeover's state machine, its kept moment and the inputs its
// frames play. Nothing here knows the game: its direction bits are given. The
// playback (ember/SfvPlayback.cxx) acts on the steps of the commands it takes
// (ReplayTransport.hxx: StepOf) and asks for each frame's inputs, which the
// netplay mode plays (RollbackSession::StepTaken). The kept moment is one
// StateLayout::SaveTo of its own, apart from the seeks' snapshots
// (ReplaySeeker), which stay the recording's: a takeover's frames are offered
// to none of them. It is put back as a seek's state is
// (RollbackSession::RestoreReplay).
//
// Game thread only.

#include "core/GameAdapter.hxx"
#include "core/PlaybackSnapshots.hxx"
#include "core/ReplayFrames.hxx"

#include "common/ReplayTakeover.hxx"

#include <stdint.h>

#include <optional>

namespace sfve {

class RollbackSession;

class PlaybackTakeover {
public:
	using Phase = sf4e::takeover::Phase;
	using Plan = sf4e::takeover::Plan;
	using Step = sf4e::takeover::Step;

	// What a takeover sees of the game before the frame the session plays next.
	struct Sight {
		bool fight = false;  // the frame reads the players' inputs (GameAdapter::InputsMatter)
		PackedInput pad = 0; // the player's own input, as the game read their pad on its last tick
		// Where each fighter stands along the stage, larger to the screen's
		// right; none where it cannot be read.
		std::optional<float> stageX[kPlayers];
	};

	explicit PlaybackTakeover(const sf4e::takeover::DirectionBits& directions) : directions_(directions) {}

	Phase GetPhase() const { return phase_; }
	// A player has a fighter: a takeover plays, or holds its round's end. The
	// recording's inputs play only while none does.
	bool Taken() const { return phase_ != Phase::Off; }
	const Plan& GetPlan() const { return plan_; }
	// The frame the kept moment is of: the session's frame when the takeover
	// began; -1 before any.
	int KeptFrame() const { return kept_.frame; }

	// What a step did (Act).
	enum class Acted : uint8_t {
		None,    // it no longer applies (takeover::Applies), or it changed the other fighter only
		Took,    // a takeover began: the moment the session stands at is kept
		PutBack, // the kept moment is back (Retry, Back to the replay): the session stands at KeptFrame()
		Refused, // a take where none may begin, or a put back the session refused (it may have failed)
	};
	// A step acts now on the session's playback of `recording`. A take begins
	// only where `canTake`: the frame the session plays next reads the players'
	// inputs and a state can be put back there (SeekGround::canRestore: a plain
	// replay, not held); and only while the game still is what the layout
	// describes (GameAdapter::StateFailure), as a seek's snapshot is taken.
	Acted Act(Step step, RollbackSession& session, const ReplayFrames& recording, bool canTake);
	// Before each engine frame of the playback, whether the frame the session
	// plays next reads the players' inputs: a takeover whose battle no longer
	// does (a knockout, the time) has had its round, and holds there
	// (RoundOver) until Retry or Back to the replay. True when it ends now.
	bool EndRound(bool fight);
	// The inputs the session's frame `frame` plays while a takeover plays: the
	// player's own on the side taken; on the other the recording's, of the
	// round taken only (nothing from its knockout or time on: the frames after
	// are the recording's next round), or the dummy's, held away from the
	// player's fighter by where they stand (it stands where that cannot be read).
	FrameInputs Inputs(const ReplayFrames& recording, int frame, const Sight& sight) const;
	// A playback starts or ends: no takeover, the other fighter follows the
	// replay, and nothing is kept.
	void Reset();

private:
	sf4e::takeover::DirectionBits directions_;
	Phase phase_ = Phase::Off;
	Plan plan_;
	PlaybackSnapshots::Snapshot kept_{-1, {}};
	// The end of the recording's round the kept moment is in (reach::FightEnd).
	int roundEnd_ = -1;
};

} // namespace sfve
