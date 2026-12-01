#include "ember/SfvShell.hxx"

#include "ember/EmberHost.hxx"
#include "ember/RoomBattle.hxx"
#include "ember/SfvArt.hxx"
#include "ember/SfvBackdrop.hxx"
#include "ember/SfvBackdropRules.hxx"
#include "ember/SfvCatalog.hxx"
#include "ember/SfvEleven.hxx"
#include "ember/SfvFightChat.hxx"
#include "ember/SfvHud.hxx"
#include "ember/SfvLoadoutText.hxx"
#include "ember/SfvPick.hxx"
#include "ember/SfvPickStore.hxx"
#include "ember/SfvRandomFighter.hxx"
#include "ember/SfvReplays.hxx"
#include "ember/SfvScreenMode.hxx"
#include "ember/SfvSelectionScreen.hxx"
#include "ember/SfvTraining.hxx"
#include "ember/SfvTrainingHost.hxx"
#include "mod/ControlPipe.hxx"
#include "mod/GameThread.hxx"
#include "mod/Log.hxx"
#include "overlay/Overlay.hxx"

#include "platform/Utf8.hxx"
#include "common/GameCatalog.hxx"
#include "common/InputOwners.hxx"
#include "common/Localization.hxx"
#include "common/MenuInputCapture.hxx"
#include "common/NativeMenuLock.hxx"
#include "common/PadKind.hxx"
#include "common/ReplayTransport.hxx"
#include "common/TrainingCallInput.hxx"
#include "platform/DroppedFiles.hxx"
#include "sf4e/sf4e__FightChat.hxx"
#include "sf4e/sf4e__NetplayFacade.hxx"
#include "sf4e/sf4e__RuntimeEvents.hxx"
#include "sf4e/sf4e__ShellHost.hxx"
#include "session/RoomQueries.hxx"
#include "ui/ControllerNavigation.hxx"
#include "ui/GameMenu.hxx"
#include "ui/MenuRows.hxx"
#include "ui/OverlayPresentation.hxx"
#include "ui/PassiveHint.hxx"
#include "ui/RowId.hxx"
#include "ui/ReplayPlaybackHud.hxx"
#include "ui/SelectionLabels.hxx"
#include "ui/Theme.hxx"
#include "ui/Win32Input.hxx"

#include <windows.h>

#include <imgui.h>
#include <imgui_internal.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace sfve::adapter {

namespace {

namespace facade = sf4e::NetplayFacade;
namespace input = sf4e::input;
namespace loc = sf4e::loc;
using Snapshot = facade::RuntimeSnapshot;

// The pads between the game thread, which asks for opens and says where the
// game is, and the render thread, which answers them (OverlayPresentation.hxx).
sf4e::ui::MenuPads s_menuPads;

// The game's own menu takes no input while a room is joined or a game is on
// its way, whether or not Ember is shown: the only way on from it is Ember's.
bool NativeMenuLocked(const Snapshot& snapshot)
{
	return snapshot.menuContext == input::MenuContext::MainMenu &&
		input::NativeMenuLockFor(snapshot.session.room, snapshot.session.match) != input::NativeMenuLock::None;
}

// Ember holds the game's input while one of its three owners does
// (input::CapturesInput): its menu (`menu`: shown, or holding the pads), the
// Training lab's controls, or a fight's message box. Any thread.
bool CapturesInput(bool menu)
{
	return input::CapturesInput(menu, TrainingControls(), sf4e::overlay::FightChat().Box());
}

// The pad's View (XINPUT_GAMEPAD_BACK): go now on Training's call.
constexpr unsigned short kXInputView = 0x0020;

// Go now's Enter on Training's call, taken where the key arrives (the game
// thread's window procedure), as SF4 Ember's overlay takes it.
sf4e::ui::GoNowKey s_goNowKey;

// This copy watches a room's game, as the render thread last saw it: the
// window procedure keeps Alt+Enter from the game then (TakesMessage).
std::atomic<bool> s_watching{false};

// "RYU / DEFAULT / Color 01", as the room's pick is summed up (FillView).
std::string Summary(const PlayerPick& pick)
{
	return std::string(ember::Catalog().fighterName(pick.pick.fighter)) + " / " +
		loc::Tf("selection.appearance_value", sf4e::ui::CostumeLabel(pick.pick), ColourName(pick.pick.color));
}

// Whether the pick can be readied, by SFV's catalog.
bool PickAvailable(const PlayerPick& pick, const Snapshot& snapshot)
{
	const ember::GameCatalog& catalog = ember::Catalog();
	return ember::ValidFighter(pick.pick.fighter) &&
		catalog.availablePick(pick.pick, false, snapshot.fighterAvailability[(size_t)pick.pick.fighter],
			snapshot.installedContent.get());
}

// SFV's part of the shell's frame: the pick (SfvPick) and its screen.
class SfvShellGame final : public ember::ShellGame {
public:
	void FillView(const RuntimeSnapshot& snapshot, sf4e::ui::ShellView& view) override
	{
		const PlayerPick pick = CurrentPick();
		const bool available = PickAvailable(pick, snapshot);
		view.canReady = view.canReady && snapshot.atMainMenu && available;
		view.build = MatchBuildId();
		view.selectedPick = pick.pick;
		// A Random pick is the fighter it rolled: selection.random_fighter, as SF4
		// Ember's summaries name it (the room's seat shows Random's mark).
		view.selectedRandom = PickRandom();
		const std::string fighter = ember::Catalog().fighterName(pick.pick.fighter);
		// Eleven is Random's pick in the game's Eleven look: named as the
		// game names it.
		view.fighterName = PickEleven() ? ElevenTitle(fighter) :
			view.selectedRandom ? loc::Tf("selection.random_fighter", fighter) : fighter;
		view.appearanceName = loc::Tf("selection.appearance_value", sf4e::ui::CostumeLabel(pick.pick), ColourName(pick.pick.color));
		view.selectionSummary = view.fighterName + " / " + view.appearanceName;
		view.stageName = sf4e::ui::StageLabel(pick.stage);
		view.colorSteps = ColourIds(pick.pick.fighter, pick.pick.costume, true).size() > 1;
		// The table page's Ultra row is the loadout, one value naming the
		// V-Skill and the V-Trigger (section 40). SFV's fighters have no
		// fighter options (SF4's personal action and win quote): no such row.
		view.ultraName = LoadoutName(pick.pick.fighter, picks::LoadoutOf(pick.pick));
		view.ultraSteps = LoadoutIndices(pick.pick.fighter).size() > 1;
		view.fighterOptions = false;
		if (snapshot.atMainMenu && !available) view.selectionError = loc::T("runtime.selection_unavailable");
		// Training select's Dummy row (EMBER_LIBRARY.md section 27).
		const PlayerPick dummy = CurrentDummy();
		view.dummySummary = Summary(dummy);
		if (!PickAvailable(dummy, snapshot)) view.dummyError = loc::T("runtime.selection_unavailable");
		// Training select's Hitboxes row shows the lab's Hitboxes switch
		// (SfvTrainingHost; docs/design/beta10/training.md).
		view.hitboxesShown = TrainingHitboxesChosen();
		// Look's Background artwork row: the game's own pictures behind the
		// shell's pages (SfvBackdrop; docs/design/beta8/backdrop.md).
		view.offersMenuArtwork = true;
		view.menuArtworkShown = SfvBackdropShown();
		// Look's Screen mode row: how the launcher starts the game's window
		// next time (SfvScreenMode; docs/design/beta9/screen.md).
		view.offersScreenMode = true;
		view.screenMode = static_cast<int>(SfvScreenMode());
	}

