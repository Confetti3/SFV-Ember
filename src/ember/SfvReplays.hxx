#pragma once

// SFV Ember's replays (EMBER_LIBRARY.md section 26): the library's Replays
// screen over SFV's own replay files, and their playback in the game.
//
// SFV keeps no replay of an offline battle (its replays are Capcom's online
// service's), so SFV Ember records a room battle itself: the mod's netplay
// mode keeps the frames its session played (core/ReplayRecorder.hxx) and
// saves them with the battle's launch, its seed and its checkpoints when the
// battle closes, one file a battle (core/ReplayFile.hxx), in
// %APPDATA%\SFVEmber\replays. A fighter's copy and a watcher's each save
// their own.
//
// The Replays screen lists them (newest first, with the players, fighters,
// score and length) and offers what SFV can do with one: Watch now, Keep and
// Show in folder (Capabilities' replay flags). Watch now launches the
// recorded battle from the main menu, as a room's match is launched, and the
// netplay mode plays the recorded frames through the watcher's path
// (RollbackSession's Config::replay): the same decisions on the same frames,
// the checkpoints compared with the recording's as it goes. Its controls are
// the library's transport: pause, step, half and quarter speed, and Stop
// watching, from the pad (RB, RT, LB, View) or the keyboard (F1 to F4, Esc),
// and its seeks (docs/design/beta10/replay-seek.md): step back (X, the comma),
// jump five seconds either way (D-pad Left and Right, the arrow keys), restart
// (D-pad Down, Home) and an A-B loop (D-pad Up, L). Replay takeover is SF4
// Ember 1.7.0's (core/PlaybackTakeover.hxx): in the fight F6 or L3 takes
// player 1 and F7 or R3 player 2, played from then on with the player's own
// pad; F8 changes what the other fighter does (the recording, or a dummy that
// stands, blocks or blocks low); while a fighter is taken, F6 or a tap of
// Back retries from the moment taken and F7 or Back held goes back to the
// replay. The playback itself, its transport, seeks and takeover, is
// SfvPlayback.cxx.
//
// Threads: the adapter's methods run on the game thread (the runtime's
// tick), but for the listing's, which any thread may call; the netplay mode
// calls the playback's functions below on the game thread; Submit* may be
// called from any thread.

#include "core/PlaybackTakeover.hxx"
#include "core/ReplayFile.hxx"
#include "core/ReplaySeeker.hxx"
#include "core/RollbackSession.hxx"

#include "common/ReplayTransport.hxx"
#include "sf4e/sf4e__GameAdapter.hxx"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace sfve::adapter {

// The game adapter's replays (SfvGame's Adapter).
ember::game::Replays& SfvReplays();

// Where replays are saved: %APPDATA%\SFVEmber\replays (the product's
// folder, as SF4 Ember's archive is its own); empty when Windows names no
// roaming application data folder. SFVE_REPLAY_DIR names another, for the
// tests and the test tools.
std::filesystem::path ReplayFolder();

// --- Recording (the netplay mode, game thread)

// What the room's battle starting now is, for its replay's header: the
// launch both copies made (the picks, stage and rules), the room's seed,
// this copy's slot and delay, the room's names for both sides and the build.
// False when the runtime has no such match.
bool RecordingHeader(int slot, std::uint32_t seed, int delay, replay::Header* out);
// Writes a battle's replay (`replay` complete but for its fight counts,
// which are made here); the file, or empty when it could not be written
// (logged). At the main menu, between battles.
std::filesystem::path SaveReplay(replay::Replay replay);

// --- Playback (the netplay mode, game thread)

