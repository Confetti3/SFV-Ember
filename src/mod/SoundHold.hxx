#pragma once

// The sound output device: logged at start and on every change, and the
// game's sound updates held while it changes.
//
// The game's sound middleware (CRI) updates its voices on its own server
// thread, under its own lock (rva 0x914F8 takes it, 0x91514 lets it go; the
// handle is at 0x3DE1CB8). Inside that pass it calls XAudio2 2.7, which has
// faulted with a null read at XAudio2_7.dll+0x34C29 for players whose output
// device changes under it (Polarity's audio_devices.h). That is the suspicion
// our crash stacks (XAudio2_7.dll+0x34C29 called from the game's CRI pass)
// agree with; no trigger appears in the exported logs.
//
// The log gets the default output's kind, channels, sample rate and bits at
// start and whenever it changes, never the device's name. On a change to the
// default output or to an output's state, a helper thread takes the
// middleware's lock for 250 ms, so no voice update calls XAudio while Windows
// moves the stream. Windows can announce one default change twice; the same
// id is logged and held once.
//
// The rules live in SoundPolicy, apart from COM, so a test can drive them
// without an audio device. StartSoundHold runs from the mod's start; the hold
// is enabled only after BuildCheck verified this build's sites (SfvOffsets'
// kSoundLock and kSoundUnlock, with Polarity's signatures). A mismatched
// build stays log-only and calls nothing. The mod starts before the game's
// initializer has stored the CRI sound object (rva 0x3DE1CB8); each hold
// reads it, and while it is null an output change is only logged.

#include <string>
#include <utility>

namespace sfve::mod {

// One change Windows reports for an audio endpoint.
enum class SoundEventKind { DefaultChanged, StateChanged, Added, Removed };
enum class SoundFlow { Render, Capture, Unknown };
enum class SoundRole { Console, Multimedia, Communications };
enum class SoundState { Active, Disabled, NotPresent, Unplugged, Unknown };

struct SoundEvent {
	SoundEventKind kind = SoundEventKind::StateChanged;
	SoundFlow flow = SoundFlow::Unknown;
	SoundRole role = SoundRole::Console;
	SoundState state = SoundState::Unknown;
	std::wstring id; // the endpoint's id; empty when Windows names none
};

struct SoundDecision {
	bool log = false;
	bool hold = false;
};

// What a device change does now: nothing (the build is not verified or the
// hold was disarmed), a log that the game's sound is not up yet (the lock's
// object is null), or a hold.
enum class SoundHoldOutcome { Skip, SoundNotUp, Hold };

// The arming/readiness decision for one change. `soundObject` is the game's
// CRI sound object read once for this hold. Only a verified, still-armed
// build with the object present holds; an armed build without it does not.
inline SoundHoldOutcome SoundHoldReadiness(bool verified, bool armed, const void* soundObject)
{
	if (!verified || !armed) return SoundHoldOutcome::Skip;
	return soundObject ? SoundHoldOutcome::Hold : SoundHoldOutcome::SoundNotUp;
}

// The hold's rules, apart from COM (Polarity's audio_devices.cpp): a changed
// default render output is logged and held once per id; a render output's
// state change (unplugged, disabled, ...) is logged and held; a render output
// added is logged only; a device removed is logged only. A capture device,
// another role's default change and a state change or arrival with no output
// flow are ignored.
class SoundPolicy {
public:
	// The default output last seen: at start, or after a change.
	void SetDefault(std::wstring id) { default_ = std::move(id); }
	const std::wstring& Default() const { return default_; }

	SoundDecision Decide(const SoundEvent& event)
	{
		switch (event.kind) {
		case SoundEventKind::DefaultChanged:
			if (event.flow != SoundFlow::Render || event.role != SoundRole::Console || event.id == default_) return {};
			default_ = event.id;
			return {true, true};
		case SoundEventKind::StateChanged:
			return event.flow == SoundFlow::Render ? SoundDecision{true, true} : SoundDecision{};
		case SoundEventKind::Added:
			return event.flow == SoundFlow::Render ? SoundDecision{true, false} : SoundDecision{};
		case SoundEventKind::Removed:
			return {true, false};
		}
		return {};
	}

private:
	std::wstring default_;
};

// Starts the output-device listener, once, on a thread of its own. Logging
// runs from here; the hold waits for EnableSoundHold. The game's exit stops
// the thread (GameExit).
void StartSoundHold();

// After BuildCheck verified the build: lets the listener take the game's
// sound lock for kHoldMs on a change. A build whose sound sites do not match
// fails BuildCheck, so this is never called and the listener only logs.
void EnableSoundHold();

} // namespace sfve::mod
