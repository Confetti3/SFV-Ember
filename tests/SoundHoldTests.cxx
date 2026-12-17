// The sound-device hold's rules (mod/SoundHold.hxx): which Windows
// notifications are logged and which take the game's sound lock, apart from
// COM and an audio device; and the lock and unlock sites in the build table,
// with Polarity's signatures.

#include <doctest/doctest.h>

#include "mod/SoundHold.hxx"
#include "mod/SfvOffsets.hxx"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <utility>

using namespace sfve::mod;

namespace {

SoundEvent DefaultChanged(std::wstring id, SoundFlow flow = SoundFlow::Render, SoundRole role = SoundRole::Console)
{
	return {SoundEventKind::DefaultChanged, flow, role, SoundState::Unknown, std::move(id)};
}

SoundEvent StateChanged(std::wstring id, SoundState state, SoundFlow flow = SoundFlow::Render)
{
	return {SoundEventKind::StateChanged, flow, SoundRole::Console, state, std::move(id)};
}

SoundEvent Added(std::wstring id, SoundFlow flow)
{
	return {SoundEventKind::Added, flow, SoundRole::Console, SoundState::Unknown, std::move(id)};
}

SoundEvent Removed(std::wstring id)
{
	return {SoundEventKind::Removed, SoundFlow::Unknown, SoundRole::Console, SoundState::Unknown, std::move(id)};
}

int32_t Rel32(const uint8_t* at)
{
	int32_t value = 0;
	std::memcpy(&value, at, sizeof(value));
	return value;
}

} // namespace

TEST_CASE("a default output change is logged and held once; the same id again is ignored")
{
	SoundPolicy policy;
	policy.SetDefault(L"speakers");
	const SoundDecision first = policy.Decide(DefaultChanged(L"headphones"));
	CHECK(first.log);
	CHECK(first.hold);
	CHECK(policy.Default() == L"headphones");
	// Windows can announce the same change twice: the repeat neither logs nor
	// holds (Polarity a09d86c).
	const SoundDecision repeat = policy.Decide(DefaultChanged(L"headphones"));
	CHECK_FALSE(repeat.log);
	CHECK_FALSE(repeat.hold);
	CHECK(policy.Default() == L"headphones");
	// A switch to another output is a new change and holds again.
	const SoundDecision next = policy.Decide(DefaultChanged(L"speakers"));
	CHECK(next.log);
	CHECK(next.hold);
	CHECK(policy.Default() == L"speakers");
}

TEST_CASE("a default change naming no output is held, once")
{
	SoundPolicy policy;
	policy.SetDefault(L"speakers");
	const SoundDecision gone = policy.Decide(DefaultChanged(L""));
	CHECK(gone.log);
	CHECK(gone.hold);
	CHECK(policy.Default().empty());
	const SoundDecision again = policy.Decide(DefaultChanged(L""));
	CHECK_FALSE(again.log);
	CHECK_FALSE(again.hold);
}

TEST_CASE("a capture device or another role's default change is ignored")
{
	SoundPolicy policy;
	policy.SetDefault(L"speakers");
	for (SoundFlow flow : {SoundFlow::Capture, SoundFlow::Unknown}) {
		const SoundDecision d = policy.Decide(DefaultChanged(L"microphone", flow));
		CHECK_FALSE(d.log);
		CHECK_FALSE(d.hold);
	}
	const SoundDecision otherRole = policy.Decide(DefaultChanged(L"headset", SoundFlow::Render, SoundRole::Communications));
	CHECK_FALSE(otherRole.log);
	CHECK_FALSE(otherRole.hold);
	const SoundDecision captureState = policy.Decide(StateChanged(L"microphone", SoundState::Unplugged, SoundFlow::Capture));
	CHECK_FALSE(captureState.log);
	CHECK_FALSE(captureState.hold);
	const SoundDecision addedInput = policy.Decide(Added(L"microphone", SoundFlow::Capture));
	CHECK_FALSE(addedInput.log);
	CHECK_FALSE(addedInput.hold);
	// None of them was taken for a new default output.
	CHECK(policy.Default() == L"speakers");
}

TEST_CASE("unplugging or disabling an output is logged and held")
{
	for (SoundState state : {SoundState::Unplugged, SoundState::Disabled, SoundState::NotPresent}) {
		SoundPolicy policy;
		policy.SetDefault(L"headphones");
		const SoundDecision d = policy.Decide(StateChanged(L"headphones", state));
		CHECK(d.log);
		CHECK(d.hold);
	}
}

