#include "overlay/Overlay.hxx"

#include "mod/GameHooks.hxx"
#include "mod/Log.hxx"
#include "mod/WindowState.hxx"
#include "overlay/BorderlessWindow.hxx"
#include "overlay/PresentSync.hxx"
#include "overlay/TextureUploaderD3D11.hxx"
#include "overlay/WatchedFrame.hxx"

#include "platform/GameWindowSection.hxx"

#include "ui/GameMenu.hxx"
#include "ui/OverlayLifecycle.hxx"
#include "ui/SelectionArt.hxx"
#include "ui/Theme.hxx"
#include "ui/Win32Input.hxx"

#include <d3d11.h>
#include <dxgi.h>
#include <windows.h>
#include <xinput.h>

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>

namespace sfve::overlay {

namespace {

using mod::Log;

using PresentFn = HRESULT(WINAPI*)(IDXGISwapChain* swap, UINT syncInterval, UINT flags);
using ResizeBuffersFn = HRESULT(WINAPI*)(IDXGISwapChain* swap, UINT count, UINT width, UINT height, DXGI_FORMAT format,
	UINT flags);

// IDXGISwapChain's vtable: IUnknown (3), IDXGIObject (4), IDXGIDeviceSubObject
// (1), then Present, GetBuffer, Set/GetFullscreenState, GetDesc,
// ResizeBuffers...
constexpr int kPresentSlot = 8;
constexpr int kResizeBuffersSlot = 13;

PresentFn o_present;
ResizeBuffersFn o_resizeBuffers;
// Present's code, which the code hook is on, and, once the game's swap
// chain's vtable slot leads to the overlay first (PutOverlayFirst), that
// vtable and what its slot held.
void* s_presentCode = nullptr;
void** s_firstVtable = nullptr; // render thread
PresentFn o_presentSlot;
HRESULT WINAPI h_PresentFirst(IDXGISwapChain* swap, UINT syncInterval, UINT flags);
// This thread is inside a Present the overlay has drawn on: a hook further
// down the same call passes it on.
thread_local bool t_presenting = false;

std::mutex s_uiMutex;
OverlayUi s_ui;              // as set; copied to the render thread under the mutex
std::atomic<bool> s_haveUi;

std::mutex s_tapMutex;
PresentTap s_tap;              // as set; copied to the render thread under the mutex
std::atomic<bool> s_haveTap;

// The mode's battles roll back (mod::RollsBack): only then does Present skip
// a slow display's vertical blank (PresentSync.hxx). Set by InstallOverlay
// before the swap chain's hooks are in.
std::atomic<bool> s_rollsBack{false};
// Render thread only, from PresentThrough.
PresentSync s_presentSync;
// The swap chain whose SwapEffect and Windowed flag the log last gave: a
// windowed flip-model chain may still be paced by DWM at the display's rate
// with Present's sync interval at 0. Render thread only.
IDXGISwapChain* s_pacedChain = nullptr;

// What the render thread last published, for the window procedure.
std::atomic<bool> s_shown;
std::atomic<sf4e::ui::F10Owner> s_f10{sf4e::ui::F10Owner::Game};
std::atomic<bool> s_focused{true};
std::atomic<HWND> s_window; // the game's window, once its swap chain presents
std::atomic<WNDPROC> s_gameWndProc;

// The window's ImGui input, applied by the render thread, and the guard
// around the context's backends (OverlayLifecycle.hxx).
sf4e::ui::Win32InputBridge s_inputBridge;
sf4e::ui::OverlayLifecycle s_lifecycle;
// Written on the render thread only, from Draw.
sf4e::platform::GameWindowPublisher s_windowPublisher;

// Render thread only.
struct Renderer {
	IDXGISwapChain* swap = nullptr; // not owned: the game's
	ID3D11Device* device = nullptr;
	ID3D11DeviceContext* context = nullptr;
	ID3D11RenderTargetView* target = nullptr;
	std::unique_ptr<sf4e::ui::SelectionArt> art;
	WatchedFrame picture; // the watched game's, while the shell asks for it
	bool ready = false;
};
Renderer s_r;

template <typename T>
void Release(T*& object)
{
	if (object) object->Release();
	object = nullptr;
}

// A shader stage's binding, held (with references) to put back.
template <typename Shader>
struct ShaderBinding {
	static constexpr UINT kMaxInstances = 256;
	Shader* shader = nullptr;
	ID3D11ClassInstance* instances[kMaxInstances] = {};
	UINT count = kMaxInstances;
	~ShaderBinding()
	{
		Release(shader);
		for (UINT i = 0; i < count && i < kMaxInstances; i++) Release(instances[i]);
	}
};

// Ahead of the game's window procedure. With an interface set, keyboard and
// mouse reach ImGui; while it is shown they are its own (key releases still
// reach the game, so a key held when it opened is not left down there), and
// F10, which shows and hides it, is never the game's where it can be shown.
LRESULT CALLBACK OverlayWndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
	// Borderless's own request to look at the window, made by the render
	// thread and answered here, on the window's thread (BorderlessWindow.hxx).
	if (BorderlessMessage(window, message)) return 0;
	if (message == WM_ACTIVATEAPP) {
		s_focused = wParam != 0;
		// Without the focus the keys are another window's, and the game reads
		// no pad unless Play in the background is on (mod/BackgroundPlay).
		Log("overlay: the game window %s the focus", wParam ? "has" : "lost");
		if (!wParam) s_inputBridge.RequestClear(); // nothing stays held while away
	}
	if (s_haveUi) {
		// In the lifecycle's guard before the interface is asked anything, so
		// a teardown waits for this message, the interface's own hook included.
		const sf4e::ui::OverlayLifecycle::Message handling(s_lifecycle);
		std::function<bool(unsigned, unsigned long long, long long)> takesMessage;
		{
			std::lock_guard lock(s_uiMutex);
			takesMessage = s_ui.takesMessage;
		}
		if (takesMessage && takesMessage(message, wParam, lParam)) return 0;
		if (ImGui::GetCurrentContext() && s_r.ready) {
			const LRESULT handled =
				sf4e::ui::HandleOverlayMessage(window, message, wParam, lParam, s_shown && s_focused, s_f10);
			if (handled && message != WM_KEYUP && message != WM_SYSKEYUP) return handled;
		}
		if (message == WM_KEYDOWN || message == WM_KEYUP) {
			std::function<bool(unsigned, unsigned)> takesKey;
			{
				std::lock_guard lock(s_uiMutex);
				takesKey = s_ui.takesKey;
			}
			if (takesKey && takesKey(message, (unsigned)wParam)) return 0;
		}
	}
	return CallWindowProcW(s_gameWndProc, window, message, wParam, lParam);
}

bool IsGameWindow(HWND window)
{
	DWORD pid = 0;
	GetWindowThreadProcessId(window, &pid);
	return window && pid == GetCurrentProcessId() && IsWindowVisible(window) && GetAncestor(window, GA_ROOT) == window;
}

// The folder a module was loaded from: the game's exe (null) or the mod.
std::wstring FolderOf(HMODULE module)
{
	wchar_t path[MAX_PATH] = {};
	GetModuleFileNameW(module, path, MAX_PATH);
	std::wstring folder(path);
	return folder.substr(0, folder.find_last_of(L"\\/"));
}

// The picture's size, for layout and the mouse: the game may draw at another
// size than its window's client area.
void FollowRenderSize(const DXGI_SWAP_CHAIN_DESC& desc)
{
	sf4e::ui::RenderArea area;
	area.size = ImVec2(static_cast<float>(desc.BufferDesc.Width), static_cast<float>(desc.BufferDesc.Height));
	ImGui_ImplWin32_SetRenderSize(area);
}

// SF4 Ember draws inside the game's own frame, before Present, so whatever
// captures the picture at Present has Ember in it. Here Ember draws at
// Present, and a hook on Present's code made after this one runs before it:
// OBS's game capture hooks as it starts capturing and takes the picture
// before passing the call on, so the stream showed the game without Ember.
// The game calls Present through its swap chain's vtable, so the slot is
// moved to the overlay, which draws and then calls the code the slot held:
// every hook on it, then Present itself. Only where the slot leads to the
// hooked code: a swap chain of another class (another tool's wrapper) keeps
// the code hook alone, as before. The slot stays moved for the process's
// life, as the code hook does; one vtable is moved, the game's.
void PutOverlayFirst(IDXGISwapChain* swap)
{
	if (s_firstVtable) return;
	void** vtable = *reinterpret_cast<void***>(swap);
	if (vtable[kPresentSlot] != s_presentCode) {
		Log("overlay: the game's swap chain presents through another function (%p); a later Present hook draws over Ember",
			vtable[kPresentSlot]);
		s_firstVtable = vtable; // asked once
		return;
	}
	void** slot = &vtable[kPresentSlot];
	DWORD protection = 0;
	if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &protection)) {
		Log("overlay: the swap chain's Present slot cannot be written (%lu); a later Present hook draws over Ember", GetLastError());
		s_firstVtable = vtable;
		return;
	}
	// Set before the slot is: another thread may present through it at once.
	o_presentSlot = reinterpret_cast<PresentFn>(*slot);
	InterlockedExchangePointer(slot, reinterpret_cast<void*>(&h_PresentFirst));
	VirtualProtect(slot, sizeof(void*), protection, &protection);
	s_firstVtable = vtable;
	Log("overlay: the swap chain's Present slot leads to the overlay first, so captures at Present see Ember");
}