// The battle a replay's launch loaded binds: the replay armed by Watch now,
// once; null when none is armed.
std::shared_ptr<const replay::Replay> TakeArmedReplay();
// What the playback asks of one engine frame of its battle.
struct PlaybackTurn {
	enum class Play : std::uint8_t {
		// Nothing: paused but for a step, a slower speed's held call, a
		// takeover's round over, or a state just put back.
		Hold,
		// One frame of the recording, by the transport.
		Recording,
		// One frame of a takeover, on `inputs` in place of the recording's
		// (RollbackSession::StepTaken); its state is no seek's to take.
		Taken,
		// A seek on its way: play on to `goal`, at most
		// sf4e::replaytransport::kMostSeekFrames updates this engine frame.
		Seek,
	};
	Play play = Play::Recording;
	FrameInputs inputs; // Taken's
	int goal = -1;      // Seek's
};
// Each engine frame of the replay's battle, before its update: the
// transport's, the seeks' and the takeover's commands since the last, the
// loop, and a takeover's round's end, taken against what the driver says of
// the game (`ground`, from `seeker` over `session`, and `sight`); what to do
// now. The states a seek or a takeover puts back are put back here, on
// `session`: a seek that goes back puts back the state nearest before its
// frame (ReplaySeeker::Restore) and plays on to it; a takeover's Retry or
// Back to the replay puts back the moment taken (PlaybackTakeover::Act) and
// holds, as `ground` and `sight` were of the state before.
PlaybackTurn PlaybackTurnFor(RollbackSession& session, ReplaySeeker& seeker, const SeekGround& ground,
	const PlaybackTakeover::Sight& sight);
// The player asked to stop watching (View, but while a fighter is taken, when
// it is Back's gesture; Esc; or the pipe): true once. It ends any takeover.
bool TakePlaybackStop();
// After each frame the replay's battle played, `frame` the session's number
// for it: whether it read the inputs (a fight frame) and the game's number in
// the battle, for the strip's round and clock. A takeover's frames move the
// clock, not how far into the recording the playback has been.
void NotePlaybackFrame(int frame, bool fight, unsigned game);
// A checkpoint the playback reached, compared with the recording's by its
// frame id: one reached again after a seek is compared again, and counts once.
// Not while a takeover plays: its states are not the recording's.
void NotePlaybackCheckpoint(int frame, std::uint64_t hash);
// The playback's start state before its first frame, compared with the
// state P1's copy started the recorded battle from (the header's startHash,
// core/StartAgreement.hxx; nothing when the header has none). A difference
// is logged and counted as a differing checkpoint, so the playback ends
// failed: it plays on, as a later checkpoint's difference does.
void NotePlaybackStart(std::uint64_t recorded, std::uint64_t played);
// The replay's battle is gone, the main menu back: why it ended. It is whole
// when it was to the recording's last frame, however many seeks it made.
void EndPlayback(const std::string& why);
// While a replay's battle plays: the shell hides the pads from the game
// (the battle's inputs are the recording's) and takes the playback keys.
bool PlaybackRunning();
// While a player has a fighter of it (a takeover plays, or holds its round's
// end): the game reads the pads, the fighter's, and the fight's keys. Any
// thread.
bool PlaybackTakenOver();

// --- Controls (any thread)

// A transport command (common/ReplayTransport.hxx) made under the playback
// `session` (View::session): taken only by that playback.
void SubmitPlaybackCommand(sf4e::replaytransport::Command command, sf4e::replaytransport::Device device,
	std::uint32_t session);
void SubmitPlaybackStop(std::uint32_t session);
// A seek by number (the pipe's): to frame `value` of the recording, or `value`
// frames on from where the playback is (negative: back), under `session`.
struct PlaybackSeekAsk {
	bool relative = false;
	int value = 0;
};
void SubmitPlaybackSeek(const PlaybackSeekAsk& ask, std::uint32_t session);
// The playback session now (View::session), for the commands made under it.
std::uint32_t PlaybackSession();

// The pipe's commands: "replays" (the listing), "replay watch <file|latest>",
// "replay keep <file> 0|1", "replay pause|step|slower|faster|stop", the seeks
// "replay stepback|restart|loop", "replay seek <frame>" and "replay jump
// <+/-seconds>", the takeover's "replay take1|take2|other" (F6, F7 and F8:
// while a fighter is taken take1 retries and take2 goes back to the replay),
// and the "replays" status field (the playback's state, its place, reach,
// loop and seeks, its takeover, and its checkpoints).
void RegisterReplayCommands();

} // namespace sfve::adapter
