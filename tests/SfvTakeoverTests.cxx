// Replay takeover in SFV Ember's playback (ember/SfvPlayback.cxx), over a
// MockFighter replay driven as the netplay mode drives one: a take is refused
// outside the fight and starts at 1x in it, paused or not; while a fighter is
// taken the transport's and the seeks' commands drop unseen, F6 retries and F7
// goes back to the replay; F8 changes what the other fighter does, the dummy
// holding SFV's own directions away from the player's fighter; a round's end
// holds the battle; checkpoints
// are compared only while the recording plays; the strip shows no seeks while a
// fighter is taken; and leaving the playback ends the takeover.

#include <doctest/doctest.h>

#include "TestInputs.hxx"
#include "core/ReplayFile.hxx"
#include "core/ReplaySeeker.hxx"
#include "core/RollbackSession.hxx"
#include "ember/SfvPlayback.hxx"
#include "ember/SfvReplays.hxx"
#include "mod/GameInput.hxx"

#include <nlohmann/json.hpp>

#include <memory>
#include <string>
#include <variant>

namespace {

using namespace sfve;
using namespace sfve::testbed;
namespace rt = sf4e::replaytransport;
using Phase = sf4e::takeover::Phase;
using Other = sf4e::takeover::Other;
using StepResult = RollbackSession::StepResult;
namespace turn = adapter::turn;

// A turn's inputs when it is a takeover's frame (turn::Taken), else null.
const FrameInputs* TakenInputs(const adapter::PlaybackTurn& next)
{
	const auto* frame = std::get_if<turn::Frame>(&next);
	const auto* taken = frame ? std::get_if<turn::Taken>(frame) : nullptr;
	return taken ? &taken->inputs : nullptr;
}

// The turn plays a frame of the recording, by the transport.
bool PlaysRecording(const adapter::PlaybackTurn& next)
{
	const auto* frame = std::get_if<turn::Frame>(&next);
	return frame && std::holds_alternative<turn::Recording>(*frame);
}

// The recording: its battle reads no inputs in [kIgnoreFrom, kIgnoreTo), as a round's end.
constexpr int kFrames = 900, kIgnoreFrom = 500, kIgnoreTo = 560;

// A MockFighter replay with its checkpoints, as a session's recorder keeps them.
std::shared_ptr<replay::Replay> MockReplay()
{
	auto r = std::make_shared<replay::Replay>();
	r->frames = RecordMock(kFrames, kIgnoreFrom, kIgnoreTo);
	MockFighter game;
	game.IgnoreInputsBetween(kIgnoreFrom, kIgnoreTo);
	RollbackSession session(game);
	RollbackSession::Config c;
	c.replay = &r->frames;
	c.onCheckpoint = [&r](int frame, uint64_t hash) { r->checkpoints.push_back({frame, hash}); };
	std::string error;
	REQUIRE_MESSAGE(session.Start(c, &error), error);
	while (session.Frame() < kFrames) REQUIRE(session.Step(0) == StepResult::Advanced);
	return r;
}

// SFV's playback of the replay, each engine frame as NetplayMode::PlayReplay plays it.
struct Playback {
	std::shared_ptr<replay::Replay> replay = MockReplay();
	MockFighter game;
	RollbackSession session{game};
	ReplaySeeker seeker;
	bool diagnostics = false; // a test's lagged or checked playback