// Takes the game's swap chain: ImGui's backends on its window and device,
// and Ember's pictures on that device.
bool Attach(IDXGISwapChain* swap, const DXGI_SWAP_CHAIN_DESC& desc)
{
	const sf4e::ui::OverlayLifecycle::Change change(s_lifecycle);
	if (FAILED(swap->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&s_r.device)))) return false;
	s_r.device->GetImmediateContext(&s_r.context);
	if (!ImGui::GetCurrentContext()) {
		IMGUI_CHECKVERSION();
		ImGui::CreateContext();
		ImGuiIO& io = ImGui::GetIO();
		io.IniFilename = nullptr; // nothing written next to the game
		io.LogFilename = nullptr;
		ImGui::GetPlatformIO().Platform_SetImeDataFn = nullptr;
		sf4e::ui::SetAtlasBuildLog([](const char* line) { Log("overlay: %s", line); });
	}
	const HWND window = desc.OutputWindow;
	ImGui_ImplWin32_Init(window);
	s_inputBridge.RequestClear(); // nothing queued for backends that are gone
	ImGui_ImplWin32_SetInputBridge(&s_inputBridge);
	FollowRenderSize(desc);
	ImGui_ImplDX11_Init(s_r.device, s_r.context);
	s_r.art = std::make_unique<sf4e::ui::SelectionArt>(MakeTextureUploaderD3D11(s_r.device), FolderOf(nullptr),
		mod::ModuleFolder() + L"\\assets\\selection", [](const std::string& line) { Log("art: %s", line.c_str()); });
	sf4e::ui::SetMenuArt(s_r.art.get());
	s_r.swap = swap;
	s_r.ready = true;
	s_window = window;
	PutOverlayFirst(swap);
	if (!s_gameWndProc) {
		// Stored before the switch: the game thread may call OverlayWndProc
		// as soon as it is in place.
		s_gameWndProc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(window, GWLP_WNDPROC));
		s_gameWndProc = reinterpret_cast<WNDPROC>(
			SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&OverlayWndProc)));
	}
	Log("overlay: drawing on swap chain %p (window %p), %ux%u", (void*)swap, (void*)window, desc.BufferDesc.Width,
		desc.BufferDesc.Height);
	std::function<void(void*, bool)> windowFound;
	{
		std::lock_guard lock(s_uiMutex);
		windowFound = s_ui.windowFound;
	}
	if (windowFound) windowFound(window, !desc.Windowed);
	return true;
}

