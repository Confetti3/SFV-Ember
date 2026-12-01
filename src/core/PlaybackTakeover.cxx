#include "core/PlaybackTakeover.hxx"

#include "core/PlaybackSpan.hxx"
#include "core/RollbackSession.hxx"

namespace sfve {

namespace takeover = sf4e::takeover;

PlaybackTakeover::Acted PlaybackTakeover::Act(Step step, RollbackSession& session, const ReplayFrames& recording, bool canTake)
{
	if (!takeover::Applies(step, phase_)) return Acted::None;
	switch (step) {
	case Step::TakePlayer1:
	case Step::TakePlayer2:
		if (!canTake || session.GameStateFailure()) return Acted::Refused;
		kept_.bytes.resize(session.Layout().TotalSize());
		session.Layout().SaveTo(kept_.bytes.data());
		kept_.frame = session.Frame();
		roundEnd_ = reach::FightEnd(recording, kept_.frame);
		plan_.side = step == Step::TakePlayer1 ? 0 : 1;
		phase_ = Phase::Playing;
		return Acted::Took;
	case Step::Retry:
	case Step::BackToReplay:
		if (!session.RestoreReplay(kept_.bytes.data(), kept_.frame)) return Acted::Refused;
		phase_ = step == Step::Retry ? Phase::Playing : Phase::Off;
		return Acted::PutBack;
	case Step::CycleOther:
		plan_.other = takeover::NextOther(plan_.other);
		return Acted::None;
	}
	return Acted::None;
}

bool PlaybackTakeover::EndRound(bool fight)
{
	if (phase_ != Phase::Playing || fight) return false;
	phase_ = Phase::RoundOver;
	return true;
}

FrameInputs PlaybackTakeover::Inputs(const ReplayFrames& recording, int frame, const Sight& sight) const
{
	const int side = plan_.side, other = 1 - side;
	// The recording's round taken, its frames from the moment on.
	const bool recorded = frame >= kept_.frame && frame < roundEnd_;
	// What the other fighter does: the plan's, but a dummy that cannot tell
	// where the player's fighter stands stands.
	const std::optional<float>& mine = sight.stageX[side];
	const std::optional<float>& theirs = sight.stageX[other];
	const bool placed = mine && theirs;
	const takeover::Other role = placed || plan_.other == takeover::Other::FollowReplay ? plan_.other : takeover::Other::Stand;
	FrameInputs inputs;
	inputs.p[side] = sight.pad;
	inputs.p[other] = takeover::OtherWord(role, recorded ? recording[(size_t)frame].inputs.p[other] : 0,
		placed && *theirs > *mine, directions_);
	return inputs;
}

void PlaybackTakeover::Reset()
{
	phase_ = Phase::Off;
	plan_ = Plan{};
	kept_ = {-1, {}};
	roundEnd_ = -1;
}

} // namespace sfve