	// The watched game's picture: the overlay's copy of the frame it is about
	// to present, before Ember draws on it (docs/design/WATCH_PICTURE.md).
	ImTextureID WatchedPicture(unsigned width, unsigned height) override { return overlay::WatchedPicture(width, height); }

	// Training select's Hitboxes row: the lab's switch, saved.
	bool ShowHitboxes(bool shown) override { return ChooseTrainingHitboxes(shown); }

	// Look's Background artwork row: the backdrop on or off, saved.
	bool ShowMenuArtwork(bool shown) override { return ShowSfvBackdrop(shown); }

	// Look's Screen mode row: the choice saved for the next start, which
	// is when the launcher reads it.
	bool SetScreenMode(int number) override
	{
		const std::optional<sfve::screen::Mode> mode = sfve::screen::FromNumber(number);
		if (!mode) return false;
		const bool saved = ChooseSfvScreenMode(*mode);
		mod::Log("screen: mode %s %s; it applies at the next start", sfve::screen::Name(*mode), saved ? "saved" : "could not be saved");
		return saved;
	}

	// The table page's Appearance and Ultra rows, and the post-match
	// prompt's Ultra: SfvSelectionScreen's StepTableSelection. Like SF4's,
	// the Ultra also changes over the WIN until the prompt is answered
	// (canChangeUltra).
	bool StepSelection(const sf4e::ui::SelectionStep& step, const RuntimeSnapshot& snapshot) override
	{
		return StepTableSelection(step, snapshot.canEditSelection, snapshot.canChangeUltra);
	}

	// Training select's Start at the idle main menu (the host checks it):
	// SFV's Training battle with the player's pick against the dummy, on the
	// player's stage (EMBER_LIBRARY.md section 27).
	void StartTraining(const RuntimeSnapshot&) override
	{
		const PlayerPick player = CurrentPick();
		const std::string stage = OfflineStageCode(player.stage);
		LaunchTraining(FighterPickOf(player.pick), FighterPickOf(CurrentDummy().pick), sf4e::platform::Utf8ToWide(stage.c_str()),
			"Training select's Start", "home.training_unavailable");
		// Training plays the fighter in hand: a Random pick rolls again.
		if (PickRandom()) RandomFighterPlayed();
	}

	void AddPick(sf4e::commands::Ready& ready) override { AddPickTo(ready); }

	// The stage is this player's to choose out of a room, or as P1 in one.
	// Training select's Dummy row opens the dummy's own screen (no stage).
	// An Arcade room's winner keeps their fighter (room::KeepsFighter).
	void DrawSelection(bool dummy, const RuntimeSnapshot& snapshot) override
	{
		const bool stage = snapshot.session.room == sf4e::netplay::RoomState::Idle || snapshot.localSlot == 0;
		const PlayerPick pick = dummy ? CurrentDummy() : CurrentPick();
		const std::string error =
			PickAvailable(pick, snapshot) ? std::string() : loc::T("runtime.selection_combination_unavailable");
		const sf4e::room::Snapshot& room = snapshot.Room();
		const bool kept = !dummy && sf4e::room::KeepsFighter(room, room.localMember);
		// The Size row only in a room whose host allowed tiny fighters
		// (the snapshot's room is empty out of a room: Training, Home).
		SfvSelectionScreen& shown = dummy ? dummyScreen_ : screen_;
		shown_ = &shown;
		shown.Draw(snapshot.canEditSelection, stage && !dummy, error, snapshot.unavailableStages, room.tinyFighters, kept, room.bannedStages);
	}

