#pragma once

// Ember's Training lab over SFV's Training battle, on the overlay's side: the
// library's lab controls (F6, or the pad's View held with Start, as SF4
// Ember's), its HUD (the frame meter as the player set it, the recording
// strip, the input displays, the strip of keys; F5 hides it), F7 Record and
// F8 Play, and the hitboxes' switch, all over SfvTrainingLab
// (docs/design/beta10/training.md). The pages are the library's, offered by
// SFV's Capabilities::trainingFeatures: recording, input history, frame data,
// HUD and hitboxes, the dummy's reply. SFV's own pause menu keeps the game's
// dummy settings, its own recording and its position reset.

#include "common/TrainingPad.hxx"
#include "ui/TrainingInRoom.hxx"

namespace sfve::adapter {

// The lab's settings folder and what SFV's lab offers, and the pipe's
// "traininglab" command. Once, from the shell's install.
void InstallSfvTrainingHost();

// Render thread, each frame inside ImGui's: the lab's keys, controls and HUD
// over the Training battle (available), under neither Ember's menu nor the
// game's pause menu; outside the battle the controls close.
// `room`: where the member stands while the battle is a room's Training
// (empty otherwise), which gives the controls' Back to room row, the HUD's F10
// hint and F10 itself.
void DrawSfvTrainingLab(bool available, bool shellShown, bool paused, bool focused, bool called,
	const sf4e::ui::TrainingRoomStatus& room);

// The lab's controls: while open they hold the pad and the pointer as
// Ember's menu does, one of the owners of the game's input
// (input::CapturesInput). Any thread.
const sf4e::input::TrainingControls& TrainingControls();

// Game thread, each read of the gameplay pad in Training: the chord that
// opens the controls (View held, then Start), or on standby starts the
// recording. True when the game must not see this read (the chord's Start,
// which would open its pause menu).
bool TrainingTakesPad(unsigned short xinputButtons, bool focused);

// The window procedure's WM_ACTIVATEAPP: losing the focus closes the controls.
void TrainingFocus(bool focused);

// Training select's Hitboxes row: the lab's Hitboxes switch (the library's
// training.json), read and saved. Render thread.
bool TrainingHitboxesChosen();
bool ChooseTrainingHitboxes(bool shown);

} // namespace sfve::adapter
