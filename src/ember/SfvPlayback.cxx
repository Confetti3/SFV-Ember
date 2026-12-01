#include "ember/SfvPlayback.hxx"

#include "ember/PlaybackBook.hxx"
#include "ember/SfvReplays.hxx"
#include "mod/GameInput.hxx"
#include "mod/Log.hxx"
#include "mod/XInputHooks.hxx"

#include "common/PadKind.hxx"
#include "core/PlaybackSpan.hxx"
#include "sf4e/sf4e__GameAdapter.hxx"

#include <nlohmann/json.hpp>

#include <windows.h>

#include <atomic>
#include <mutex>
#include <optional>
#include <vector>

namespace sfve::adapter {

namespace {

namespace fs = std::filesystem;
namespace rt = sf4e::replaytransport;
using mod::Log;
namespace takeover = sf4e::takeover;
using takeover::Phase;
using Acted = takeover::Machine::Acted;

// Differences between checkpoints that are logged, as the log is not to fill when a playback is off the recording.
constexpr int kMostLoggedDifferences = 8;
// SFV's directions in its battle's input word, the screen's (mod/GameInput.hxx): what a takeover's dummy holds.
constexpr sf4e::takeover::DirectionBits kDirections{mod::input::kLeft, mod::input::kRight, mod::input::kDown};

// The playback, from Watch now to the main menu's return. Game thread, but
// for the queues below and the published session.
struct State {
	std::shared_ptr<const replay::Replay> armed;   // launched, its battle not bound yet
	std::shared_ptr<const replay::Replay> playing; // its battle bound
	fs::path file;
	bool ended = false;  // the battle closed; the Replays screen comes back
	bool failed = false; // ...short of the recording's end, or off it
	std::string why;
	rt::Transport transport;
	rt::ReplayPad pad;
	bool viewHeld = false; // the pad's View, as last read
	rt::View view;
	PlaybackBook book;
	rt::Seek seek;
	// What the driver said of the game this turn, and the reach it gives a
	// seek: the first fight frame after the first state held, to the game's last.
	SeekGround ground;
	rt::SeekBounds bounds;
	bool seekable = false;
	// What a takeover's frames play: the round taken, the dummy's word.
	PlaybackTakeover taken{kDirections};
	bool stopAsked = false;
	int differenceLogs = 0;
};
State s_playback;
// The takeover's phase and plan (the library's machine). It outlives a
// playback, as SF4's does (sf4e__ReplayTakeover): what the other fighter does
// carries from one replay to the next, and each take sets the side; a
// playback's start, stop and end end a takeover (EndTakeover).
sf4e::takeover::Machine s_takeover;
// s_playback.playing, and whether a player has a fighter of it, for other
// threads (the window's keys, the game's pad reads).
std::atomic<bool> s_running{false};
std::atomic<bool> s_takenOver{false};
rt::CommandQueue s_commands;
std::atomic<uint32_t> s_session{0};
// The stop asked from any thread, under the session it was asked in.
std::mutex s_stopMutex;
std::optional<uint32_t> s_stopFor;
// The seeks the pipe asked for by number, each under its session.
struct NumberedAsk {
	PlaybackSeekAsk ask;
	uint32_t session;
};
constexpr size_t kMostAsks = 8;
std::mutex s_asksMutex;
std::vector<NumberedAsk> s_asks;
std::string s_last = "none"; // how the last playback ended

// The strip's round and clock, from the book.
void ShowClock(State& p)
{
	p.view.round = p.book.Round();
	p.view.cursor = p.book.Cursor();
}

// What the driver said of the game, and the reach it makes: seeks only where
// a state can be put back, from the first fight frame after the first state
// held to the game's last fight frame.
void TakeGround(State& p, const SeekGround& ground)
{
	p.ground = ground;
	p.seekable = false;
	p.bounds = {};
	if (!ground.canRestore || ground.ringFirst < 0) return;
	const int floor = reach::LandingAfter(p.playing->frames, ground.ringFirst + 1, ground.span.last);
	if (floor < 0) return;
	p.bounds = {floor, ground.span.last};
	p.seekable = true;
}

// The legal landing an order rounds to, or -1.
int LandingOf(const State& p, const rt::SeekOrder& order)
{
	const ReplayFrames& frames = p.playing->frames;
	switch (order.rounding) {
	case rt::Rounding::Earlier: return reach::LandingBefore(frames, order.target, p.bounds.floor);
	case rt::Rounding::Later: return reach::LandingAfter(frames, order.target, p.bounds.last);
	case rt::Rounding::Exact: break;
	}
	return reach::LandingAfter(frames, order.target, p.bounds.last);
}

// The seek an order asks for begins, with the log line that says where from.
void BeginSeek(State& p, const rt::SeekOrder& order, const char* what)
{
	if (!order.made) return;
	const int landing = LandingOf(p, order);
	if (landing < 0) return;
	p.seek.Begin(landing, p.ground.frame);
	Log("replays: %s: from frame %d to frame %d%s", what, p.ground.frame, landing, landing < p.ground.frame ? " (back)" : "");
}

// A seek command (Command, Seeks). Only where a state can be put back: the
// fight of a game, once a state is held; elsewhere it is refused.
void TakeSeekCommand(State& p, rt::Command command)
{
	if (!p.seekable || (command == rt::Command::Loop && !p.playing->frames[(size_t)p.ground.frame].Fight())) {
		p.view.refused++;
		return;
	}
	const rt::SeekOrder order = p.seek.Plan(command, p.ground.frame, p.bounds);
	if (order.pause) p.transport.Pause();
	BeginSeek(p, order, "seek");
}

// A seek by number: to frame `value`, or `value` frames on from where the
// playback is (or is going).
void TakeNumberedSeek(State& p, const PlaybackSeekAsk& ask)
{
	if (!p.seekable) {
		p.view.refused++;
		return;
	}
	const int base = p.seek.Seeking() ? p.seek.Target() : p.ground.frame;
	BeginSeek(p, p.seek.To(ask.relative ? base + ask.value : ask.value, p.ground.frame, p.bounds), "seek by number");
}

// The route of the playback's commands (ReplayTransport.hxx: Route, FateOf):
// the transport's on every frame of the recording, as Ember steps them all
// (SF4's acts only in the fight, the game's own cadence running the rest),
// and the takeover's while a player has a fighter, when the transport and the
// seeks stand down.
rt::Route RouteOf(const takeover::Machine& machine)
{
	return machine.Taken() ? rt::Route::Takeover : rt::Route::Transport;
}

// Whether a command acts now (FateOf on SFV's route) or is dropped unseen.
// SFV has no export and no pause menu over a replay (the context's defaults),
// so its routes refuse nothing: a take outside the fight is the takeover's to
// refuse.
bool Acts(rt::Command command, const takeover::Machine& machine)
{
	return rt::FateOf(command, RouteOf(machine), rt::Context{}) == rt::Fate::Take;
}

// The seeks the pipe asked for by number since the last frame, under this
// playback. A takeover drops them, as it drops the keys' (FateOf).
void TakeNumberedSeeks(State& p)
{
	std::vector<NumberedAsk> asks;
	{
		std::lock_guard lock(s_asksMutex);
		asks.swap(s_asks);
	}
	for (const NumberedAsk& entry : asks) {
		if (entry.session != p.view.session || s_takeover.Taken()) continue;
		p.view.taken++;
		TakeNumberedSeek(p, entry.ask);
	}
}

// After each move of the takeover (its port's Entered): the transport starts
// over (a takeover plays at 1x, and the replay plays on at 1x after it), a
// seek on its way ends (a takeover has the battle), and the other threads
// hear whether the pads and the fight's keys are the fighter's
// (PlaybackTakenOver).
void FollowTakeover(State& p)
{
	p.transport.Reset();
	if (p.seek.Seeking()) Log("replays: the seek to frame %d ends: a takeover has the battle", p.seek.Target());
	p.seek.Cancel();
	s_takenOver = s_takeover.Taken();
}

// No takeover: a playback starts, ends, or is asked to stop (the pads and the
// keys are its controls again while its battle goes back).
void EndTakeover(State& p)
{
	s_takeover.End();
	p.taken.End();
	p.view.takeover = s_takeover.GetPhase();
	p.view.plan = s_takeover.GetPlan();
	s_takenOver = false;
}

// SFV's side of a takeover (takeover::Port) for one engine frame: the seeker
// keeps the moment the session stands at and puts it back; a take begins only
// where `canTake` (the frame about to play reads the players' inputs, and a
// state can be put back there), and the round it follows starts there; each
// move follows the takeover's phase (FollowTakeover), and a takeover over
// follows no round.
class TakeoverPort final : public takeover::Port {
public:
	TakeoverPort(State& p, RollbackSession& session, ReplaySeeker& seeker, bool canTake)
		: p_(p), session_(session), seeker_(seeker), canTake_(canTake)
	{
	}
	bool Keep(int) override
	{
		if (!canTake_ || !seeker_.Keep(session_)) return false;
		p_.taken.Begin(p_.playing->frames, session_.Frame());
		return true;
	}
	bool PutBack() override { return seeker_.PutBackKept(session_) >= 0; }
	void Entered(Phase phase) override
	{
		if (phase == Phase::Off) p_.taken.End();
		FollowTakeover(p_);
	}

private:
	State& p_;
	RollbackSession& session_;
	ReplaySeeker& seeker_;
	bool canTake_;
};

// A takeover's command: its step in the phase it is taken in (StepOf), acted
// on at once over `port`. True when the takeover went back to its moment (or
// lost it): this engine frame holds.
bool TakeTakeoverCommand(State& p, rt::Command command, TakeoverPort& port)
{
	const int from = p.taken.From(); // the moment a Retry or Back goes back to
	switch (s_takeover.Act(rt::StepOf(command, s_takeover.GetPhase()), port)) {
	case Acted::None: return false;
	case Acted::Refused:
		p.view.refused++;
		return false;
	case Acted::Took:
		Log("replays: takeover: player %d taken at frame %d", s_takeover.GetPlan().side + 1, p.taken.From());
		return false;
	case Acted::Lost:
		Log("replays: takeover: the moment taken at frame %d could not be put back; the takeover is over", from);
		return true;
	case Acted::PutBack: break;
	}
	Log("replays: takeover: %s at frame %d", s_takeover.Taken() ? "retry" : "back to the replay", from);
	// The clock is the recording's at the moment taken, as after a seek.
	p.book.NoteSeek(from, reach::SpanAt(p.playing->frames, from).from);
	ShowClock(p);
	return true;
}

// A takeover's engine frame: one battle frame at 1x on the takeover's inputs
// while it plays, the session's next being `frame`; none once its round is over.
PlaybackTurn TakeoverTurn(const State& p, int frame, const PlaybackTakeover::Sight& sight)
{
	if (s_takeover.GetPhase() != Phase::Playing) return turn::Hold{};
	return turn::Frame{turn::Taken{p.taken.Inputs(s_takeover.GetPlan(), p.playing->frames, frame, sight)}};
}

// A seek that goes back puts back the state nearest before its frame
// (ReplaySeeker::Restore); false, the seek dropped, when none could be.
bool RestoreForSeek(State& p, RollbackSession& session, ReplaySeeker& seeker)
{
	const int frame = seeker.Restore(session, p.seek.Target());
	if (frame < 0) {
		Log("replays: no state could be put back for the seek to frame %d; it is dropped", p.seek.Target());
		p.seek.Cancel();
		return false;
	}
	p.book.NoteSeek(frame, p.ground.span.from);
	ShowClock(p);
	return true;
}

// The recording's engine frame: a seek or the loop on its way, else a frame
// by the transport.
PlaybackTurn SeekTurn(State& p, RollbackSession& session, ReplaySeeker& seeker, const SeekGround& ground)
{
	// A seek and a loop are as long as a state can be put back for them: out
	// of the game's fight (the WIN, the next game) they are gone.
	if (!p.seekable) {
		if (p.seek.Seeking()) Log("replays: the seek to frame %d lost its ground at frame %d; dropped", p.seek.Target(), ground.frame);
		p.seek.Cancel();
		p.seek.ClearLoop();
	}
	// A loop that has reached its B goes back to A.
	if (p.seekable && !p.seek.Seeking()) BeginSeek(p, p.seek.Wrap(ground.frame), "loop");
	if (p.seek.Seeking()) {
		if (!p.seek.Progress(ground.frame)) {
			Log("replays: the seek to frame %d did not reach it from frame %d; dropped", p.seek.Target(), ground.frame);
			p.seek.Cancel();
		} else if (p.seek.Reached(ground.frame)) {
			p.seek.Land();
			Log("replays: the seek landed at frame %d (seek %u)", ground.frame, p.seek.Landed());
		}
	}
	if (!p.seek.Seeking()) {
		if (p.transport.Hold()) return turn::Hold{};
		return turn::Frame{turn::Recording{}};
	}
	// Fast: a few engine frames of up to kMostSeekFrames updates, whatever the
	// transport says; one that goes back puts its state back first.
	if (p.seek.TakeRestore() && !RestoreForSeek(p, session, seeker)) return turn::Hold{};
	return turn::Seek{p.seek.Target()};
}

// What the strip shows of the transport, the seeks and the takeover after a
// turn, the session's next frame being `position`.
void ShowTurn(State& p, int position)
{
	p.view.paused = p.transport.Paused();
	p.view.divisor = p.transport.Divisor();
	p.view.takeover = s_takeover.GetPhase();
	p.view.plan = s_takeover.GetPlan();
	p.view.seek.position = (uint32_t)position;
	p.view.seek.floor = p.seekable ? (uint32_t)p.bounds.floor : 0;
	p.view.seek.last = p.seekable ? (uint32_t)p.bounds.last : 0;
	// While a player has a fighter the seeks stand down: the strip shows no
	// timeline, and no loop keeps it up (the library's strip and feed read the
	// takeover's phase), and the marks wait for the replay.
	p.seek.Show(p.view.seek);
}

void LogDifference(State& p, int frame, uint64_t hash, uint64_t recorded)
{
	if (p.differenceLogs++ >= kMostLoggedDifferences) return;
	if (p.seek.Landed()) {
		Log("replays: desync: checkpoint frame %d hash %016llx, the recording's %016llx (after %u seek(s))", frame,
			(unsigned long long)hash, (unsigned long long)recorded, p.seek.Landed());
		return;
	}
	Log("replays: desync: checkpoint frame %d hash %016llx, the recording's %016llx", frame, (unsigned long long)hash,
		(unsigned long long)recorded);
}

} // namespace

namespace playback {

void Arm(std::shared_ptr<const replay::Replay> replay, fs::path file)
{
	s_playback = State{};
	s_playback.armed = std::move(replay);
	s_playback.file = std::move(file);
}

bool Busy()
{
	return s_playback.armed || s_playback.playing;
}

void LaunchFailed(const std::string& why)
{
	State& p = s_playback;
	p.armed.reset();
	p.failed = p.ended = true;
	p.why = why;
}

bool Ended()
{
	return s_playback.ended;
}

bool Failed()
{
	return s_playback.failed;
}

const fs::path& File()
{
	return s_playback.file;
}

void Collect()
{
	s_playback = State{};
}

void TickPad(int deviceType, int deviceIndex)
{
	State& p = s_playback;
	p.view.playback = p.playing != nullptr;
	p.view.armed = p.view.playback;
	p.view.session = s_session;
	if (!p.playing || deviceType != sf4e::input::PadXInput) return;
	// The pad's own buttons, as the game last read them before the shell
	// hid them from it (XInputHooks): RB, RT, LB, X, L3, R3 and the D-pad, and
	// View to stop. While a player has a fighter they are its, but for Back's
	// gesture (ReplayPad's Takeover mode: a tap retries, a hold goes back to
	// the replay), and View stops nothing. SFV's own pause menu has no place
	// over a replay, so the pad is never the menu's.
	const mod::PadSeen seen = mod::LastPadState(deviceIndex);
	uint32_t physical = seen.connected ? sf4e::input::xinput::Physical(seen.buttons) | sf4e::input::xinput::Directions(seen.buttons) : 0;
	if (seen.leftTrigger) physical |= sf4e::input::xinput::LT;
	if (seen.rightTrigger) physical |= sf4e::input::xinput::RT;
	const rt::PadMode mode = rt::PadModeOf(false, s_takeover.GetPhase());
	rt::Command commands[rt::kMostPadCommands];
	const int count = p.pad.Sample(physical, GetTickCount64() / 1000.0, mode, p.view.offer, commands);
	for (int i = 0; i < count; i++) s_commands.Submit(commands[i], rt::Device::Pad, s_session);
	const bool view = (physical & sf4e::input::xinput::View) != 0;
	if (p.view.offer.stop && view && !p.viewHeld && mode == rt::PadMode::Transport) SubmitPlaybackStop(s_session);
	p.viewHeld = view;
}

const rt::View& View()
{
	return s_playback.view;
}

void StatusFields(nlohmann::json& out)
{
	const State& p = s_playback;
	out["armed"] = p.armed != nullptr;
	out["playing"] = p.playing != nullptr;
	out["session"] = s_session.load();
	out["paused"] = p.transport.Paused();
	out["divisor"] = p.transport.Divisor();
	out["round"] = p.view.round;
	out["cursor"] = p.view.cursor;
	// The playback's place: the frame the next update plays, of the recording's total, the earliest and
	// latest landing (-1 where no seek can be made now), the loop's marks, the states held and the seeks made.
	out["frame"] = p.ground.frame;
	out["total"] = p.playing ? p.playing->frames.size() : 0;
	out["floor"] = p.seekable ? p.bounds.floor : -1;
	out["lastFrame"] = p.seekable ? p.bounds.last : -1;
	out["loop"] = {{"phase", (int)p.seek.Loop()}, {"a", p.seek.MarkA()}, {"b", p.seek.MarkB()}};
	out["snapshots"] = p.ground.snapshots;
	out["seeks"] = p.seek.Landed();
	out["seeking"] = p.seek.Seeking();
	// The takeover: its phase (0 off, 1 a fighter taken, 2 its round over), the side taken, what the other
	// fighter does (0 follows the replay, 1 stands, 2 blocks, 3 blocks low) and the frame taken at (-1 before any).
	const takeover::Plan& plan = s_takeover.GetPlan();
	out["takeover"] = {{"phase", (int)s_takeover.GetPhase()}, {"side", plan.side}, {"other", (int)plan.other},
		{"frame", p.taken.From()}};
	out["furthest"] = p.book.Furthest();
	out["frames"] = p.book.Played();
	out["compared"] = p.book.CheckpointsCompared();
	out["differing"] = p.book.Differing();
	out["comparisons"] = p.book.Comparisons();
}

const std::string& LastEnd()
{
	return s_last;
}

} // namespace playback

std::shared_ptr<const replay::Replay> TakeArmedReplay()
{
	State& p = s_playback;
	if (!p.armed) return nullptr;
	p.playing = std::move(p.armed);
	s_running = true;
	p.transport.Reset();
	p.pad.Reset();
	p.book.Start(p.playing);
	p.seek.Reset();
	EndTakeover(p);
	p.view = rt::View{};
	p.view.session = ++s_session;
	p.view.playback = p.view.armed = true;
	// What SFV's replay player offers (its Capabilities): the seeks, takeover and Stop watching.
	p.view.offer = ember::game::ReplayOffer(ember::game::Game().caps);
	p.view.seek.total = (uint32_t)p.playing->frames.size();
	s_commands.Clear();
	return p.playing;
}

PlaybackTurn PlaybackTurnFor(RollbackSession& session, ReplaySeeker& seeker, bool diagnostics, const PlaybackTakeover::Sight& sight)
{
	State& p = s_playback;
	if (!p.playing) return turn::Frame{turn::Recording{}};
	const SeekGround ground = seeker.Ground(session, p.playing->frames, diagnostics);
	TakeGround(p, ground);
	TakeoverPort port(p, session, seeker, sight.fight && ground.canRestore);
	// A takeover's round is over once its battle reads no inputs (a knockout,
	// the time): the battle holds there. Before the commands, so that a Retry
	// or a Back to the replay asked now acts on it.
	if (s_takeover.EndRound(sight.fight, port)) Log("replays: takeover: the round is over at frame %d", ground.frame);
	// What the player asked since the last frame, in the order they asked it.
	bool putBack = false;
	for (const auto& entry : s_commands.Take(p.view.session)) {
		if (!Acts(entry.command, s_takeover)) continue;
		p.view.device = entry.device;
		p.view.taken++;
		switch (rt::KindOf(entry.command)) {
		case rt::Kind::Transport: p.transport.Apply(entry.command); break;
		case rt::Kind::Seek: TakeSeekCommand(p, entry.command); break;
		case rt::Kind::Takeover:
			if (TakeTakeoverCommand(p, entry.command, port)) putBack = true;
			break;
		// SFV draws no frame meter or input lanes over a replay.
		case rt::Kind::Layer: break;
		}
	}
	TakeNumberedSeeks(p);
	{
		std::lock_guard lock(s_stopMutex);
		if (s_stopFor && *s_stopFor == p.view.session) p.stopAsked = true;
		s_stopFor.reset();
	}
	// A moment taken that is back holds: the next engine frame plays, on a
	// ground and a sight of it.
	PlaybackTurn next = turn::Hold{};
	if (!putBack) next = s_takeover.Taken() ? TakeoverTurn(p, session.Frame(), sight) : SeekTurn(p, session, seeker, ground);
	ShowTurn(p, session.Frame());
	return next;
}

bool TakePlaybackStop()
{
	State& p = s_playback;
	const bool asked = p.playing && p.stopAsked;
	p.stopAsked = false;
	if (asked) EndTakeover(p);
	return asked;
}

void NotePlaybackFrame(int frame, bool fight, bool onRecording, unsigned game)
{
	State& p = s_playback;
	if (!p.playing) return;
	p.book.NoteFrame(frame, fight, game, onRecording);
	ShowClock(p);
}

void NotePlaybackCheckpoint(int frame, std::uint64_t hash)
{
	State& p = s_playback;
	if (!p.playing) return;
	uint64_t recorded = 0;
	if (p.book.NoteCheckpoint(frame, hash, &recorded) == PlaybackBook::Compared::FirstDifference) {
		LogDifference(p, frame, hash, recorded);
	}
}

void NotePlaybackStart(std::uint64_t recorded, std::uint64_t played)
{
	State& p = s_playback;
	if (!p.playing || !recorded) return;
	p.book.NoteStart(recorded == played);
	if (recorded == played) {
		Log("replays: the playback starts from the recording's start state (%016llx)", (unsigned long long)played);
		return;
	}
	Log("replays: desync: the playback starts from state %016llx, P1's recorded battle from %016llx; its frames may play "
		"another fight", (unsigned long long)played, (unsigned long long)recorded);
}

void EndPlayback(const std::string& why)
{
	State& p = s_playback;
	if (!p.playing) return;
	// Whole is having been to the recording's last frame, however the playback
	// got there: seeks play frames again, or skip them.
	p.failed = p.book.Differing() > 0 || (!p.book.Whole() && why.find("stopped") == std::string::npos);
	char line[400];
	snprintf(line, sizeof(line),
		"%s; %d of %zu frame(s) played, %d checkpoint(s) compared with the recording, %d differing; %d frame(s) played in all, "
		"%u seek(s)", why.c_str(), p.book.Furthest(), p.playing->frames.size(), p.book.CheckpointsCompared(), p.book.Differing(),
		p.book.Played(), p.seek.Landed());
	Log("replays: playback ended: %s", line);
	s_last = line;
	p.why = why;
	p.playing.reset();
	s_running = false;
	EndTakeover(p);
	p.ended = true;
	p.view = rt::View{};
	p.view.session = ++s_session;
	s_commands.Clear();
}

bool PlaybackRunning()
{
	return s_running;
}

bool PlaybackTakenOver()
{
	return s_takenOver;
}

void SubmitPlaybackCommand(rt::Command command, rt::Device device, std::uint32_t session)
{
	s_commands.Submit(command, device, session);
}

void SubmitPlaybackSeek(const PlaybackSeekAsk& ask, std::uint32_t session)
{
	std::lock_guard lock(s_asksMutex);
	if (s_asks.size() < kMostAsks) s_asks.push_back({ask, session});
}

void SubmitPlaybackStop(std::uint32_t session)
{
	std::lock_guard lock(s_stopMutex);
	s_stopFor = session;
}

std::uint32_t PlaybackSession()
{
	return s_session;
}

} // namespace sfve::adapter