	// The pick screen last drawn (the player's or the dummy's), its page and
	// focus, for the status.
	struct PickPlace {
		std::string page, focus;
		bool dummy = false;
	};
	PickPlace LastPickPlace() const { return {shown_->Page(), shown_->Focus(), shown_ == &dummyScreen_}; }

private:
	SfvSelectionScreen screen_;
	SfvSelectionScreen dummyScreen_{true};
	const SfvSelectionScreen* shown_ = &screen_;
};

// What the "shell" status field reports, as the render thread last left it.
struct ShellStatus {
	bool shown = false;
	std::string why, screen, focus;
	// The pick screen's own page and focus (SfvSelectionScreen), the last
	// one drawn, and whether it is the dummy's; the stored pick (PickText)
	// and whether it is Random.
	std::string pickPage, pickFocus, pickText;
	std::string pickCode; // the game's code of the fighter whose card has the focus, if one has
	bool pickDummy = false, pickRandom = false, pickEleven = false;
	// The pad as the shell navigated by it this frame: the runtime's menu
	// sample (device, whether it read, its menu bits), the capture and
	// context that gate it, and what navigation made of it.
	int deviceType = -1, deviceIndex = -1, capture = 0, context = 0;
	bool sampleConnected = false, navigationAvailable = false, focused = false;
	unsigned sampleButtons = 0, navigationButtons = 0;
};
std::mutex s_statusMutex;
ShellStatus s_status;

// The shell and what it keeps between frames. Render thread only.
struct Shell {
	sf4e::ui::OverlayPresentation presentation;
	sf4e::ui::ControllerNavigation navigation;
	ember::ShellHost host;
	SfvShellGame game;
	// The frame being drawn: the runtime's latest presentation, read once.
	std::shared_ptr<const facade::PresentationSnapshot> frame;
	sf4e::ui::MenuPads::Taken openRequest;
	bool started = false, wasShown = false;
	// The pointer is hidden this frame (BeginFrame): by a room game this copy
	// fights, as it starts, or by a pad press anywhere Ember draws; the mouse
	// moving shows it again.
	sf4e::ui::HiddenPointer fightPointer;
	sf4e::ui::PadPointer padPointer;
	bool hideCursor = false;
	// At the game's main menu last frame, and entered it with Ember not yet
	// opened for that visit.
	bool atMenu = false, menuOpenPending = false;
	// When the shell last showed or hid (ImGui's clock), for its fade.
	double changedAt = -1;
	// A replay's playback (EMBER_LIBRARY.md section 26): the Replays
	// screen's counts last seen, when the strip was last asked for (a
	// control taken, or the playback starting), and when a control was last
	// refused outside the fight.
	std::uint64_t logOpensSeen = 0, returnsSeen = 0;
	std::uint32_t takenSeen = 0, refusedSeen = 0, sessionSeen = 0;
	double takenAt = -1, refusedAt = -1;
};

// Ember's shell over SFV fades in and out, the ground and all, rather than
// cut between the game and the shell's flat ground (EMBER_LIBRARY.md section
// 20): every SFV Ember screen stands on that ground, the post-match prompt
// too (ShellTheme::promptOnGround), so a fade is all a change of state shows.
// Opening, the shell and its ground come up together (FadeScope); closing,
// the ground goes down over the game it uncovers.
constexpr double kFadeSeconds = 0.2;

// 0 to 1 over the fade, eased out.
float FadeProgress(double since)
{
	if (since < 0 || since >= kFadeSeconds) return 1.f;
	const float x = static_cast<float>(since / kFadeSeconds);
	return 1.f - (1.f - x) * (1.f - x);
}

// What the shell draws in one frame, faded as a whole: its windows (every
// one it begins, its popups and tooltips too) and what it adds to ImGui's
// background and foreground lists (the prompt's ground). The shell's design
// parts draw in their own colours, which ImGui's style alpha would not reach,
// so the opacity goes on the vertices once they are drawn.
class FadeScope {
public:
	FadeScope()
		: firstWindow_(ImGui::GetCurrentContext()->WindowsActiveCount),
		  background_(ImGui::GetBackgroundDrawList()), backgroundFrom_(background_->VtxBuffer.Size),
		  foreground_(ImGui::GetForegroundDrawList()), foregroundFrom_(foreground_->VtxBuffer.Size)
	{
	}
	void Apply(float opacity) const
	{
		if (opacity >= 1.f) return;
		const ImGuiContext& g = *ImGui::GetCurrentContext();
		for (ImGuiWindow* window : g.Windows) {
			if (window->LastFrameActive == g.FrameCount && window->BeginOrderWithinContext >= firstWindow_)
				Scale(*window->DrawList, 0, opacity);
		}
		Scale(*background_, backgroundFrom_, opacity);
		Scale(*foreground_, foregroundFrom_, opacity);
	}

private:
	static void Scale(ImDrawList& list, int from, float opacity)
	{
		for (int i = from; i < list.VtxBuffer.Size; ++i) {
			ImU32& colour = list.VtxBuffer[i].col;
			const float alpha = static_cast<float>((colour & IM_COL32_A_MASK) >> IM_COL32_A_SHIFT);
			colour = (colour & ~IM_COL32_A_MASK) | (static_cast<ImU32>(alpha * opacity + .5f) << IM_COL32_A_SHIFT);
		}
	}
	int firstWindow_;
	ImDrawList* background_;
	int backgroundFrom_;
	ImDrawList* foreground_;
	int foregroundFrom_;
};

Shell& TheShell()
{
	static Shell shell;
	return shell;
}

// A replay's playback (EMBER_LIBRARY.md section 26): its keys, read as SF4's
// overlay reads them (F1 pause, F2 step, F3 slower, F4 faster, and replay
// takeover's F6 and F7, which take player 1 and 2 and, while a fighter is
// taken, retry and go back to the replay, and F8, what the other fighter
// does), and Esc to stop watching; the seeks' (docs/design/beta10/
// replay-seek.md): the comma steps back (held, it repeats), Left and Right
// jump five seconds, Home restarts, L cycles the loop. While a fighter is
// taken the playback drops the transport's and the seeks' (their keys are
// the fight's then). Then the library's strip, shown for a while after each
// control and as the playback starts, and while paused or slower, or a
// takeover's round is over, with its timeline, and the "works during the
// fight" chip after a control refused outside it. SFV has no frame meter or
// input lanes over a replay.
void DrawReplayControls(Shell& shell, const Snapshot& snapshot, bool shellShown)
{
	namespace rt = sf4e::replaytransport;
	const rt::View& playback = snapshot.replays.playback;
	const double now = ImGui::GetTime();
	if (!playback.playback) {
		shell.takenAt = shell.refusedAt = -1;
		return;
	}
	if (playback.session != shell.sessionSeen || playback.taken != shell.takenSeen) shell.takenAt = now;
	if (playback.session == shell.sessionSeen && playback.refused != shell.refusedSeen) shell.refusedAt = now;
	shell.sessionSeen = playback.session;
	shell.takenSeen = playback.taken;
	shell.refusedSeen = playback.refused;
	if (shellShown) return;
	const ImGuiIO& io = ImGui::GetIO();
	if (overlay::GameWindowFocused() && !io.WantTextInput && !io.KeyAlt) {
		const auto send = [&](rt::Command command) { SubmitPlaybackCommand(command, rt::Device::Keyboard, playback.session); };
		if (ImGui::IsKeyPressed(ImGuiKey_F1, false)) send(rt::Command::TogglePause);
		// Held, F2 steps again after 300 ms, ten times a second.
		for (int steps = ImGui::GetKeyPressedAmount(ImGuiKey_F2, .3f, .1f); steps > 0; --steps) send(rt::Command::Step);
		if (ImGui::IsKeyPressed(ImGuiKey_F3, false)) send(rt::Command::Slower);
		if (ImGui::IsKeyPressed(ImGuiKey_F4, false)) send(rt::Command::Faster);
		if (ImGui::IsKeyPressed(ImGuiKey_F6, false)) send(rt::Command::TakeoverPrimary);
		if (ImGui::IsKeyPressed(ImGuiKey_F7, false)) send(rt::Command::TakeoverSecondary);
		if (ImGui::IsKeyPressed(ImGuiKey_F8, false)) send(rt::Command::TakeoverOther);
		if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) SubmitPlaybackStop(playback.session);
		for (int steps = ImGui::GetKeyPressedAmount(ImGuiKey_Comma, .3f, .1f); steps > 0; --steps) send(rt::Command::StepBack);
		if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false)) send(rt::Command::JumpBack);
		if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, false)) send(rt::Command::JumpForward);
		if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) send(rt::Command::Restart);
		if (ImGui::IsKeyPressed(ImGuiKey_L, false)) send(rt::Command::Loop);
	}
	sf4e::ui::ReplayHudView view;
	view.shown = true;
	view.armed = playback.armed;
	view.paused = playback.paused;
	view.divisor = playback.divisor;
	view.round = playback.round;
	view.cursor = playback.cursor;
	view.pad = playback.device == rt::Device::Pad;
	// Paused, slower, or with a loop set, the strip stays: the loop's marks are
	// on it. So does a takeover's round that is over: it waits on Retry.
	const bool held = playback.paused || playback.seek.loop != rt::LoopPhase::Off || playback.takeover == sf4e::takeover::Phase::RoundOver;
	view.stripAlpha = rt::StripAlpha(held, playback.divisor, shell.takenAt < 0 ? -1 : now - shell.takenAt);
	view.unavailable = shell.refusedAt >= 0 && now - shell.refusedAt < rt::kChipSeconds;
	view.seek = playback.seek;
	view.meterOffered = false;
	view.takeoverOffered = true;
	view.takeover = playback.takeover;
	view.plan = playback.plan;
	view.stopOffered = true;
	sf4e::ui::DrawReplayStrip(view);
}

