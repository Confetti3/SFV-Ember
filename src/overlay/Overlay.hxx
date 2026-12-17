#pragma once

// The host for Ember's interface on SFV: ImGui drawn into the game's own
// frames, with keyboard, mouse and pads routed to it. The interface itself
// (Ember's shell, src/ember/SfvShell) is plugged in with SetOverlayUi; this
// file is only the SFV side: the renderer, its textures and the input.
//
// Drawing: SFV renders with Direct3D 11. The host hooks
// IDXGISwapChain::Present and ResizeBuffers (their code is shared by every
// swap chain, found through a throwaway one) and draws on the swap chain
// whose window is the game's, on the thread that presents. Once it draws, the
// game's swap chain's own vtable slot for Present leads to the overlay first,
// so a capture that hooks Present later (OBS) still sees Ember in the
// picture, as SF4 Ember's overlay is part of the game's frame. Once an
// interface is set, every presented frame is an ImGui frame: the interface
// runs its hidden work then too, and says whether it is shown.
//
// Threads: the game's window procedure and pad polling run on the game
// thread, Present on the engine's render thread. Window messages reach ImGui
// through Ember's Win32 input bridge, which the render thread applies at the
// start of its frame (ui/Win32InputBridge.hxx); ImGui is drawn only on the
// render thread. The ImGui context is made and its backends replaced under
// Ember's OverlayLifecycle, so a window message never meets a half-made one.
//
// Ember's pictures (ui/SelectionArt.hxx) load through a Direct3D 11 uploader
// on the game's device, from the mod's folder: assets/brand, assets/input and
// assets/flags, Ember's own art. SFV's fighters and stages are drawn from
// the game's own textures instead (ember/SfvArt), with nothing packaged.

#include "ui/Win32Input.hxx"

#include <imgui.h>

#include <functional>

namespace sfve::overlay {

struct OverlayUi {
	// Render thread, with the ImGui context current, before each frame: the
	// interface's fonts and style at the picture's scale (1 at 1080 lines of
	// height). True when it rebuilt the font atlas, which is then uploaded again.
	std::function<bool(float scale)> applyScale;
	// Render thread, after the backends' NewFrame and before ImGui's: the
	// frame's input that is not the window's (the pads).
	std::function<void()> beginFrame;
	// Render thread, inside the ImGui frame, every frame the game presents.
	struct Shown {
		// The interface takes the keys and the mouse (its menus are on screen):
		// with the game window's focus, they are its own.
		bool shown = false;
		// Who F10 is for now: the interface when it may show, the way back to
		// the room in a room's Training, else the game (ui/Win32Input.hxx).
		sf4e::ui::F10Owner f10 = sf4e::ui::F10Owner::Game;
	};
	std::function<Shown()> draw;
	// Game thread, for each pad state the game reads: the slot and its
	// XINPUT_GAMEPAD buttons. True keeps that state from the game, which then
	// sees an idle pad.
	std::function<bool(unsigned long slot, unsigned short buttons)> takesPad;
	// Game thread, for each message to the game's window, before ImGui and
	// the game see it: true keeps it from both (Training's go now on Enter,
	// SfvShell). Optional.
	std::function<bool(unsigned message, unsigned long long w, long long l)> takesMessage;
	// The window's thread, for each key message: true keeps it from the game
	// (ImGui has already seen it), as SF4 Ember keeps a replay's keys.
	std::function<bool(unsigned message, unsigned key)> takesKey;
	// Render thread, once the overlay draws on the game's window: the window,
	// and whether the game shows it in exclusive full screen. Optional.
	std::function<void(void* window, bool exclusiveFullScreen)> windowFound;
	// Render thread, when the overlay lets go of the game's swap chain (it
	// changed, or the overlay could not be set up on it): nothing of the
	// interface is on screen until the overlay draws again, so whatever it
	// holds over the game lets go now (SfvShell: a fight's message box).
	// Optional.
	std::function<void()> detached;
};

// Hooks the swap chain's Present and ResizeBuffers as one set
// (mod::CommitHookSet); false (logged) when they are not in, and then neither
// is. `rollsBack` is the mode's answer (mod::RollsBack): only then may Present
// skip a below-59 Hz display's vertical blank (PresentSync.hxx), and the
// caller decides because this layer does not see the mod's config.
bool InstallOverlay(bool rollsBack);

// The interface to show; until one is set the overlay draws nothing and the
// game keeps every input. Any thread, before or after the swap chain appears.
void SetOverlayUi(OverlayUi ui);

// The game's window has the focus (WM_ACTIVATEAPP). Any thread.
bool GameWindowFocused();

// Render thread, inside OverlayUi::draw: the frame being presented as it was
// before Ember drew on it, at `width` x `height` and opaque: the watched
// game's picture (overlay/WatchedFrame.hxx). Empty with no swap chain to draw
// on, or when it cannot be taken.
ImTextureID WatchedPicture(unsigned width, unsigned height);

// A function called on the render thread for every real Present (not
// DXGI_PRESENT_TEST) of any swap chain the hook sees, before the overlay draws
// and whether or not an interface is set: the photo booth's frame grab
// (overlay/FrameGrab.hxx) takes the clean back buffer there. `swapChain` is the
// IDXGISwapChain being presented, as an opaque pointer so this header needs no
// DXGI. Null clears it. Any thread; the tap runs on the render thread and must
// be quick. It only runs once InstallOverlay has hooked Present.
using PresentTap = std::function<void(void* swapChain)>;
void SetPresentTap(PresentTap tap);

// The overlay's view of the game's pad polling: called for each pad state
// the game reads (VirtualPads' filter). While the interface takes the pad
// (OverlayUi::takesPad) the game sees an idle one, and a button still held
// when it lets go stays hidden from the game until released.
void FilterGamePad(unsigned long user, void* xinputState);

} // namespace sfve::overlay
