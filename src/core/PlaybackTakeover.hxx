#pragma once

// Replay takeover over a replay's playback (SF4 Ember 1.7.0's: the library's
// common/ReplayTakeover.hxx and docs/design/REPLAY_TAKEOVER.md). A player
// takes one fighter of the battle a session plays from its recording
// (RollbackSession's Config::replay) and plays on from that moment with their
// own pad, while the other fighter follows the recording or stands in as a
// training dummy that stands, blocks or blocks low. Retry puts the moment back
// and plays on taken; Back to the replay puts it back and plays the recording
// on from there. A takeover lasts its round.
//
// The library's takeover::Machine moves a takeover through its phases; the
// playback (ember/SfvPlayback.cxx) runs it, over the seeker that keeps the
// moment and puts it back (ReplaySeeker::Keep, PutBackKept), and the netplay
// mode plays the frames it asks for (RollbackSession::StepTaken). This is
// SFV's own part: what a taken frame plays. Nothing here knows the game: its
// direction bits are given.

#include "core/GameAdapter.hxx"
#include "core/ReplayFrames.hxx"

#include "common/ReplayTakeover.hxx"

#include <optional>

namespace sfve {

class PlaybackTakeover {
public:
	// What a takeover sees of the game before the frame the session plays next.
	struct Sight {
		bool fight = false;  // the frame reads the players' inputs (GameAdapter::InputsMatter)
		PackedInput pad = 0; // the player's own input, as the game read their pad on its last tick
		// Where each fighter stands along the stage, larger to the screen's
		// right; none where it cannot be read.
		std::optional<float> stageX[kPlayers];
	};

	explicit PlaybackTakeover(const sf4e::takeover::DirectionBits& directions) : directions_(directions) {}

	// A takeover begins at `frame` of `recording`: the round it follows there
	// is the recording's from that frame to its fight's end (reach::FightEnd).
	void Begin(const ReplayFrames& recording, int frame);
	// No takeover: no round is followed (it is over, or its playback is).
	void End() { round_.reset(); }
	// The frame the takeover began at; -1 while there is none.
	int From() const { return round_ ? round_->from : -1; }
	// The inputs the session's frame `frame` plays under `plan`: the player's
	// own on the side taken; on the other the recording's, of the round taken
	// only (nothing from its knockout or time on: the frames after are the
	// recording's next round), or the dummy's, held away from the player's
	// fighter by where they stand (it stands where that cannot be read).
	FrameInputs Inputs(const sf4e::takeover::Plan& plan, const ReplayFrames& recording, int frame, const Sight& sight) const;

private:
	// The recording's frames of the round taken: [from, end).
	struct Round {
		int from = 0, end = 0;
	};
	sf4e::takeover::DirectionBits directions_;
	std::optional<Round> round_;
};

} // namespace sfve