// Render thread, before the frame: the fonts at the picture's scale and the
// player's interface size.
bool ApplyScale(float pictureScale)
{
	float interfaceScale = 1.f;
	if (EmberRuntimeRunning()) {
		const auto& preferences = facade::GetRuntimeSnapshotShared()->preferences;
		interfaceScale = preferences.interfaceScale * (preferences.tvMode ? 1.25f : 1.f);
	}
	return sf4e::ui::ApplyTheme(pictureScale, interfaceScale);
}

// Render thread, before ImGui's frame: where the game is, the opens the pads
// asked for, and the pad's menu buttons.
void BeginFrame()
{
	Shell& shell = TheShell();
	if (!EmberRuntimeRunning()) {
		shell.frame.reset();
		return;
	}
	shell.frame = facade::GetPresentationSnapshotShared();
	const Snapshot& snapshot = *shell.frame->runtime;
	const bool focused = overlay::GameWindowFocused();
	auto& presentation = shell.presentation;
	// Hidden until the game's main menu: the title and boot are the game's.
	if (!shell.started) {
		shell.started = true;
		presentation.Close("Start or F10 opens Ember");
	}
	presentation.Update(snapshot.menuContext, snapshot.session.match, snapshot.offlineRequested, focused);
	// Entering the game's main menu opens Ember, as SF4 Ember's overlay
	// opens over its main menu: at boot, and back from SFV's own offline
	// modes. Closed there with Start or F10, it stays closed until the menu
	// is entered again. Held until Ember can show (the runtime may still be
	// starting on the menu's first frames).
	const bool atMenu = snapshot.menuContext == input::MenuContext::MainMenu;
	if (atMenu && !shell.atMenu) shell.menuOpenPending = true;
	if (!atMenu) shell.menuOpenPending = false;
	shell.atMenu = atMenu;
	if (shell.menuOpenPending && presentation.Available()) {
		shell.menuOpenPending = false;
		if (!presentation.Visible()) presentation.Open("the main menu");
	}
	// Watch now: Ember's menu gets out of the way as the replay's battle is
	// launched, and comes back on the Replays screen when the main menu does
	// (SfvReplays), as SF4's overlay does around the game's battle log.
	if (snapshot.replays.logOpens != shell.logOpensSeen) {
		shell.logOpensSeen = snapshot.replays.logOpens;
		presentation.Close("a replay started");
	}
	if (snapshot.replays.returns != shell.returnsSeen) {
		shell.returnsSeen = snapshot.replays.returns;
		presentation.Open("the replay ended");
		shell.host.Shell().ShowReplays();
	}
	// The events Ember's menu opens for by itself, as SF4's overlay opens it
	// (ShellHost::Summon): the WIN of a room game this PC fought (RoomBattle
	// holds it), a Discord invite, room, replay and connect links, and a
	// Training call, which the shell turns to the player's table.
	shell.host.Summon(snapshot, presentation.Available(), [&](const char* why) { presentation.Open(why); });
	// Home's Training row: the game's main menu goes to Ember's Training
	// select, as SF4's Training item leads there (SfvTraining's Request).
	if (presentation.Available() && TakeTrainingSelectRequest()) {
		presentation.Open("Training select");
		shell.host.Shell().ShowTraining();
	}
	// Back to room from Training (F10, or the controls' row): the main menu
	// opens Ember on the room, not on the Training select it was left at, as
	// SF4's overlay reopens it (OverlayPresentation's reopen after a game).
	if (presentation.Available() && TakeTrainingRoomReturn()) {
		presentation.Open("back to the room");
		shell.host.Shell().ShowPlay();
	}
	shell.openRequest = s_menuPads.Take();
	if (shell.openRequest.kind == sf4e::ui::MenuPads::Kind::Controls) {
		switch (input::AnswerStart(presentation.Visible(), snapshot.menuContext, shell.host.Shell().TextEntryOpen())) {
		case input::StartAnswer::Open: presentation.Open("Start"); break;
		case input::StartAnswer::Close: presentation.Close("Start"); break;
		case input::StartAnswer::None: break;
		}
	}
	// The pointer, as SF4 Ember's overlay keeps it: a room game this copy fights
	// hides it as it starts (HiddenPointer), a pad press hides it anywhere else
	// Ember draws (PadPointer, keys never do), and the mouse moving shows it
	// again. A game this copy only watches keeps it shown and free, so it can
	// leave for another monitor, and no press hides it there. Ember owns it
	// while its menu is shown and while it is hidden (the game's own cursor
	// handling would put the arrow back on every mouse move).
	const bool watched = snapshot.watchedGame.Active();
	const bool fought = sf4e::netplay::Fighting(snapshot.session.match) && !snapshot.practiceMatch && !watched;
	const ImVec2 mouse = ImGui::GetIO().MousePos;
	const auto at = ImGui::IsMousePosValid(&mouse) ? std::optional<sf4e::ui::MovedPointer::Point>({mouse.x, mouse.y}) : std::nullopt;
	const bool fightHides = shell.fightPointer.Hidden(fought, at);
	const bool padHides = shell.padPointer.Hidden(focused && !watched && snapshot.padHeld, at);
	shell.hideCursor = focused && (fightHides || padHides);
	if (watched) sf4e::ui::ShowFreeCursor();
	else sf4e::ui::SetOverlayCursorOwnership((focused && (presentation.Visible() || TrainingControls().Open())) || shell.hideCursor);
	// The shell navigates by its own rows, not ImGui's spatial navigation.
	ImGui::GetIO().ConfigFlags &= ~(ImGuiConfigFlags_NavEnableGamepad | ImGuiConfigFlags_NavEnableKeyboard);
	// The pad drives Training's lab controls as it drives the shell.
	shell.navigation.Update(snapshot.menuController, input::ControllerMenuAvailable(snapshot.menuContext),
		presentation.Visible() || TrainingControls().Open(), snapshot.inputCapture == input::Capture::Idle);
}

