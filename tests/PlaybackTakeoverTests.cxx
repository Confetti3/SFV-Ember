// Replay takeover over a playback (core/PlaybackTakeover.hxx), on MockFighter:
// what a takeover's frames play by its plan (the player's pad on the side
// taken; on the other the recording's, or the dummy's by which way it faces),
// which steps act in which phase, a takeover that leaves the recording and
// plays past its end, Retry and Back to the replay putting the moment taken
// back exactly, and a round's end holding the takeover.

#include <doctest/doctest.h>

#include "TestInputs.hxx"
#include "core/PlaybackTakeover.hxx"
#include "core/RollbackSession.hxx"

#include <string>
#include <vector>

namespace {

using namespace sfve;
using namespace sfve::testbed;
using Acted = PlaybackTakeover::Acted;
using Phase = PlaybackTakeover::Phase;
using Step = PlaybackTakeover::Step;
using Other = sf4e::takeover::Other;
using StepResult = RollbackSession::StepResult;

// Direction bits of no game's: the dummy's word is made of these alone.
constexpr sf4e::takeover::DirectionBits kDirections{0x100, 0x200, 0x400};
// The recording: its battle reads no inputs in [kIgnoreFrom, kIgnoreTo), as a round's end.
constexpr int kFrames = 900, kIgnoreFrom = 500, kIgnoreTo = 560;

// A playback of a MockFighter recording with its takeover, driven as SFV's
// playback and the netplay mode drive one (MockSight: where the mock's
// fighters stand).
struct TakenPlayback {
	MockFighter game;
	RollbackSession session{game};
	PlaybackTakeover takeover{kDirections};
	const ReplayFrames& recording;

