// Adapted from Polarity (MIT, The Polarity Project): src/mod/audio_devices.cpp.

#include "mod/SoundHold.hxx"

#include "mod/GameExit.hxx"
#include "mod/GameImage.hxx"
#include "mod/GameMemory.hxx"
#include "mod/Log.hxx"
#include "mod/SfvOffsets.hxx"

#include <windows.h>

#include <initguid.h>

#include <mmdeviceapi.h>
#include <mmreg.h>

#include <atomic>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>

namespace sfve::mod {
namespace {

using SoundLockFn = void (*)();

// How long a change holds the game's sound updates.
constexpr DWORD kHoldMs = 250;
// Most changes that can wait in the queue at once: callbacks only queue, and
// a burst beyond this is dropped rather than growing without bound.
constexpr size_t kQueueLimit = 64;

std::mutex s_queueMutex;
std::deque<SoundEvent> s_queue;
HANDLE s_wake = nullptr;
HANDLE s_stop = nullptr;
std::atomic<bool> s_started{false};
std::atomic<bool> s_running{false};
std::atomic<bool> s_verified{false};
std::atomic<bool> s_armed{false};
std::atomic<bool> s_notUpLogged{false};
std::atomic<SoundLockFn> s_lock{nullptr};
std::atomic<SoundLockFn> s_unlock{nullptr};

SoundFlow FlowOf(EDataFlow flow)
{
	return flow == eRender ? SoundFlow::Render : SoundFlow::Capture;
}

SoundRole RoleOf(ERole role)
{
	switch (role) {
	case eConsole: return SoundRole::Console;
	case eMultimedia: return SoundRole::Multimedia;
	default: return SoundRole::Communications;
	}
}

SoundState StateOf(DWORD state)
{
	switch (state) {
	case DEVICE_STATE_ACTIVE: return SoundState::Active;
	case DEVICE_STATE_DISABLED: return SoundState::Disabled;
	case DEVICE_STATE_NOTPRESENT: return SoundState::NotPresent;
	case DEVICE_STATE_UNPLUGGED: return SoundState::Unplugged;
	default: return SoundState::Unknown;
	}
}

const char* FormFactorName(UINT factor)
{
	switch (factor) {
	case RemoteNetworkDevice: return "network";
	case Speakers: return "speakers";
	case LineLevel: return "line out";
	case Headphones: return "headphones";
	case Headset: return "headset";
	case Handset: return "handset";
	case SPDIF: return "S/PDIF";
	case DigitalAudioDisplayDevice: return "HDMI or DisplayPort";
	default: return "unknown kind";
	}
}

const char* StateName(SoundState state)
{
	switch (state) {
	case SoundState::Active: return "active";
	case SoundState::Disabled: return "disabled";
	case SoundState::NotPresent: return "not present";
	case SoundState::Unplugged: return "unplugged";
	default: return "unknown state";
	}
}

void Queue(SoundEvent event)
{
	{
		std::lock_guard<std::mutex> lock(s_queueMutex);
		if (s_queue.size() < kQueueLimit) s_queue.push_back(std::move(event));
	}
	if (s_wake) SetEvent(s_wake);
}

// Callbacks come on Windows' threads and only queue: the helper thread does
// the rest, since a callback must not block.
class Listener final : public IMMNotificationClient {
public:
	ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }

	ULONG STDMETHODCALLTYPE Release() override { return --refs_; }

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override
	{
		if (iid == __uuidof(IUnknown) || iid == __uuidof(IMMNotificationClient)) {
			*out = static_cast<IMMNotificationClient*>(this);
			AddRef();
			return S_OK;
		}
		*out = nullptr;
		return E_NOINTERFACE;
	}

	HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR id) override
	{
		Queue({SoundEventKind::DefaultChanged, FlowOf(flow), RoleOf(role), SoundState::Unknown, id ? id : L""});
		return S_OK;
	}

	HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR id, DWORD state) override
	{
		Queue({SoundEventKind::StateChanged, SoundFlow::Unknown, SoundRole::Console, StateOf(state), id ? id : L""});
		return S_OK;
	}

	HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR id) override
	{
		Queue({SoundEventKind::Added, SoundFlow::Unknown, SoundRole::Console, SoundState::Unknown, id ? id : L""});
		return S_OK;
	}

	HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR id) override
	{
		Queue({SoundEventKind::Removed, SoundFlow::Unknown, SoundRole::Console, SoundState::Unknown, id ? id : L""});
		return S_OK;
	}

	HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

private:
	std::atomic<ULONG> refs_{1};
};

Listener s_listener;

struct OutputDescription {
	SoundFlow flow = SoundFlow::Unknown;
	std::string text; // empty when it is not an output or cannot be read
};

// "speakers, 2 channels, 48000 Hz, 24 bit" for an output; the device's name
// stays out of the log (Polarity's AudioDescribe).
OutputDescription DescribeDevice(IMMDevice* device)
{
	OutputDescription out;
	IMMEndpoint* endpoint = nullptr;
	EDataFlow flow = eCapture;
	if (SUCCEEDED(device->QueryInterface(__uuidof(IMMEndpoint), reinterpret_cast<void**>(&endpoint)))) {
		endpoint->GetDataFlow(&flow);
		endpoint->Release();
	}
	if (flow != eRender) {
		out.flow = SoundFlow::Capture;
		return out;
	}
	out.flow = SoundFlow::Render;
	IPropertyStore* store = nullptr;
	if (FAILED(device->OpenPropertyStore(STGM_READ, &store))) {
		out.text = "an output (properties unreadable)";
		return out;
	}
	out.text = "unknown kind";
	PROPVARIANT value;
	PropVariantInit(&value);
	if (SUCCEEDED(store->GetValue(PKEY_AudioEndpoint_FormFactor, &value)) && value.vt == VT_UI4) {
		out.text = FormFactorName(value.ulVal);
	}
	PropVariantClear(&value);
	if (SUCCEEDED(store->GetValue(PKEY_AudioEngine_DeviceFormat, &value)) && value.vt == VT_BLOB &&
		value.blob.cbSize >= sizeof(WAVEFORMATEX)) {
		WAVEFORMATEX format;
		std::memcpy(&format, value.blob.pBlobData, sizeof(format));
		out.text += ", " + std::to_string(format.nChannels) + " channels, " + std::to_string(format.nSamplesPerSec) +
			" Hz, " + std::to_string(format.wBitsPerSample) + " bit";
	}
	PropVariantClear(&value);
	store->Release();
	return out;
}

OutputDescription DescribeId(IMMDeviceEnumerator* devices, const std::wstring& id)
{
	OutputDescription out;
	if (id.empty()) return out;
	IMMDevice* device = nullptr;
	if (FAILED(devices->GetDevice(id.c_str(), &device))) return out;
	out = DescribeDevice(device);
	device->Release();
	return out;
}

void LogDefault(IMMDeviceEnumerator* devices, SoundPolicy& policy)
{
	IMMDevice* device = nullptr;
	if (FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device))) {
		Log("sound: no default output at start");
		return;
	}
	Log("sound: default output at start: %s", DescribeDevice(device).text.c_str());
	LPWSTR id = nullptr;
	if (SUCCEEDED(device->GetId(&id)) && id) {
		policy.SetDefault(id);
		CoTaskMemFree(id);
	}
	device->Release();
}

// The game's CRI sound object, or null before its initializer (rva 0x91528)
// has stored it. Read once for each hold.
const void* SoundObject()
{
	uintptr_t object = 0;
	const void* at = reinterpret_cast<const void*>(GameBase() + sfv::kSoundObject);
	return TryRead(at, &object) ? reinterpret_cast<const void*>(object) : nullptr;
}