void PublishStatus(Shell& shell)
{
	ShellStatus status;
	status.shown = shell.presentation.Visible();
	status.why = shell.presentation.Why();
	sf4e::ui::MenuNavigation& navigation = shell.host.Shell().Navigation();
	status.screen = navigation.Screen();
	status.focus = navigation.Focus();
	const SfvShellGame::PickPlace pick = shell.game.LastPickPlace();
	status.pickPage = pick.page;
	status.pickFocus = pick.focus;
	if (const std::optional<int> fighter = sf4e::ui::RowKey<int>(pick.focus, "fighter-")) status.pickCode = FighterCode(*fighter);
	status.pickDummy = pick.dummy;
	status.pickText = PickText(CurrentPick());
	status.pickRandom = PickRandom();
	status.pickEleven = PickEleven();
	if (shell.frame) {
		const Snapshot& snapshot = *shell.frame->runtime;
		status.deviceType = snapshot.menuController.deviceType;
		status.deviceIndex = snapshot.menuController.deviceIndex;
		status.sampleConnected = snapshot.menuController.connected;
		status.sampleButtons = snapshot.menuController.buttons;
		status.capture = static_cast<int>(snapshot.inputCapture);
		status.context = static_cast<int>(snapshot.menuContext);
	}
	status.navigationAvailable = shell.navigation.Available();
	status.navigationButtons = shell.navigation.Buttons();
	status.focused = overlay::GameWindowFocused();
	std::lock_guard lock(s_statusMutex);
	s_status = std::move(status);
}