TEST_CASE("a render output's state change holds even when it is not the default output")
{
	// Polarity's AudioProcess holds for an output's state change, whatever
	// endpoint it is; the dedupe is only for the default output's id.
	SoundPolicy policy;
	policy.SetDefault(L"speakers");
	const SoundDecision other = policy.Decide(StateChanged(L"headphones", SoundState::Active, SoundFlow::Render));
	CHECK(other.log);
	CHECK(other.hold);
}

TEST_CASE("a device added or removed is logged, never held; a device with no output flow is ignored")
{
	SoundPolicy policy;
	policy.SetDefault(L"speakers");
	const SoundDecision added = policy.Decide(Added(L"headphones", SoundFlow::Render));
	CHECK(added.log);
	CHECK_FALSE(added.hold);
	const SoundDecision removed = policy.Decide(Removed(L"headphones"));
	CHECK(removed.log);
	CHECK_FALSE(removed.hold);
	const SoundDecision unknownAdded = policy.Decide(Added(L"disc", SoundFlow::Unknown));
	CHECK_FALSE(unknownAdded.log);
	CHECK_FALSE(unknownAdded.hold);
	const SoundDecision unknownState = policy.Decide(StateChanged(L"disc", SoundState::Unplugged, SoundFlow::Unknown));
	CHECK_FALSE(unknownState.log);
	CHECK_FALSE(unknownState.hold);
}

TEST_CASE("the sound lock and unlock sites are in the build table with Polarity's bytes")
{
	CHECK(sfv::kSoundLock.rva == 0x914F8);
	CHECK(sfv::kSoundUnlock.rva == 0x91514);
	const uint8_t lockBytes[16] = {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x0D, 0xB5, 0x07, 0xD5, 0x03, 0xE8, 0xBC, 0xC7, 0x08, 0x00};
	const uint8_t unlockBytes[16] = {0x48, 0x8B, 0x0D, 0x9D, 0x07, 0xD5, 0x03, 0xFF, 0x0D, 0x93, 0x07, 0xD5, 0x03, 0xE9, 0xF6, 0xC7};
	CHECK(std::equal(std::begin(lockBytes), std::end(lockBytes), std::begin(sfv::kSoundLock.bytes)));
	CHECK(std::equal(std::begin(unlockBytes), std::end(unlockBytes), std::begin(sfv::kSoundUnlock.bytes)));
	const GameBuild* build = sfv::VerifiedBuild();
	for (const CodeSite* site : {&sfv::kSoundLock, &sfv::kSoundUnlock}) {
		CHECK(std::any_of(build->sites, build->sites + build->siteCount,
			[site](const CodeSite& listed) { return listed.rva == site->rva; }));
	}
}

TEST_CASE("the hold requires a verified armed build and the game's sound object")
{
	int sound = 0;
	const void* present = &sound;
	CHECK(SoundHoldReadiness(true, true, present) == SoundHoldOutcome::Hold);
	// Before the game's initializer stores the sound object, an output
	// change is only logged.
	CHECK(SoundHoldReadiness(true, true, nullptr) == SoundHoldOutcome::SoundNotUp);
	// An unverified build never holds, whatever the object; nor does a
	// disarmed hold (the game's exit).
	CHECK(SoundHoldReadiness(false, true, present) == SoundHoldOutcome::Skip);
	CHECK(SoundHoldReadiness(false, true, nullptr) == SoundHoldOutcome::Skip);
	CHECK(SoundHoldReadiness(false, false, present) == SoundHoldOutcome::Skip);
	CHECK(SoundHoldReadiness(true, false, present) == SoundHoldOutcome::Skip);
}

TEST_CASE("the sound lock and unlock load the same sound object global")
{
	// Both instructions are `mov rcx, [rip+disp]`: the next instruction is 7
	// bytes after the mov, and the displacement is in the CodeSite bytes
	// that BuildCheck verifies. The computed targets are 0x3DE1CB8.
	const uint32_t lockTarget = sfv::kSoundLock.rva + 4 + 7 + static_cast<uint32_t>(Rel32(sfv::kSoundLock.bytes + 7));
	CHECK(lockTarget == sfv::kSoundObject);
	const uint32_t unlockTarget = sfv::kSoundUnlock.rva + 7 + static_cast<uint32_t>(Rel32(sfv::kSoundUnlock.bytes + 3));
	CHECK(unlockTarget == sfv::kSoundObject);
	CHECK(sfv::kSoundObject == 0x3DE1CB8);
}
