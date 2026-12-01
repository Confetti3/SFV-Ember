#include "core/PlaybackTakeover.hxx"

#include "core/PlaybackSpan.hxx"

namespace sfve {

namespace takeover = sf4e::takeover;

void PlaybackTakeover::Begin(const ReplayFrames& recording, int frame)
{
	round_ = Round{frame, reach::FightEnd(recording, frame)};
}

FrameInputs PlaybackTakeover::Inputs(const takeover::Plan& plan, const ReplayFrames& recording, int frame, const Sight& sight) const
{
	const int side = plan.side, other = 1 - side;
	const bool recorded = round_ && frame >= round_->from && frame < round_->end;
	// What the other fighter does: the plan's, but a dummy that cannot tell
	// where the player's fighter stands stands.
	const std::optional<float>& mine = sight.stageX[side];
	const std::optional<float>& theirs = sight.stageX[other];
	const bool placed = mine && theirs;
	const takeover::Other role = placed || plan.other == takeover::Other::FollowReplay ? plan.other : takeover::Other::Stand;
	FrameInputs inputs;
	inputs.p[side] = sight.pad;
	inputs.p[other] = takeover::OtherWord(role, recorded ? recording[(size_t)frame].inputs.p[other] : 0,
		placed && *theirs > *mine, directions_);
	return inputs;
}

} // namespace sfve