// The overlay lets go of the swap chain it drew on; `ui` hears that nothing of
// it is on screen until the overlay draws again.
void Detach(const OverlayUi& ui)
{
	const sf4e::ui::OverlayLifecycle::Change change(s_lifecycle);
	Release(s_r.target);
	s_r.picture.Release();
	sf4e::ui::SetMenuArt(nullptr);
	s_r.art.reset();
	if (s_r.ready) {
		ImGui_ImplDX11_Shutdown();
		ImGui_ImplWin32_Shutdown();
	}
	Release(s_r.context);
	Release(s_r.device);
	s_r = Renderer{};
	s_shown = false;
	if (ui.detached) ui.detached();
}

// Draws ImGui's data into `target` (the back buffer for Ember's frame, the
// watched game's picture for its copy), leaving the engine's pipeline as it
// was. ImGui's backend restores the state it changes, except the render
// targets and the hull, domain and compute shaders it unbinds (the engine's
// state cache would otherwise think them still bound).
void Render(ImDrawData* data, ID3D11RenderTargetView* target)
{
	ID3D11RenderTargetView* targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
	ID3D11DepthStencilView* depth = nullptr;
	ShaderBinding<ID3D11HullShader> hull;
	ShaderBinding<ID3D11DomainShader> domain;
	ShaderBinding<ID3D11ComputeShader> compute;
	s_r.context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, targets, &depth);
	s_r.context->HSGetShader(&hull.shader, hull.instances, &hull.count);
	s_r.context->DSGetShader(&domain.shader, domain.instances, &domain.count);
	s_r.context->CSGetShader(&compute.shader, compute.instances, &compute.count);
	s_r.context->OMSetRenderTargets(1, &target, nullptr);
	ImGui_ImplDX11_RenderDrawData(data);
	s_r.context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, targets, depth);
	s_r.context->HSSetShader(hull.shader, hull.instances, hull.count);
	s_r.context->DSSetShader(domain.shader, domain.instances, domain.count);
	s_r.context->CSSetShader(compute.shader, compute.instances, compute.count);
	for (ID3D11RenderTargetView*& t : targets) Release(t);
	Release(depth);
}