// "SFV Ember / F10 or Start" over the game's main menu for its first seconds
// each time the menu is the game's alone again, as SF4 Ember's overlay shows
// it (OverlayLayers), unless the player turned Help's Show shortcut hint off.
// On the process clock: ImGui's restarts with a device reset.
void DrawOpenHint(const Snapshot& snapshot, const sf4e::ui::OverlayPresentation& presentation)
{
	static sf4e::ui::TimedHint hint(sf4e::ui::ShortcutHintSeconds);
	const bool due = snapshot.preferences.showShortcutHint && presentation.Available() && !presentation.Visible();
	sf4e::ui::DrawShortcutHint(sf4e::ui::ShortcutHintAlpha(hint.Left(due, GetTickCount64() / 1000.0)));
}

// Render thread, inside ImGui's frame: the shell shown, or its hidden work.
overlay::OverlayUi::Shown Draw()
{
	Shell& shell = TheShell();
	s_watching = shell.frame && shell.frame->runtime->watchedGame.Active();
	if (!shell.frame) return {};
	const Snapshot& snapshot = *shell.frame->runtime;
	auto& presentation = shell.presentation;
	// The quick lines asked for since the last frame: sent below while Ember is
	// hidden, dropped while it is shown rather than sent after their moment.
	const unsigned quickLines = sf4e::overlay::FightChat().TakeQuickLines();
	if (ImGui::IsKeyPressed(ImGuiKey_F10, false)) presentation.Toggle("F10");
	sf4e::ui::SetMenuInput({shell.navigation.Buttons(), ImGui::GetTime()});
	// The runtime fills the sample only while the pad can drive the menu; a
	// frame it did not fill leaves the prompts as they were.
	if (snapshot.menuController.deviceType >= 0)
		sf4e::ui::SetMenuGlyphs(snapshot.menuController.deviceType, snapshot.menuController.menu, snapshot.promptBrand);
	if (shell.hideCursor) ImGui::SetMouseCursor(ImGuiMouseCursor_None);
	if (presentation.Reopened()) shell.host.Shell().ShowPlay();
	// Under the shell: the match HUD, or only its notices while the shell is open.
	const sf4e::ui::MatchStripBox strip = DrawSfvMatchHud(*shell.frame, presentation.Visible());
	// Over SFV's Training battle: the room line and the call's banner. A member
	// waiting there from a room has F10 as the way back to it (the game never
	// sees it, as at the main menu where it is Ember's menu's).
	const sf4e::ui::TrainingRoomStatus trainingRoom =
		DrawSfvTraining(*shell.frame, presentation.Visible(), shell.host.Shell().UnreadChat(), overlay::GameWindowFocused());
	DrawReplayControls(shell, snapshot, presentation.Visible());
	// The artwork behind the shell's pages only while it is shown over the
	// game's main menu, with no game being played, watched or replayed: never
	// over a battle, a loading screen or the WIN (SfvBackdrop). A room whose
	// last game is over is back at the menu (PostMatch lasts until the next
	// game), so it counts.
	const bool artwork = sfve::backdrop::Allowed({presentation.Visible(), snapshot.menuContext == input::MenuContext::MainMenu,
		sf4e::netplay::Fighting(snapshot.session.match), snapshot.watchedGame.Active(), snapshot.replays.playback.playback});
	BackdropFrame(artwork, shell.host.Shell().Navigation().Screen());
	const double now = ImGui::GetTime();
	if (presentation.Visible() != shell.wasShown) shell.changedAt = now;
	const float fade = FadeProgress(now - shell.changedAt);
	// Fight chat over a room's game (SfvFightChat), which the shell draws shown
	// or hidden, off the match HUD's strip.
	const sf4e::ui::FightChatSeat chatSeat = FightChatSeatOf(*shell.frame, presentation.Visible(), strip);
	if (presentation.Visible()) {
		const FadeScope scope;
		const char* close = shell.host.Draw(snapshot, shell.frame->netplay, shell.navigation, shell.game, {}, chatSeat);
		scope.Apply(fade);
		if (close) presentation.Close(close);
	} else {
		shell.host.Background(snapshot, shell.game, quickLines, chatSeat);
		DrawOpenHint(snapshot, presentation);
		// The shell's ground going, over the game it uncovers.
		if (fade < 1.f) {
			const ImGuiViewport* viewport = ImGui::GetMainViewport();
			ImGui::GetBackgroundDrawList()->AddRectFilled(viewport->Pos,
				ImVec2(viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y),
				sf4e::ui::palette::InkAt(static_cast<int>(sf4e::ui::WindowGroundAlpha * 255 * (1.f - fade) + .5f)));
		}
	}
	s_menuPads.Publish(presentation.Visible(), shell.openRequest);
	// Back to room or Character select on the prompt: the held WIN's decline.
	NoteShellLeftPrompt(shell.host.Shell().PostMatchLeft());
	if (presentation.Visible() != shell.wasShown) {
		shell.wasShown = presentation.Visible();
		shell.changedAt = now; // a close from the shell's own Draw too
		mod::Log("shell: %s (%s), room %s, match %s", shell.wasShown ? "shown" : "hidden", presentation.Why(),
			input::RoomStateName(snapshot.session.room), input::MatchStateName(snapshot.session.match));
	}
	PublishStatus(shell);
	// The keys and the mouse are Ember's while its shell is shown, while
	// Training's lab controls are open and while a fight's message box is, as
	// SF4 Ember's overlay captures them (input::CapturesInput): the controls
	// move with the arrows, Enter and Esc, which SFV would also take as the
	// fighter's moves and its pause, and what is typed in the box is the box's.
	return {CapturesInput(presentation.Visible()), presentation.Available() ? sf4e::ui::F10Owner::Menu :
		trainingRoom.InRoom() ? sf4e::ui::F10Owner::RoomTraining : sf4e::ui::F10Owner::Game};
}