	explicit TakenPlayback(const ReplayFrames& frames) : recording(frames)
	{
		game.IgnoreInputsBetween(kIgnoreFrom, kIgnoreTo);
		RollbackSession::Config c;
		c.replay = &frames;
		c.keepAllHashes = true;
		c.hashEveryFrames = 1;
		std::string error;
		REQUIRE_MESSAGE(session.Start(c, &error), error);
	}
	// The recording's own frames, up to `frame`.
	void PlayTo(int frame)
	{
		while (session.Frame() < frame) REQUIRE(session.Step(0) == StepResult::Advanced);
	}
	// A takeover's engine frame: its round's end, then its frame on `pad`.
	// False when its round is over and nothing played.
	bool PlayTaken(PackedInput pad)
	{
		const PlaybackTakeover::Sight sight = MockSight(game, pad);
		takeover.EndRound(sight.fight);
		if (takeover.GetPhase() != Phase::Playing) return false;
		REQUIRE(session.StepTaken(takeover.Inputs(recording, session.Frame(), sight)) == StepResult::Advanced);
		return true;
	}
	// A step acted on with what the playback knows here: a take only in the fight.
	Acted Act(Step step) { return takeover.Act(step, session, recording, game.InputsMatter()); }
	uint64_t Live() const { return session.Layout().HashLive(HashScope::Peers); }
	uint64_t HashAt(int frame) const
	{
		uint64_t hash = 0;
		REQUIRE(session.HashAt(frame, &hash));
		return hash;
	}
};

// The player's own play on a takeover's frame: forward, punching now and then.
PackedInput Pad(int frame)
{
	return PackedInput{kForward} | (frame % 7 == 0 ? PackedInput{kPunch} : PackedInput{0});
}

TEST_CASE("a takeover's frames play the player's pad on the side taken, and the recording or the dummy on the other")
{
	const ReplayFrames recording = RecordMock(kFrames, kIgnoreFrom, kIgnoreTo);
	TakenPlayback play(recording);
	play.PlayTo(300);
	PlaybackTakeover::Sight sight;
	sight.pad = kPunch;
	SUBCASE("player 1 taken")
	{
		REQUIRE(play.Act(Step::TakePlayer1) == Acted::Took);
		CHECK(play.takeover.GetPlan().side == 0);
		CHECK(play.takeover.GetPlan().other == Other::FollowReplay);
		// Followed: player 2 plays the recording's input, through the end of the round taken.
		CHECK(play.takeover.Inputs(recording, 300, sight).p[0] == kPunch);
		CHECK(play.takeover.Inputs(recording, 300, sight).p[1] == recording[300].inputs.p[1]);
		CHECK(play.takeover.Inputs(recording, 301, sight).p[1] == recording[301].inputs.p[1]);
		CHECK(play.takeover.Inputs(recording, kIgnoreFrom - 1, sight).p[1] == recording[(size_t)kIgnoreFrom - 1].inputs.p[1]);
		// Nothing from its end on: where the recording's round was over, the recording's next
		// round (its fight frames again), and past the recording's end.
		CHECK(play.takeover.Inputs(recording, kIgnoreFrom + 10, sight).p[1] == 0);
		int next = kIgnoreTo;
		while (next < kFrames && recording[(size_t)next].inputs.p[1] == 0) next++;
		REQUIRE(next < kFrames);
		REQUIRE(recording[(size_t)next].Fight());
		CHECK(play.takeover.Inputs(recording, next, sight).p[1] == 0);
		CHECK(play.takeover.Inputs(recording, kFrames + 40, sight).p[1] == 0);
		// The dummy stands, then holds away from the player's fighter, low or not, by where they stand.
		CHECK(play.Act(Step::CycleOther) == Acted::None);
		CHECK(play.takeover.GetPlan().other == Other::Stand);
		sight.stageX[0] = -100.f;
		sight.stageX[1] = 200.f; // the dummy stands to the player's right
		CHECK(play.takeover.Inputs(recording, 300, sight).p[1] == 0);
		play.Act(Step::CycleOther);
		CHECK(play.takeover.GetPlan().other == Other::Block);
		CHECK(play.takeover.Inputs(recording, 300, sight).p[1] == kDirections.right);
		sight.stageX[1] = -300.f; // crossed over: to the player's left
		CHECK(play.takeover.Inputs(recording, 300, sight).p[1] == kDirections.left);
		play.Act(Step::CycleOther);
		CHECK(play.takeover.GetPlan().other == Other::LowBlock);
		CHECK(play.takeover.Inputs(recording, 300, sight).p[1] == (kDirections.left | kDirections.down));
		// One that cannot tell where the player's fighter stands stands; the player's pad is theirs whatever it does.
		sight.stageX[0].reset();
		CHECK(play.takeover.Inputs(recording, 300, sight).p[1] == 0);
		CHECK(play.takeover.Inputs(recording, 300, sight).p[0] == kPunch);
		// ...and the followed recording needs no place.
		play.Act(Step::CycleOther);
		CHECK(play.takeover.GetPlan().other == Other::FollowReplay);
		CHECK(play.takeover.Inputs(recording, 300, sight).p[1] == recording[300].inputs.p[1]);
	}
	SUBCASE("player 2 taken")
	{
		REQUIRE(play.Act(Step::TakePlayer2) == Acted::Took);
		CHECK(play.takeover.GetPlan().side == 1);
		CHECK(play.takeover.Inputs(recording, 300, sight).p[1] == kPunch);
		CHECK(play.takeover.Inputs(recording, 300, sight).p[0] == recording[300].inputs.p[0]);
		play.Act(Step::CycleOther);
		play.Act(Step::CycleOther);
		REQUIRE(play.takeover.GetPlan().other == Other::Block);
		sight.stageX[0] = -100.f; // the dummy stands to the player's left
		sight.stageX[1] = 200.f;
		CHECK(play.takeover.Inputs(recording, 300, sight).p[0] == kDirections.left);
		CHECK(play.takeover.Inputs(recording, 300, sight).p[1] == kPunch);
	}
}

TEST_CASE("a take begins only in the fight with a state to put back, and each step acts only in its phase")
{
	const ReplayFrames recording = RecordMock(kFrames, kIgnoreFrom, kIgnoreTo);
	TakenPlayback play(recording);
	// The recording's round is over here: no take.
	play.PlayTo(kIgnoreFrom + 5);
	REQUIRE_FALSE(play.game.InputsMatter());
	CHECK(play.Act(Step::TakePlayer1) == Acted::Refused);
	CHECK(play.takeover.GetPhase() == Phase::Off);
	CHECK(play.takeover.KeptFrame() == -1);
	// Nor where no state can be put back (a held frame, a test's lagged or checked playback).
	play.PlayTo(600);
	CHECK(play.takeover.Act(Step::TakePlayer1, play.session, recording, false) == Acted::Refused);
	// Nothing to retry or go back to before a take; the other fighter's choice is any phase's.
	CHECK(play.Act(Step::Retry) == Acted::None);
	CHECK(play.Act(Step::BackToReplay) == Acted::None);
	CHECK(play.Act(Step::CycleOther) == Acted::None);
	CHECK(play.takeover.GetPlan().other == Other::Stand);
	CHECK(play.session.Frame() == 600);
	// Taken: a second take takes nothing, and a round goes on while its battle reads inputs.
	CHECK(play.Act(Step::TakePlayer2) == Acted::Took);
	CHECK(play.takeover.KeptFrame() == 600);
	CHECK(play.Act(Step::TakePlayer1) == Acted::None);
	CHECK(play.takeover.GetPlan().side == 1);
	CHECK_FALSE(play.takeover.EndRound(true));
	CHECK(play.takeover.GetPhase() == Phase::Playing);
	// Reset: nothing taken or kept, and the other fighter follows the replay again.
	play.takeover.Reset();
	CHECK(play.takeover.GetPhase() == Phase::Off);
	CHECK(play.takeover.KeptFrame() == -1);
	CHECK(play.takeover.GetPlan().other == Other::FollowReplay);
	CHECK_FALSE(play.takeover.EndRound(false));
	// A game the layout no longer describes is not kept.
	play.game.FailState();
	CHECK(play.Act(Step::TakePlayer1) == Acted::Refused);
	CHECK(play.takeover.KeptFrame() == -1);
	// A session that plays no replay plays no taken frame.
	MockFighter idle;
	RollbackSession none(idle);
	CHECK(none.StepTaken(FrameInputs{}) == StepResult::NoSession);
}

TEST_CASE("Retry puts the moment taken back exactly; Back to the replay plays the recording on from it")
{
	const ReplayFrames recording = RecordMock(kFrames, kIgnoreFrom, kIgnoreTo);
	// The recording played straight: every frame's hash.
	std::vector<uint64_t> recorded;
	{
		TakenPlayback straight(recording);
		straight.PlayTo(kFrames);
		for (int f = 0; f <= kFrames; f++) recorded.push_back(straight.HashAt(f));
	}
	constexpr int kTaken = 200, kPlayed = 150;
	TakenPlayback play(recording);
	play.PlayTo(kTaken);
	const uint64_t moment = play.Live();
	CHECK(moment == recorded[kTaken]);
	REQUIRE(play.Act(Step::TakePlayer1) == Acted::Took);
	// The player's own play: the battle leaves the recording, and the session plays on.
	std::vector<uint64_t> taken;
	for (int f = kTaken; f < kTaken + kPlayed; f++) {
		REQUIRE(play.PlayTaken(Pad(f)));
		taken.push_back(play.HashAt(f + 1));
	}
	CHECK(play.session.Frame() == kTaken + kPlayed);
	CHECK_FALSE(play.session.Failed());
	CHECK(taken.back() != recorded[kTaken + kPlayed]);
	SUBCASE("Retry: the same moment, and the same play from it the same states")
	{
		CHECK(play.Act(Step::Retry) == Acted::PutBack);
		CHECK(play.takeover.GetPhase() == Phase::Playing);
		CHECK(play.session.Frame() == kTaken);
		CHECK(play.Live() == moment);
		for (int f = kTaken; f < kTaken + kPlayed; f++) {
			REQUIRE(play.PlayTaken(Pad(f)));
			CHECK(play.HashAt(f + 1) == taken[(size_t)(f - kTaken)]);
		}
	}
	SUBCASE("Back to the replay: the same moment, and the recording's states from it to its end")
	{
		CHECK(play.Act(Step::BackToReplay) == Acted::PutBack);
		CHECK(play.takeover.GetPhase() == Phase::Off);
		CHECK(play.session.Frame() == kTaken);
		CHECK(play.Live() == moment);
		play.PlayTo(kFrames);
		CHECK_FALSE(play.session.Failed());
		for (int f = kTaken + 1; f <= kFrames; f++) CHECK(play.HashAt(f) == recorded[(size_t)f]);
	}
}

TEST_CASE("a takeover's round ends where its battle reads no inputs, and holds there until Retry or Back")
{
	const ReplayFrames recording = RecordMock(kFrames, kIgnoreFrom, kIgnoreTo);
	TakenPlayback play(recording);
	play.PlayTo(kIgnoreFrom - 30);
	const uint64_t moment = play.Live();
	REQUIRE(play.Act(Step::TakePlayer2) == Acted::Took);
	int played = 0;
	while (play.PlayTaken(Pad(play.session.Frame()))) played++;
	// The battle reads no inputs from kIgnoreFrom: the round is over there, and the battle holds.
	CHECK(played == 30);
	CHECK(play.takeover.GetPhase() == Phase::RoundOver);
	CHECK(play.session.Frame() == kIgnoreFrom);
	CHECK_FALSE(play.PlayTaken(Pad(0)));
	CHECK_FALSE(play.takeover.EndRound(false));
	CHECK(play.session.Frame() == kIgnoreFrom);
	SUBCASE("Retry plays the round again from the moment taken")
	{
		CHECK(play.Act(Step::Retry) == Acted::PutBack);
		CHECK(play.takeover.GetPhase() == Phase::Playing);
		CHECK(play.session.Frame() == kIgnoreFrom - 30);
		CHECK(play.Live() == moment);
		CHECK(play.PlayTaken(Pad(0)));
	}
	SUBCASE("Back to the replay plays the recording on from it")
	{
		CHECK(play.Act(Step::BackToReplay) == Acted::PutBack);
		CHECK(play.takeover.GetPhase() == Phase::Off);
		play.PlayTo(kFrames);
		CHECK_FALSE(play.session.Failed());
	}
}

TEST_CASE("a takeover plays on past the recording's end, and Back to the replay checks the recording again")
{
	const ReplayFrames recording = RecordMock(kFrames, kIgnoreFrom, kIgnoreTo);
	TakenPlayback play(recording);
	play.PlayTo(kFrames - 20);
	REQUIRE(play.Act(Step::TakePlayer1) == Acted::Took);
	for (int f = 0; f < 60; f++) REQUIRE(play.PlayTaken(Pad(f)));
	CHECK(play.session.Frame() == kFrames + 40);
	CHECK_FALSE(play.session.Failed());
	// Back: the recording's frames from the moment taken, and its end is the end again.
	CHECK(play.Act(Step::BackToReplay) == Acted::PutBack);
	play.PlayTo(kFrames);
	CHECK(play.session.Step(0) == StepResult::Failed);
	CHECK(play.session.FailureReason().find("the replay ends") != std::string::npos);
}

} // namespace