// Takes the middleware's lock for kHoldMs. A change that comes in meanwhile
// holds again once this hold ends. The object is read once for the whole
// hold: the lock and unlock both need it, and the game's exit waits for this
// thread before the sound object can be torn down.
void HoldSound()
{
	const bool armed = s_armed.load(std::memory_order_acquire);
	if (!armed) return;
	const bool verified = s_verified.load(std::memory_order_acquire);
	const void* soundObject = SoundObject();
	switch (SoundHoldReadiness(verified, armed, soundObject)) {
	case SoundHoldOutcome::Skip: return;
	case SoundHoldOutcome::SoundNotUp:
		if (!s_notUpLogged.exchange(true, std::memory_order_acq_rel))
			Log("sound: the game's sound is not up yet; output change only logged");
		return;
	case SoundHoldOutcome::Hold: break;
	}
	const SoundLockFn lock = s_lock.load(std::memory_order_relaxed);
	const SoundLockFn unlock = s_unlock.load(std::memory_order_relaxed);
	if (!lock || !unlock) return;
	lock();
	Sleep(kHoldMs);
	unlock();
	Log("sound: held the game's sound updates for %lu ms while the output changed", kHoldMs);
}

void Process(IMMDeviceEnumerator* devices, SoundPolicy& policy)
{
	std::deque<SoundEvent> events;
	{
		std::lock_guard<std::mutex> lock(s_queueMutex);
		events.swap(s_queue);
	}
	bool hold = false;
	for (const SoundEvent& raw : events) {
		SoundEvent event = raw;
		std::string described;
		if (event.kind == SoundEventKind::DefaultChanged) {
			described = DescribeId(devices, event.id).text;
		} else if (event.kind == SoundEventKind::StateChanged || event.kind == SoundEventKind::Added) {
			OutputDescription output = DescribeId(devices, event.id);
			event.flow = output.flow;
			described = std::move(output.text);
		}
		const SoundDecision decision = policy.Decide(event);
		if (decision.hold) hold = true;
		if (!decision.log) continue;
		switch (event.kind) {
		case SoundEventKind::DefaultChanged:
			Log("sound: the default output changed to %s", described.empty() ? "none" : described.c_str());
			break;
		case SoundEventKind::StateChanged:
			Log("sound: an output (%s) is now %s", described.c_str(), StateName(event.state));
			break;
		case SoundEventKind::Added: Log("sound: an output was added (%s)", described.c_str()); break;
		case SoundEventKind::Removed: Log("sound: a device was removed"); break;
		}
	}
	if (hold) HoldSound();
}

void Listen()
{
	if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
		Log("sound: COM did not start; output changes go unlogged");
		return;
	}
	IMMDeviceEnumerator* devices = nullptr;
	if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
			reinterpret_cast<void**>(&devices)))) {
		Log("sound: no device enumerator; output changes go unlogged");
		CoUninitialize();
		return;
	}
	SoundPolicy policy;
	LogDefault(devices, policy);
	const bool listening = SUCCEEDED(devices->RegisterEndpointNotificationCallback(&s_listener));
	if (!listening) Log("sound: cannot listen for output changes");
	const HANDLE waits[2] = {s_stop, s_wake};
	while (listening && WaitForMultipleObjects(2, waits, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) Process(devices, policy);
	if (listening) devices->UnregisterEndpointNotificationCallback(&s_listener);
	devices->Release();
	CoUninitialize();
}

DWORD WINAPI ListenThread(void*)
{
	Listen();
	s_running.store(false);
	return 0;
}

} // namespace

void StartSoundHold()
{
	if (s_started.exchange(true)) return;
	s_running.store(true);
	s_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	s_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	if (!s_stop || !s_wake) {
		Log("sound: cannot create the output listener's events; output changes go unlogged");
		s_running.store(false);
		return;
	}
	OnGameExit({[] {
		s_armed.store(false, std::memory_order_release);
		SetEvent(s_stop);
	}, [] { return !s_running.load(); }, nullptr});
	const HANDLE thread = CreateThread(nullptr, 0, ListenThread, nullptr, 0, nullptr);
	if (thread) CloseHandle(thread);
	else {
		Log("sound: cannot start the output listener; output changes go unlogged");
		s_running.store(false);
	}
}

void EnableSoundHold()
{
	s_verified.store(true, std::memory_order_release);
	s_lock.store(GameFn<SoundLockFn>(sfv::kSoundLock));
	s_unlock.store(GameFn<SoundLockFn>(sfv::kSoundUnlock));
	s_armed.store(true, std::memory_order_release);
	Log("sound: the game's sound updates are held for %lu ms while the output changes", kHoldMs);
}

} // namespace sfve::mod
