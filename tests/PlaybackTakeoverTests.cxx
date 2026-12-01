// Replay takeover in SFV's core, on MockFighter: what a taken frame plays
// (core/PlaybackTakeover.hxx: the player's pad on the side taken; on the other
// the recording's round taken, or the dummy by where the fighters stand), and
// the session and the seeker under a takeover: the moment kept and put back
// exactly (ReplaySeeker::Keep, PutBackKept), and the frames played on given
// inputs off the recording (RollbackSession::StepTaken, OffRecording), which
// are no checkpoints and leave no snapshot, past the recording's end too,
// until a state put back brings the recording and its checks back. The
// takeover's phases are the library's takeover::Machine (ReplayTakeoverTest),
// which SFV's playback runs (SfvTakeoverTests).

#include <doctest/doctest.h>

#include "TestInputs.hxx"
#include "core/PlaybackTakeover.hxx"
#include "core/ReplaySeeker.hxx"
#include "core/RollbackSession.hxx"

#include <string>
#include <utility>
#include <vector>

namespace {

using namespace sfve;
using namespace sfve::testbed;
using Other = sf4e::takeover::Other;
using Plan = sf4e::takeover::Plan;
using StepResult = RollbackSession::StepResult;

// Direction bits of no game's: the dummy's word is made of these alone.
constexpr sf4e::takeover::DirectionBits kDirections{0x100, 0x200, 0x400};
// The recording: its battle reads no inputs in [kIgnoreFrom, kIgnoreTo), as a round's end.
constexpr int kFrames = 900, kIgnoreFrom = 500, kIgnoreTo = 560;

Plan PlanOf(int side, Other other = Other::FollowReplay)
{
	Plan plan;
	plan.side = side;
	plan.other = other;
	return plan;
}

// The player's own play on a taken frame: forward, punching now and then.
PackedInput Pad(int frame)
{
	return PackedInput{kForward} | (frame % 7 == 0 ? PackedInput{kPunch} : PackedInput{0});
}

// A playback of a MockFighter recording, driven as the netplay mode drives
// one: every frame offered to the seeker before it plays, the recording's
// frames by Step and a takeover's by StepTaken.
struct TakenPlayback {
	MockFighter game;
	RollbackSession session{game};
	ReplaySeeker seeker;
	PlaybackTakeover taken{kDirections};
	const ReplayFrames& recording;
	std::vector<std::pair<int, uint64_t>> checkpoints; // each report