// Render thread: a window presenting that the overlay does not draw on, logged
// the first time each of a few is seen. A game whose picture is on such a
// window shows no Ember and takes no F10.
void NoteSkippedWindow(HWND window, const char* why)
{
	static HWND s_skipped[8] = {};
	static size_t s_count = 0;
	for (size_t i = 0; i < s_count; i++) {
		if (s_skipped[i] == window) return;
	}
	if (s_count == sizeof(s_skipped) / sizeof(s_skipped[0])) return;
	s_skipped[s_count++] = window;
	wchar_t name[64] = {};
	if (window) GetClassNameW(window, name, 64);
	Log("overlay: not drawing on window %p (class \"%ls\"): %s", (void*)window, name, why);
}

// Whether this Present is on the window the overlay draws on: the game's own
// visible top-level window and, once attached, the window of the swap chain
// the overlay draws (`s_window`). Decided once per Present, before Draw, so
// the drawing and the vsync skip agree; `skipped` is the log's reason when
// false.
bool DrawsOnGameWindow(IDXGISwapChain* swap, const DXGI_SWAP_CHAIN_DESC& desc, const char** skipped)
{
	if (!IsGameWindow(desc.OutputWindow)) {
		*skipped = "not a visible top-level window of the game";
		return false;
	}
	if (s_r.ready && s_r.swap != swap && desc.OutputWindow != s_window.load()) {
		*skipped = "another window than the one the overlay draws on";
		return false;
	}
	return true;
}

void Draw(IDXGISwapChain* swap, const DXGI_SWAP_CHAIN_DESC& desc)
{
	// The game's own Screen Mode full screen is exclusive: the chain says so.
	// Others (BackgroundPlay, Borderless) leave the window alone then.
	BOOL fullscreen = FALSE;
	if (FAILED(swap->GetFullscreenState(&fullscreen, nullptr))) fullscreen = FALSE;
	mod::SetExclusiveFullscreen(fullscreen != FALSE);
	// The game's window for the launcher (platform/GameWindowSection.hxx):
	// its freeze watch reads whether the window answers, and a second
	// launcher started by a link brings it forward.
	s_windowPublisher.Publish(desc.OutputWindow);
	OverlayUi ui;
	{
		std::lock_guard lock(s_uiMutex);
		ui = s_ui;
	}
	if (!ui.draw) return; // no interface: nothing to draw
	if (s_r.ready && s_r.swap != swap) {
		Log("overlay: the game's swap chain changed");
		Detach(ui);
	}
	if (!s_r.ready && !Attach(swap, desc)) return Detach(ui);
	const sf4e::ui::OverlayLifecycle::Frame drawing(s_lifecycle);
	if (!drawing) return;
	// After Attach: the window procedure that answers it is in place.
	BorderlessPresented(desc.OutputWindow, fullscreen != FALSE);
	if (!s_r.target) {
		ID3D11Texture2D* backBuffer = nullptr;
		if (FAILED(swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer)))) return;
		s_r.device->CreateRenderTargetView(backBuffer, nullptr, &s_r.target);
		backBuffer->Release();
		if (!s_r.target) return;
		FollowRenderSize(desc); // a resize gives a new back buffer
	}
	// Ember covers the same share of the picture at every resolution.
	if (ui.applyScale && ui.applyScale((float)desc.BufferDesc.Height / 1080.0f)) ImGui_ImplDX11_InvalidateDeviceObjects();
	ImGui_ImplDX11_NewFrame();
	ImGui_ImplWin32_NewFrame();
	if (ui.beginFrame) ui.beginFrame();
	ImGui::NewFrame();
	s_r.art->Pump();
	const OverlayUi::Shown shown = ui.draw();
	s_shown = shown.shown;
	s_f10 = shown.f10;
	ImGui::Render();
	ImDrawData* data = ImGui::GetDrawData();
	if (data->CmdListsCount) Render(data, s_r.target);
}