	Playback()
	{
		adapter::playback::Arm(replay, "takeover-test.sfvreplay");
		REQUIRE(adapter::TakeArmedReplay() == replay);
		game.IgnoreInputsBetween(kIgnoreFrom, kIgnoreTo);
		RollbackSession::Config c;
		c.replay = &replay->frames;
		c.onCheckpoint = [](int frame, uint64_t hash) { adapter::NotePlaybackCheckpoint(frame, hash); };
		std::string error;
		REQUIRE_MESSAGE(session.Start(c, &error), error);
	}
	~Playback()
	{
		adapter::EndPlayback("stopped by the test");
		adapter::playback::Collect();
	}
	void Send(rt::Command command) { adapter::SubmitPlaybackCommand(command, rt::Device::Keyboard, adapter::PlaybackSession()); }
	// One engine frame, `pad` the player's: the playback's turn, then what it asks for.
	adapter::PlaybackTurn Turn(PackedInput pad = 0)
	{
		const adapter::PlaybackTurn next = adapter::PlaybackTurnFor(session, seeker, diagnostics, MockSight(game, pad));
		if (const auto* frame = std::get_if<turn::Frame>(&next)) Frame(*frame);
		if (const auto* seek = std::get_if<turn::Seek>(&next)) {
			for (unsigned played = 0; session.Frame() < seek->goal && played < rt::kMostSeekFrames; played++) Frame(turn::Recording{});
		}
		return next;
	}
	// One frame, stepped as the netplay mode steps it (adapter::StepFor).
	void Frame(const turn::Frame& frame)
	{
		seeker.Before(session, replay->frames);
		const bool fight = game.InputsMatter();
		REQUIRE(adapter::StepFor(session, frame) == StepResult::Advanced);
		adapter::NotePlaybackFrame(session.Frame() - 1, fight, !session.OffRecording(), 0);
	}
	// The recording plays on to `frame`.
	void PlayTo(int frame)
	{
		for (int turns = 0; session.Frame() < frame && turns < 4 * kFrames; turns++) Turn();
		REQUIRE(session.Frame() == frame);
	}
	// What the other fighter does lasts the process, as SF4's (the takeover's
	// machine outlives a playback): F8 until it follows the replay again.
	void FollowTheReplay()
	{
		Turn();
		for (int i = 0; i < sf4e::takeover::OtherCount && View().plan.other != Other::FollowReplay; i++) {
			Send(rt::Command::TakeoverOther);
			Turn();
		}
		REQUIRE(View().plan.other == Other::FollowReplay);
	}
	const rt::View& View() const { return adapter::playback::View(); }
	nlohmann::json Status() const
	{
		nlohmann::json status;
		adapter::playback::StatusFields(status);
		return status;
	}
};

TEST_CASE("a take is refused outside the fight, and in it takes that fighter at 1x, paused or not")
{
	Playback play;
	play.FollowTheReplay();
	play.PlayTo(kIgnoreFrom + 10);
	REQUIRE_FALSE(play.game.InputsMatter());
	play.Send(rt::Command::TakeoverPrimary);
	play.Turn();
	CHECK(play.View().refused == 1);
	CHECK(play.View().takeover == Phase::Off);
	CHECK_FALSE(adapter::PlaybackTakenOver());
	SUBCASE("nor in a test's lagged or checked playback")
	{
		play.PlayTo(600);
		play.diagnostics = true;
		play.Send(rt::Command::TakeoverPrimary);
		play.Turn();
		CHECK(play.View().refused == 2);
		CHECK(play.View().takeover == Phase::Off);
	}
	SUBCASE("in the fight, paused")
	{
		play.PlayTo(600);
		play.Send(rt::Command::TogglePause);
		play.Turn();
		REQUIRE(play.View().paused);
		const int frame = play.session.Frame();
		play.Send(rt::Command::TakeoverSecondary);
		const adapter::PlaybackTurn taking = play.Turn(kPunch);
		CHECK(play.View().takeover == Phase::Playing);
		CHECK(play.View().plan.side == 1);
		CHECK_FALSE(play.View().paused);
		CHECK_FALSE(play.View().FileInputs());
		CHECK(adapter::PlaybackTakenOver());
		CHECK(play.Status()["takeover"]["frame"] == frame);
		// The frame plays at once: the player's pad on player 2's side, the recording on player 1's.
		const FrameInputs* inputs = TakenInputs(taking);
		REQUIRE(inputs);
		CHECK(inputs->p[1] == kPunch);
		CHECK(inputs->p[0] == play.replay->frames[(size_t)frame].inputs.p[0]);
		CHECK(play.session.Frame() == frame + 1);
	}
}

TEST_CASE("while a fighter is taken the transport and the seeks drop; F6 retries and F7 goes back to the replay")
{
	Playback play;
	play.PlayTo(300);
	play.Send(rt::Command::TakeoverPrimary);
	for (int i = 0; i < 40; i++) REQUIRE(TakenInputs(play.Turn(kForward)));
	const uint32_t taken = play.View().taken;
	const int frame = play.session.Frame();
	REQUIRE(frame == 340);
	// The transport's, the seeks' and the pipe's seeks by number drop, unseen.
	for (const rt::Command command : {rt::Command::TogglePause, rt::Command::Step, rt::Command::Slower, rt::Command::StepBack,
		     rt::Command::JumpBack, rt::Command::Restart, rt::Command::Loop})
		play.Send(command);
	adapter::SubmitPlaybackSeek({false, 100}, adapter::PlaybackSession());
	const adapter::PlaybackTurn dropped = play.Turn(kForward);
	CHECK(play.View().taken == taken);
	CHECK(play.View().refused == 0);
	CHECK_FALSE(play.View().paused);
	CHECK(play.View().divisor == 1);
	CHECK(play.View().seek.loop == rt::LoopPhase::Off);
	CHECK_FALSE(play.View().seek.seeking);
	CHECK(TakenInputs(dropped));
	CHECK(play.session.Frame() == frame + 1);
	SUBCASE("F6 retries: the moment taken is back, and the takeover plays on from it")
	{
		play.Send(rt::Command::TakeoverPrimary);
		CHECK(std::holds_alternative<turn::Hold>(play.Turn(kForward)));
		CHECK(play.session.Frame() == 300);
		CHECK(play.View().takeover == Phase::Playing);
		CHECK(play.View().taken == taken + 1);
		CHECK(TakenInputs(play.Turn(kForward)));
		CHECK(play.session.Frame() == 301);
	}
	SUBCASE("F7 goes back to the replay: it plays on from the moment taken as recorded, to its end")
	{
		play.Send(rt::Command::TakeoverSecondary);
		CHECK(std::holds_alternative<turn::Hold>(play.Turn()));
		CHECK(play.session.Frame() == 300);
		CHECK(play.View().takeover == Phase::Off);
		CHECK_FALSE(adapter::PlaybackTakenOver());
		CHECK(PlaysRecording(play.Turn()));
		play.PlayTo(kFrames);
		CHECK_FALSE(play.session.Failed());
		const nlohmann::json status = play.Status();
		CHECK(status["differing"] == 0);
		CHECK(status["furthest"] == kFrames);
		CHECK(status["compared"] == play.replay->checkpoints.size());
	}
}

TEST_CASE("F8 changes what the other fighter does in any phase, and the dummy holds SFV's directions")
{
	Playback play;
	play.FollowTheReplay();
	play.PlayTo(300);
	play.Send(rt::Command::TakeoverOther);
	play.Turn();
	CHECK(play.View().plan.other == Other::Stand);
	CHECK(play.View().takeover == Phase::Off);
	play.Send(rt::Command::TakeoverPrimary);
	const adapter::PlaybackTurn standing = play.Turn();
	REQUIRE(TakenInputs(standing));
	CHECK(TakenInputs(standing)->p[1] == 0);
	// Player 2 holds away from player 1, in SFV's screen directions (mod/GameInput.hxx).
	const auto away = [&] { return play.game.X(1) > play.game.X(0) ? mod::input::kRight : mod::input::kLeft; };
	play.Send(rt::Command::TakeoverOther);
	const PackedInput blockAway = away();
	const adapter::PlaybackTurn blocking = play.Turn();
	CHECK(play.View().plan.other == Other::Block);
	REQUIRE(TakenInputs(blocking));
	CHECK(TakenInputs(blocking)->p[1] == blockAway);
	play.Send(rt::Command::TakeoverOther);
	const PackedInput lowAway = away();
	const adapter::PlaybackTurn low = play.Turn();
	CHECK(play.View().plan.other == Other::LowBlock);
	REQUIRE(TakenInputs(low));
	CHECK(TakenInputs(low)->p[1] == (lowAway | mod::input::kDown));
	CHECK(play.Status()["takeover"]["other"] == (int)Other::LowBlock);
}

TEST_CASE("the strip shows no seeks while a fighter is taken, and the loop is back with the replay")
{
	Playback play;
	play.PlayTo(300);
	play.Send(rt::Command::Loop); // A here
	play.Turn();
	play.PlayTo(340);
	play.Send(rt::Command::Loop); // B here: the loop goes back to A at once
	for (int i = 0; i < 4 && (i == 0 || play.View().seek.seeking); i++) play.Turn();
	REQUIRE_FALSE(play.View().seek.seeking);
	REQUIRE(play.View().seek.loop == rt::LoopPhase::Looping);
	const int taken = play.session.Frame();
	REQUIRE(taken < 340);
	play.Send(rt::Command::TakeoverPrimary);
	play.Turn(kForward);
	// The seeks stand down while a fighter is taken (the library's strip reads
	// the takeover's phase), and the loop's marks wait for the replay.
	CHECK(play.View().offer.seek);
	CHECK(play.View().takeover != sf4e::takeover::Phase::Off);
	CHECK(play.View().seek.loop == rt::LoopPhase::Looping);
	// The takeover plays on past the loop's B: nothing goes back to A.
	for (int i = 0; i < 60; i++) REQUIRE(TakenInputs(play.Turn(kForward)));
	CHECK(play.session.Frame() == taken + 61);
	play.Send(rt::Command::TakeoverSecondary);
	play.Turn();
	CHECK(play.session.Frame() == taken);
	CHECK(play.View().takeover == sf4e::takeover::Phase::Off);
	CHECK(play.View().seek.loop == rt::LoopPhase::Looping);
}

TEST_CASE("a takeover's round's end holds the battle until Retry or Back to the replay")
{
	Playback play;
	play.PlayTo(kIgnoreFrom - 20);
	play.Send(rt::Command::TakeoverPrimary);
	for (int i = 0; i < 20; i++) REQUIRE(TakenInputs(play.Turn(kForward)));
	// The battle reads no inputs from here: the round is over, and the battle holds.
	CHECK(std::holds_alternative<turn::Hold>(play.Turn(kForward)));
	CHECK(play.View().takeover == Phase::RoundOver);
	for (int i = 0; i < 5; i++) CHECK(std::holds_alternative<turn::Hold>(play.Turn()));
	CHECK(play.session.Frame() == kIgnoreFrom);
	CHECK(adapter::PlaybackTakenOver());
	// F6 retries.
	play.Send(rt::Command::TakeoverPrimary);
	play.Turn();
	CHECK(play.View().takeover == Phase::Playing);
	CHECK(play.session.Frame() == kIgnoreFrom - 20);
	CHECK(TakenInputs(play.Turn(kForward)));
}

TEST_CASE("checkpoints are compared only while the recording plays, and a takeover's frames move the clock only")
{
	Playback play;
	play.PlayTo(200);
	const nlohmann::json before = play.Status();
	play.Send(rt::Command::TakeoverPrimary);
	play.Turn(kForward);
	const uint32_t cursor = play.View().cursor;
	for (int i = 0; i < 99; i++) play.Turn(PackedInput{kForward} | PackedInput{kPunch});
	const nlohmann::json taken = play.Status();
	CHECK(taken["compared"] == before["compared"]);
	CHECK(taken["comparisons"] == before["comparisons"]);
	CHECK(taken["differing"] == 0);
	CHECK(taken["furthest"] == 200);
	CHECK(taken["frames"] == 300);
	CHECK(play.View().cursor == cursor + 99);
	// Back: the clock is the recording's at the moment taken, and the recording plays whole.
	play.Send(rt::Command::TakeoverSecondary);
	play.Turn();
	CHECK(play.View().cursor == cursor - 1);
	play.PlayTo(kFrames);
	const nlohmann::json whole = play.Status();
	CHECK(whole["differing"] == 0);
	CHECK(whole["furthest"] == kFrames);
	adapter::EndPlayback("the recording's last frame");
	CHECK_FALSE(adapter::playback::Failed());
}

TEST_CASE("stopping the playback ends its takeover at once, as its end does")
{
	Playback play;
	play.PlayTo(300);
	play.Send(rt::Command::TakeoverPrimary);
	play.Turn();
	REQUIRE(adapter::PlaybackTakenOver());
	SUBCASE("Esc or the pipe's stop: the pads and keys are the playback's again while its battle goes back")
	{
		adapter::SubmitPlaybackStop(adapter::PlaybackSession());
		play.Turn();
		CHECK(adapter::TakePlaybackStop());
		CHECK_FALSE(adapter::PlaybackTakenOver());
		CHECK(play.View().takeover == Phase::Off);
		CHECK(play.Status()["takeover"]["phase"] == 0);
		CHECK(play.Status()["takeover"]["frame"] == -1);
	}
	SUBCASE("the playback's end")
	{
		adapter::EndPlayback("stopped by the player");
		CHECK_FALSE(adapter::PlaybackTakenOver());
		CHECK(play.View().takeover == Phase::Off);
		CHECK(play.Status()["takeover"]["phase"] == 0);
		CHECK(play.Status()["takeover"]["frame"] == -1);
		CHECK_FALSE(adapter::playback::Failed());
	}
}

TEST_CASE("what the other fighter does carries into the next replay, as SF4's takeover keeps it, and each take sets the side")
{
	{
		Playback play;
		play.FollowTheReplay();
		play.Send(rt::Command::TakeoverOther);
		play.PlayTo(300);
		play.Send(rt::Command::TakeoverSecondary);
		play.Turn();
		REQUIRE(play.View().plan.other == Other::Stand);
		REQUIRE(play.View().plan.side == 1);
	}
	Playback next;
	next.PlayTo(300);
	CHECK(next.View().takeover == Phase::Off);
	CHECK(next.View().plan.other == Other::Stand);
	CHECK(next.Status()["takeover"]["frame"] == -1);
	next.Send(rt::Command::TakeoverPrimary);
	next.Turn();
	CHECK(next.View().plan.side == 0);
	CHECK(next.View().plan.other == Other::Stand);
	CHECK(next.Status()["takeover"]["frame"] == 300);
}

} // namespace