	explicit TakenPlayback(const ReplayFrames& frames) : recording(frames)
	{
		game.IgnoreInputsBetween(kIgnoreFrom, kIgnoreTo);
		RollbackSession::Config c;
		c.replay = &frames;
		c.keepAllHashes = true;
		c.hashEveryFrames = 1;
		c.onCheckpoint = [this](int frame, uint64_t hash) { checkpoints.push_back({frame, hash}); };
		std::string error;
		REQUIRE_MESSAGE(session.Start(c, &error), error);
	}
	void PlayTo(int frame)
	{
		while (session.Frame() < frame) {
			seeker.Before(session, recording);
			REQUIRE(session.Step(0) == StepResult::Advanced);
		}
	}
	// A takeover begins here: the seeker keeps the moment.
	void Take()
	{
		REQUIRE(seeker.Keep(session));
		taken.Begin(recording, session.Frame());
	}
	// One taken frame, `pad` the player's under `plan`.
	void PlayTaken(const Plan& plan, PackedInput pad)
	{
		seeker.Before(session, recording);
		REQUIRE(session.StepTaken(taken.Inputs(plan, recording, session.Frame(), MockSight(game, pad))) == StepResult::Advanced);
	}
	uint64_t Live() const { return session.Layout().HashLive(HashScope::Peers); }
	uint64_t HashAt(int frame) const
	{
		uint64_t hash = 0;
		REQUIRE(session.HashAt(frame, &hash));
		return hash;
	}
};

TEST_CASE("a taken frame plays the player's pad on the side taken, and the recording's round or the dummy on the other")
{
	const ReplayFrames recording = RecordMock(kFrames, kIgnoreFrom, kIgnoreTo);
	PlaybackTakeover taken{kDirections};
	CHECK(taken.From() == -1);
	taken.Begin(recording, 300);
	CHECK(taken.From() == 300);
	PlaybackTakeover::Sight sight;
	sight.pad = kPunch;
	SUBCASE("player 1 taken")
	{
		// Followed: player 2 plays the recording's input, through the end of the round taken.
		const auto inputs = [&](int frame, Other other = Other::FollowReplay) { return taken.Inputs(PlanOf(0, other), recording, frame, sight); };
		CHECK(inputs(300).p[0] == kPunch);
		CHECK(inputs(300).p[1] == recording[300].inputs.p[1]);
		CHECK(inputs(301).p[1] == recording[301].inputs.p[1]);
		CHECK(inputs(kIgnoreFrom - 1).p[1] == recording[(size_t)kIgnoreFrom - 1].inputs.p[1]);
		// Nothing from its end on: where the recording's round was over, the
		// recording's next round (its fight frames again), and past its end.
		CHECK(inputs(kIgnoreFrom + 10).p[1] == 0);
		int next = kIgnoreTo;
		while (next < kFrames && recording[(size_t)next].inputs.p[1] == 0) next++;
		REQUIRE(next < kFrames);
		REQUIRE(recording[(size_t)next].Fight());
		CHECK(inputs(next).p[1] == 0);
		CHECK(inputs(kFrames + 40).p[1] == 0);
		// The dummy stands, or holds away from the player's fighter, low or not, by where they stand.
		sight.stageX[0] = -100.f;
		sight.stageX[1] = 200.f; // the dummy stands to the player's right
		CHECK(inputs(300, Other::Stand).p[1] == 0);
		CHECK(inputs(300, Other::Block).p[1] == kDirections.right);
		CHECK(inputs(300, Other::LowBlock).p[1] == (kDirections.right | kDirections.down));
		sight.stageX[1] = -300.f; // crossed over: to the player's left
		CHECK(inputs(300, Other::Block).p[1] == kDirections.left);
		CHECK(inputs(300, Other::LowBlock).p[1] == (kDirections.left | kDirections.down));
		// One that cannot tell where the player's fighter stands stands; the
		// player's pad is theirs whatever it does, and the followed recording needs no place.
		sight.stageX[0].reset();
		CHECK(inputs(300, Other::Block).p[1] == 0);
		CHECK(inputs(300, Other::Block).p[0] == kPunch);
		CHECK(inputs(300).p[1] == recording[300].inputs.p[1]);
	}
	SUBCASE("player 2 taken")
	{
		CHECK(taken.Inputs(PlanOf(1), recording, 300, sight).p[1] == kPunch);
		CHECK(taken.Inputs(PlanOf(1), recording, 300, sight).p[0] == recording[300].inputs.p[0]);
		sight.stageX[0] = -100.f; // the dummy stands to the player's left
		sight.stageX[1] = 200.f;
		CHECK(taken.Inputs(PlanOf(1, Other::Block), recording, 300, sight).p[0] == kDirections.left);
		CHECK(taken.Inputs(PlanOf(1, Other::Block), recording, 300, sight).p[1] == kPunch);
	}
	SUBCASE("no takeover: no round followed, nothing of the recording played")
	{
		taken.End();
		CHECK(taken.From() == -1);
		CHECK(taken.Inputs(PlanOf(0), recording, 300, sight).p[1] == 0);
		CHECK(taken.Inputs(PlanOf(0), recording, 300, sight).p[0] == kPunch);
	}
}

TEST_CASE("the moment kept is put back exactly: Retry plays the same again, Back to the replay the recording on")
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
	play.Take();
	CHECK(play.taken.From() == kTaken);
	CHECK_FALSE(play.session.OffRecording());
	const size_t snapshots = play.seeker.Taken();
	const size_t reports = play.checkpoints.size();
	// The player's own play: the battle leaves the recording, and the session plays on.
	std::vector<uint64_t> taken;
	for (int f = kTaken; f < kTaken + kPlayed; f++) {
		play.PlayTaken(PlanOf(0), Pad(f));
		taken.push_back(play.HashAt(f + 1));
	}
	CHECK(play.session.OffRecording());
	CHECK_FALSE(play.session.Failed());
	CHECK(taken.back() != recorded[kTaken + kPlayed]);
	// Off the recording no frame is a checkpoint of the match, and no snapshot
	// is taken, though checkpoints' frames and a snapshot's (240) went by.
	CHECK(play.checkpoints.size() == reports);
	CHECK(play.seeker.Taken() == snapshots);
	SUBCASE("Retry: the same moment, and the same play from it the same states")
	{
		CHECK(play.seeker.PutBackKept(play.session) == kTaken);
		CHECK_FALSE(play.session.OffRecording());
		CHECK(play.session.Frame() == kTaken);
		CHECK(play.Live() == moment);
		for (int f = kTaken; f < kTaken + kPlayed; f++) {
			play.PlayTaken(PlanOf(0), Pad(f));
			CHECK(play.HashAt(f + 1) == taken[(size_t)(f - kTaken)]);
		}
	}
	SUBCASE("Back to the replay: the same moment, and the recording's states, checkpoints and snapshots from it to its end")
	{
		CHECK(play.seeker.PutBackKept(play.session) == kTaken);
		CHECK_FALSE(play.session.OffRecording());
		CHECK(play.Live() == moment);
		play.PlayTo(kFrames);
		CHECK_FALSE(play.session.Failed());
		for (int f = kTaken + 1; f <= kFrames; f++) CHECK(play.HashAt(f) == recorded[(size_t)f]);
		CHECK(play.checkpoints.size() > reports);
		for (size_t i = reports; i < play.checkpoints.size(); i++) {
			CHECK(play.checkpoints[i].second == recorded[(size_t)play.checkpoints[i].first]);
		}
		CHECK(play.seeker.Taken() > snapshots);
	}
}