// One Present: the tap and the overlay once, at whichever hook the call meets
// first (the vtable's slot, or the code's where the slot was not moved), then
// the rest of the chain from `next`.
HRESULT PresentThrough(PresentFn next, IDXGISwapChain* swap, UINT syncInterval, UINT flags)
{
	if (t_presenting || (flags & DXGI_PRESENT_TEST)) return next(swap, syncInterval, flags);
	t_presenting = true;
	if (s_haveTap) {
		PresentTap tap;
		{
			std::lock_guard lock(s_tapMutex);
			tap = s_tap;
		}
		if (tap) tap(swap);
	}
	DXGI_SWAP_CHAIN_DESC desc{};
	const bool haveDesc = SUCCEEDED(swap->GetDesc(&desc));
	const char* skipped = nullptr;
	const bool drawsOnWindow = haveDesc && DrawsOnGameWindow(swap, desc, &skipped);
	if (drawsOnWindow)
		Draw(swap, desc);
	else if (haveDesc)
		NoteSkippedWindow(desc.OutputWindow, skipped);
	// A display below 59 Hz cannot keep 60 frames a second up while Present
	// waits for its vertical blank, so there the engine's own 60 fps limiter
	// is the pacer (PresentSync.hxx). Only on the window the overlay draws on,
	// as decided above; every other display and every mode that does not roll
	// back keeps the interval the game asked for.
	UINT sync = syncInterval;
	if (drawsOnWindow && s_rollsBack) {
		sync = s_presentSync.Interval(desc.OutputWindow, syncInterval, GetTickCount64());
		if (swap != s_pacedChain) {
			s_pacedChain = swap;
			Log("display: swap chain %p: SwapEffect %u, Windowed %d", (void*)swap, static_cast<UINT>(desc.SwapEffect),
				desc.Windowed ? 1 : 0);
		}
	}
	const HRESULT result = next(swap, sync, flags);
	t_presenting = false;
	return result;
}

HRESULT WINAPI h_Present(IDXGISwapChain* swap, UINT syncInterval, UINT flags)
{
	return PresentThrough(o_present, swap, syncInterval, flags);
}

HRESULT WINAPI h_PresentFirst(IDXGISwapChain* swap, UINT syncInterval, UINT flags)
{
	return PresentThrough(o_presentSlot, swap, syncInterval, flags);
}

// The back buffers can only be resized once nothing refers to them.
HRESULT WINAPI h_ResizeBuffers(IDXGISwapChain* swap, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags)
{
	if (swap == s_r.swap) Release(s_r.target);
	const HRESULT result = o_resizeBuffers(swap, count, width, height, format, flags);
	// What the engine made of a window's new size (the window's mode and
	// Borderless's resize both end here): asked 0x0 is "the window's".
	DXGI_SWAP_CHAIN_DESC desc{};
	if (SUCCEEDED(result) && SUCCEEDED(swap->GetDesc(&desc)))
		Log("overlay: back buffers resized, asked %ux%u, now %ux%u, %s", width, height, desc.BufferDesc.Width, desc.BufferDesc.Height,
			desc.Windowed ? "windowed" : "full screen");
	else
		Log("overlay: back buffers resize, asked %ux%u, failed (%#lx)", width, height, (unsigned long)result);
	return result;
}