// Game thread, for each pad state the game reads: Start on the gameplay pad
// asks for the shell, and the shell keeps the pads while it holds them or the
// game's menu is locked.
bool TakesPad(unsigned long slot, unsigned short buttons)
{
	if (!EmberRuntimeRunning()) return false;
	// A replay's battle plays the recording's inputs, and SFV's own pause
	// menu has no place over it: every pad is the playback's controls
	// (SfvReplays reads them from XInputHooks' record). While a player has a
	// fighter of it, the game reads the pads, as the fighter's input is pad 0
	// as the game computes it, but while the shell holds them; the takeover's
	// own gesture is Back, which is no button of the battle's input.
	if (PlaybackRunning()) return !PlaybackTakenOver() || s_menuPads.Holds();
	const auto snapshot = facade::GetRuntimeSnapshotShared();
	const input::Device& device = snapshot->inputDevice;
	if (device.type == input::PadXInput && device.index == (int)slot) {
		// Where the game is, once per pad update: the gameplay pad's read.
		s_menuPads.Place(snapshot->menuContext, sf4e::netplay::Fighting(snapshot->session.match));
		static input::StartPress start;
		const bool allowed = input::ControllerOpensMenu(snapshot->menuContext) && snapshot->inputCapture == input::Capture::Idle;
		if (start.Update(allowed, input::xinput::Physical(buttons)) &&
			(overlay::GameWindowFocused() || s_menuPads.StartOpens())) {
			s_menuPads.Request(sf4e::ui::MenuPads::Kind::Controls);
		}
		// Go now on Training's call: a fresh View, while neither Ember's menu
		// nor the game's pause menu has the pad, is the call's alone (the
		// library's GoNowGate takes it only while a call is offered); the
		// game never sees it (the overlay hides it until it is released).
		static bool viewHeld = false;
		const bool view = (buttons & kXInputView) != 0;
		const bool fresh = view && !viewHeld;
		viewHeld = view;
		if (fresh && snapshot->menuContext == input::MenuContext::OfflineTraining &&
			input::TrainingGoNow().Press(input::GoNowGate::Source::Pad, !s_menuPads.Holds() && !TrainingPaused())) {
			mod::Log("shell: go now on the Training call (the pad's View)");
			return true;
		}
		// Training's lab: its controls hold the pad, and the chord's Start is theirs.
		if (snapshot->menuContext == input::MenuContext::OfflineTraining &&
			TrainingTakesPad(buttons, overlay::GameWindowFocused()))
			return true;
	}
	return s_menuPads.Holds() || NativeMenuLocked(*snapshot);
}

// The window's thread, for each key message after ImGui has seen it: who
// keeps it from the game now (KeepsKeyFromGame).
bool TakesKey(unsigned message, unsigned key)
{
	KeyboardHolders holders;
	holders.playback = PlaybackRunning();
	holders.takeover = PlaybackTakenOver();
	if (EmberRuntimeRunning()) {
		if (const auto snapshot = facade::GetRuntimeSnapshotShared()) holders.menuLocked = NativeMenuLocked(*snapshot);
	}
	return KeepsKeyFromGame(holders, message, key);
}

// Game thread, for each message to the game's window: go now's Enter on
// Training's call, while the window has the focus and neither Ember's menu
// nor the game's pause menu has the keys (the library's GoNowKey decides);
// then fight chat's keys. A fight's message box goes with the focus, as
// SF4's does.
bool TakesMessage(unsigned message, unsigned long long w, long long l)
{
	if (message == WM_ACTIVATEAPP && !w) {
		s_goNowKey.Reset();
		sf4e::overlay::FightChat().Box().Offer(0);
	}
	if (message == WM_ACTIVATEAPP) TrainingFocus(w != 0);
	if (!EmberRuntimeRunning()) return false;
	// Replay files dropped on the game's window go to Import replay, which
	// takes them in once Ember's menus are in front (WindowFound).
	if (message == WM_DROPFILES) {
		facade::HandReplayFiles(sf4e::platform::ReadDroppedFiles(reinterpret_cast<void*>(w)));
		return true;
	}
	// Alt+Enter, the switch to and from exclusive full screen, stalls the
	// game's loop; while this copy watches a stream it would fall behind P1's
	// backlog limit and be dropped, so the game never sees it then, as SF4's
	// window procedure keeps it (ui::KeepsAltEnter).
	if (sf4e::ui::KeepsAltEnter(message, static_cast<WPARAM>(w), static_cast<LPARAM>(l), s_watching)) return true;
	const bool free = overlay::GameWindowFocused() && !s_menuPads.Holds() && !TrainingPaused();
	if (s_goNowKey.Take(message, static_cast<WPARAM>(w), static_cast<LPARAM>(l), input::TrainingGoNow(), free)) {
		if (message == WM_KEYDOWN) mod::Log("shell: go now on the Training call (Enter)");
		return true;
	}
	// Fight chat's keys while nothing of Ember's holds the window's (the
	// library's FightChatInput decides): in a fight this copy plays, F1 to F4
	// send a quick line, and where the box is offered its key opens it.
	return sf4e::overlay::FightChat().TakeKey(message, w, l, overlay::GameWindowFocused() && !CapturesInput(s_menuPads.Holds()));
}