TEST_CASE("no moment is kept off the recording, nor of a game the layout no longer describes")
{
	const ReplayFrames recording = RecordMock(kFrames, kIgnoreFrom, kIgnoreTo);
	TakenPlayback play(recording);
	play.PlayTo(300);
	// Nothing kept, nothing to put back.
	CHECK(play.seeker.PutBackKept(play.session) == -1);
	CHECK(play.session.Frame() == 300);
	play.Take();
	play.PlayTaken(PlanOf(1), 0);
	// Off the recording no moment is kept: the one kept stays the one put back.
	CHECK_FALSE(play.seeker.Keep(play.session));
	CHECK(play.seeker.PutBackKept(play.session) == 300);
	play.game.FailState();
	CHECK_FALSE(play.seeker.Keep(play.session));
	play.seeker.Reset();
	CHECK(play.seeker.PutBackKept(play.session) == -1);
	// A session that plays no replay plays no taken frame.
	MockFighter idle;
	RollbackSession none(idle);
	CHECK(none.StepTaken(FrameInputs{}) == StepResult::NoSession);
	CHECK_FALSE(none.OffRecording());
}

TEST_CASE("a takeover plays on past the recording's end, and the moment put back brings the recording's checks back")
{
	const ReplayFrames recording = RecordMock(kFrames, kIgnoreFrom, kIgnoreTo);
	TakenPlayback play(recording);
	play.PlayTo(kFrames - 20);
	play.Take();
	for (int f = 0; f < 60; f++) play.PlayTaken(PlanOf(0), Pad(f));
	CHECK(play.session.Frame() == kFrames + 40);
	CHECK_FALSE(play.session.Failed());
	CHECK(play.seeker.PutBackKept(play.session) == kFrames - 20);
	play.PlayTo(kFrames);
	CHECK(play.session.Step(0) == StepResult::Failed);
	CHECK(play.session.FailureReason().find("the replay ends") != std::string::npos);
}

} // namespace