// Present and ResizeBuffers are the same code for every swap chain: read
// them from a throwaway one on a hidden window (hence its Windowed = TRUE:
// it is only a source for the two functions' addresses, not the game's).
bool FindSwapChainFunctions(void** present, void** resizeBuffers)
{
	HWND window = CreateWindowExW(0, L"STATIC", L"sfve-probe", WS_OVERLAPPED, 0, 0, 8, 8, nullptr, nullptr, nullptr, nullptr);
	if (!window) return false;
	DXGI_SWAP_CHAIN_DESC desc{};
	desc.BufferCount = 1;
	desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.OutputWindow = window;
	desc.SampleDesc.Count = 1;
	desc.Windowed = TRUE;
	desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
	IDXGISwapChain* swap = nullptr;
	ID3D11Device* device = nullptr;
	ID3D11DeviceContext* context = nullptr;
	HRESULT hr = E_FAIL;
	for (D3D_DRIVER_TYPE driver : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
		hr = D3D11CreateDeviceAndSwapChain(nullptr, driver, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &swap, &device,
			nullptr, &context);
		if (SUCCEEDED(hr)) break;
	}
	if (SUCCEEDED(hr)) {
		void** vtable = *reinterpret_cast<void***>(swap);
		*present = vtable[kPresentSlot];
		*resizeBuffers = vtable[kResizeBuffersSlot];
	}
	Release(swap);
	Release(context);
	Release(device);
	DestroyWindow(window);
	return SUCCEEDED(hr);
}

} // namespace

bool InstallOverlay(bool rollsBack)
{
	void* present = nullptr;
	void* resizeBuffers = nullptr;
	if (!FindSwapChainFunctions(&present, &resizeBuffers)) {
		Log("overlay: no Direct3D 11 device to find the swap chain's functions; no overlay");
		return false;
	}
	// Before the hooks are in: PresentThrough reads it as soon as Present can
	// come through the hook.
	s_rollsBack = rollsBack;
	// One set: Present without ResizeBuffers would hold a back buffer that
	// nothing lets go of before the game resizes it.
	mod::HookTransaction hooks;
	hooks.Add("IDXGISwapChain::Present", present, (void*)&h_Present, (void**)&o_present);
	hooks.Add("IDXGISwapChain::ResizeBuffers", resizeBuffers, (void*)&h_ResizeBuffers, (void**)&o_resizeBuffers);
	if (mod::CommitHookSet(hooks, "overlay")) {
		Log("overlay: could not hook the swap chain; no overlay");
		return false;
	}
	s_presentCode = present;
	Log("overlay: swap chain hooked");
	return true;
}

void SetOverlayUi(OverlayUi ui)
{
	std::lock_guard lock(s_uiMutex);
	s_ui = std::move(ui);
	s_haveUi = static_cast<bool>(s_ui.draw);
}

void SetPresentTap(PresentTap tap)
{
	std::lock_guard lock(s_tapMutex);
	s_tap = std::move(tap);
	s_haveTap = static_cast<bool>(s_tap);
}

bool GameWindowFocused()
{
	return s_focused;
}

ImTextureID WatchedPicture(unsigned width, unsigned height)
{
	if (!s_r.ready) return {};
	return s_r.picture.Take(s_r.swap, s_r.device, s_r.context, width, height, Render);
}

void FilterGamePad(unsigned long user, void* xinputState)
{
	if (user >= XUSER_MAX_COUNT || !s_haveUi) return;
	std::function<bool(unsigned long, unsigned short)> takesPad;
	{
		std::lock_guard lock(s_uiMutex);
		takesPad = s_ui.takesPad;
	}
	static WORD heldAtRelease[XUSER_MAX_COUNT]; // buttons down when the interface let go: hidden until released
	static bool taken[XUSER_MAX_COUNT];         // the last answer, for the log
	XINPUT_GAMEPAD& pad = static_cast<XINPUT_STATE*>(xinputState)->Gamepad;
	const bool takes = takesPad && takesPad(user, pad.wButtons);
	if (takes != taken[user]) {
		taken[user] = takes;
		Log("overlay: pad %lu %s", user, takes ? "kept from the game (Ember has it)" : "back to the game");
	}
	if (takes) {
		heldAtRelease[user] = pad.wButtons; // what is down now must not reach the game on letting go
		pad = XINPUT_GAMEPAD{};
	} else {
		heldAtRelease[user] &= pad.wButtons;
		pad.wButtons &= ~heldAtRelease[user];
	}
}

} // namespace sfve::overlay