// The game's window: Import replay's picker opens over it (and not over an
// exclusive full screen), and it takes replay files dropped on it.
void WindowFound(void* window, bool exclusiveFullScreen)
{
	facade::NoteGameWindow(window);
	facade::NoteExclusiveFullScreen(exclusiveFullScreen);
	sf4e::platform::AcceptDroppedFiles(window, true);
}

std::string StatusJson()
{
	std::lock_guard lock(s_statusMutex);
	return "{\"shown\":" + std::string(s_status.shown ? "true" : "false") + ",\"why\":" + mod::JsonString(s_status.why) +
		",\"screen\":" + mod::JsonString(s_status.screen) + ",\"focus\":" + mod::JsonString(s_status.focus) +
		",\"pick\":{\"page\":" + mod::JsonString(s_status.pickPage) + ",\"focus\":" + mod::JsonString(s_status.pickFocus) +
		",\"code\":" + mod::JsonString(s_status.pickCode) +
		",\"dummy\":" + (s_status.pickDummy ? "true" : "false") + ",\"stored\":" + mod::JsonString(s_status.pickText) +
		",\"random\":" + (s_status.pickRandom ? "true" : "false") + ",\"eleven\":" + (s_status.pickEleven ? "true" : "false") + "}" +
		",\"input\":{\"device\":[" + std::to_string(s_status.deviceType) + "," + std::to_string(s_status.deviceIndex) +
		"],\"capture\":" + std::to_string(s_status.capture) + ",\"context\":" + std::to_string(s_status.context) +
		",\"sample\":" + (s_status.sampleConnected ? std::to_string(s_status.sampleButtons) : std::string("null")) +
		",\"navigation\":" + (s_status.navigationAvailable ? std::to_string(s_status.navigationButtons) : std::string("null")) +
		",\"focused\":" + (s_status.focused ? "true" : "false") + "}}";
}

} // namespace

bool ShellTakesPads()
{
	return s_menuPads.Takes();
}

bool KeepsKeyFromGame(const KeyboardHolders& holders, unsigned message, unsigned key)
{
	if (holders.menuLocked && message == WM_KEYDOWN) return true;
	if (!holders.playback || (message != WM_KEYDOWN && message != WM_KEYUP)) return false;
	// The transport's keys, the takeover's and Esc. The seeks' are pressed for
	// the playback only while the recording plays, as a taken fighter may be
	// played with them; their releases always reach the game, so that one held
	// as a takeover ends is let go there.
	const bool control = (key >= VK_F1 && key <= VK_F4) || (key >= VK_F6 && key <= VK_F8) || key == VK_ESCAPE;
	return control || (!holders.takeover && message == WM_KEYDOWN && sf4e::replaytransport::SeekKey(key));
}

void InstallEmberShell()
{
	InstallSfvArt();
	InstallSfvBackdrop();
	InstallSfvHud();
	InstallSfvTrainingHost();
	InstallSfvPickStore();
	// Random on the board (SfvRandomFighter): each frame the runtime hears
	// whether the pick is Random, and a roll it made becomes the stored pick.
	mod::RunEachGameFrame([] {
		if (!EmberRuntimeRunning()) return true;
		NoteRandomFighter(PickRandom());
		if (const auto snapshot = facade::GetRuntimeSnapshotShared()) FollowRandomFighter(*snapshot);
		return true;
	});
	// Fight chat's pad (SfvFightChat): each frame, before the battle's, the
	// quick line chord on the gameplay pad, and what the fight's input gives
	// up to Ember (mod/FightInputHold.hxx).
	mod::RunEachGameFrame([] {
		UpdateFightChatPad(CapturesInput(s_menuPads.Holds()));
		return true;
	});
	mod::RegisterStatus("shell", StatusJson);
	overlay::OverlayUi ui;
	ui.applyScale = ApplyScale;
	ui.beginFrame = BeginFrame;
	ui.draw = Draw;
	ui.takesPad = TakesPad;
	// During a replay's playback its keys are Ember's (F1 to F4, F6 to F8,
	// Esc, and but while a fighter is taken the seeks': comma, Left, Right,
	// Home, L), kept from the game as SF4's window procedure keeps them
	// (KeepsKeyFromGame); in a room the game's main menu gets no key press, as
	// it gets no pad.
	ui.takesKey = TakesKey;
	ui.takesMessage = TakesMessage;
	ui.windowFound = WindowFound;
	// The overlay gone from the game's swap chain, as SF4's display reset: a
	// fight's message box closes, so it holds neither the keys nor the fighter.
	ui.detached = [] { sf4e::overlay::FightChat().Box().Offer(0); };
	overlay::SetOverlayUi(std::move(ui));
}

} // namespace sfve::adapter
