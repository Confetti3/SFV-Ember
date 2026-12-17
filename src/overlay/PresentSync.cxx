#include "overlay/PresentSync.hxx"

#include "mod/Log.hxx"

namespace sfve::overlay {

namespace {

using mod::Log;

HMONITOR MonitorOfWindow(HWND window)
{
	return MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
}

// The display mode's refresh rate in Hz: 0 when there is no monitor, no
// mode, or the driver reports no rate (unknown; read again next second).
int CurrentRefreshHz(HMONITOR monitor)
{
	if (!monitor) return 0;
	MONITORINFOEXW info{};
	info.cbSize = sizeof(info);
	if (!GetMonitorInfoW(monitor, &info)) return 0;
	DEVMODEW mode{};
	mode.dmSize = sizeof(mode);
	if (!EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode)) return 0;
	return static_cast<int>(mode.dmDisplayFrequency);
}

} // namespace

PresentSync::PresentSync() : monitorOf_(&MonitorOfWindow), readHz_(&CurrentRefreshHz) {}

PresentSync::PresentSync(MonitorOf monitorOf, ReadHz readHz) : monitorOf_(monitorOf), readHz_(readHz) {}

bool PresentSync::FirstSightOf(const SwapChainInfo& chain)
{
	if (!chain.chain) return false;
	for (const LoggedChain& seen : chains_)
		if (seen.chain == chain.chain && seen.swapEffect == chain.swapEffect && seen.windowed == chain.windowed) return false;
	chains_.push_back({chain.chain, chain.swapEffect, chain.windowed});
	return true;
}

UINT PresentSync::Interval(HWND window, UINT asked, unsigned long long nowMs, const SwapChainInfo& chain)
{
	const HMONITOR monitor = monitorOf_(window);
	const bool moved = !haveRead_ || window != window_ || monitor != monitor_;
	// A display's mode can change under a window that stays put, so the rate
	// is read again once a second. A 0 Hz read is unknown and retried the same
	// way, never kept as a settled answer.
	if (moved || nowMs - readAtMs_ >= kDisplayReadEveryMs) {
		haveRead_ = true;
		window_ = window;
		monitor_ = monitor;
		readAtMs_ = nowMs;
		hz_ = readHz_(monitor);
		const RefreshBucket bucket = RefreshBucketFor(hz_);
		if (!logged_ || bucket != loggedBucket_) {
			logged_ = true;
			loggedBucket_ = bucket;
			if (bucket == RefreshBucket::Below59)
				Log("display: %d Hz, below 59: presenting without vsync so the game paces itself at 60", hz_);
			else if (bucket == RefreshBucket::AtLeast59)
				Log("display: %d Hz, presenting as the game asks", hz_);
			else
				Log("display: refresh rate unknown; presenting as the game asks");
		}
	}
	// Once per swap chain, beside the display's line: the chain's own shape
	// tells whether DWM may still pace a windowed flip-model chain at the
	// display's rate even with Present's sync interval at 0.
	if (FirstSightOf(chain))
		Log("display: swap chain %p: SwapEffect %u, Windowed %d", const_cast<void*>(chain.chain), chain.swapEffect,
			chain.windowed ? 1 : 0);
	return SyncIntervalFor(asked, hz_);
}

} // namespace sfve::overlay
