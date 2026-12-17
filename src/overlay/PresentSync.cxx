#include "overlay/PresentSync.hxx"

#include "mod/Log.hxx"

namespace sfve::overlay {

namespace {

using mod::Log;

// The display mode's refresh rate in Hz: 0 when there is no monitor, no
// mode, or the driver reports no rate.
int RefreshHz(HMONITOR monitor)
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

UINT PresentSync::Interval(HWND window, UINT asked)
{
	// MonitorFromWindow is the check made every Present; the display mode is
	// read only when the window or its monitor has changed.
	const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
	if (known_ && window == window_ && monitor == monitor_) return SyncIntervalFor(asked, hz_);
	known_ = true;
	window_ = window;
	monitor_ = monitor;
	hz_ = RefreshHz(monitor);
	if (hz_ <= 0)
		Log("display: refresh rate unknown; presenting as the game asks");
	else if (hz_ < 59)
		Log("display: %d Hz, below 59: presenting without vsync so the game paces itself at 60", hz_);
	else
		Log("display: %d Hz, presenting as the game asks", hz_);
	return SyncIntervalFor(asked, hz_);
}

} // namespace sfve::overlay
