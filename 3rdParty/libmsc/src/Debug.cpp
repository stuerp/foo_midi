
/** $VER: Debug.cpp (2026.12.29) P. Stuer - Debug routines **/

#include "pch.h"

#include <ShellScalingApi.h>   // GetDpiForMonitor, MONITOR_DPI_TYPE

#include <format>
#include <string>
#include <utility>
#include <vector>

#pragma comment(lib, "shcore.lib")

namespace msc
{

namespace
{

std::string ToString(const RECT & r)
{
    return std::format("{{{},{}}}-{{{},{}}} ({}x{})", r.left, r.top, r.right, r.bottom, (r.right - r.left), (r.bottom - r.top));
}

}

/// <summary>
/// Returns a string containing information about the DPI 
/// </summary>
std::string ToStringMonitorInfo(HWND hWnd) noexcept
{
    std::string Text;

    // Show which awareness context is currently active for this process/thread.
    {
        const DPI_AWARENESS_CONTEXT Current = ::GetThreadDpiAwarenessContext(); // GetProcessDpiAwarenessContext is available only on newer SDKs; GetThreadDpiAwarenessContext is the portable choice here.

        const std::pair<DPI_AWARENESS_CONTEXT, const char *> AllContexts[] =
        {
            { DPI_AWARENESS_CONTEXT_UNAWARE,              "DPI_AWARENESS_CONTEXT_UNAWARE" },
            { DPI_AWARENESS_CONTEXT_SYSTEM_AWARE,         "DPI_AWARENESS_CONTEXT_SYSTEM_AWARE" },
            { DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE,    "DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE" },
            { DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2, "DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2" },
            { DPI_AWARENESS_CONTEXT_UNAWARE_GDISCALED,    "DPI_AWARENESS_CONTEXT_UNAWARE_GDISCALED" },
        };

        for (const auto & [Context, Name] : AllContexts)
        {
            if (::AreDpiAwarenessContextsEqual(Current, Context))
            {
                Text.append(std::format("Thread DPI Awareness: {}\n", Name));
                break;
            }
        }
    }

    HMONITOR hMonitor = ::MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);

    if (hMonitor)
    {
        MONITORINFOEXW mi { { .cbSize = sizeof(mi) } };

        if (::GetMonitorInfoW(hMonitor, &mi))
        {
            Text.append(std::format
            (
                "Device \"{}\", Handle 0x{:08X}, Primary: {}\nMonitor area: {}\nWork area: {}\n",
                msc::WideToUTF8(mi.szDevice), (uintptr_t) hMonitor, ((mi.dwFlags & MONITORINFOF_PRIMARY) ? "yes" : "no"),
                ToString(mi.rcMonitor),
                ToString(mi.rcWork)
            ));
        }

        {
            constexpr std::pair<MONITOR_DPI_TYPE, const char *> DPITypes[] =
            {
                { MDT_EFFECTIVE_DPI, "MDT_EFFECTIVE_DPI" },
                { MDT_ANGULAR_DPI,   "MDT_ANGULAR_DPI" },
                { MDT_RAW_DPI,       "MDT_RAW_DPI" },
            };

            for (const auto & [Type, Name] : DPITypes)
            {
                UINT DPIX = 0, DPIY = 0;

                HRESULT hr = ::GetDpiForMonitor(hMonitor, Type, &DPIX, &DPIY);

                if (SUCCEEDED(hr))
                    Text.append(std::format("{:20}: DPIX={} DPIY={} (Scale ≈ {:4.2f}x)\n", Name, DPIX, DPIY, (DPIX / 96.0)));
                else
                    Text.append(std::format("{:20}: 0x{:08X}\n", Name, hr));
            }
        }
    }

    {
        Text.append(std::format("GetDpiForSystem(): {}\n", ::GetDpiForSystem()));
        Text.append(std::format("GetDeviceCaps(LOGPIXELSX): {}\n", ::GetDeviceCaps(GetDC(nullptr), LOGPIXELSX)));

        // GetProcessDpiAwareness (older ShellScalingApi)
        PROCESS_DPI_AWARENESS pda { };

        if (SUCCEEDED(::GetProcessDpiAwareness(nullptr, &pda)))
        {
            constexpr const char * Names[] =
            {
                "PROCESS_DPI_UNAWARE",
                "PROCESS_SYSTEM_DPI_AWARE",
                "PROCESS_PER_MONITOR_DPI_AWARE"
            };

            Text.append(std::format("GetProcessDpiAwareness(): {}\n", (pda >= 0 && pda <= 2 ? Names[pda] : "unknown")));
        }
    }

    return Text;
}

}
