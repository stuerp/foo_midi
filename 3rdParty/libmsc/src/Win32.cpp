
/** $VER: Win32.cpp (2026.12.29) P. Stuer - Win32 routines **/

#include "pch.h"

#include "Win32.h"
#include "RAII.h"

#include <windef.h>
#include <d2d1_2.h>

#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

#include <shellscalingapi.h>

#include <cassert>

#pragma comment(lib, "comdlg32")
#pragma comment(lib, "shcore")      // GetDpiForMonitor()
#pragma comment(lib, "d2d1")        // D2D1CreateFactory()

namespace msc
{

/// <summary>
/// Converts a GUID to a wide string.
/// </summary>
std::wstring GUIDToWide(const GUID & id) noexcept
{
    OLECHAR Text[39] = { }; // {00000000-0000-0000-0000-000000000000}\0

    (void) ::StringFromGUID2(id, Text, (int) _countof(Text));

    return std::wstring(Text);
}

/// <summary>
/// Converts a wide string to a GUID.
/// </summary>
GUID WideToGUID(const std::wstring & text) noexcept
{
    GUID Id;

    HRESULT hResult = ::IIDFromString(text.c_str(), &Id);

    if (!SUCCEEDED(hResult))
        return GUID();

    return Id;
}

/// <summary>
/// Returns the fully-expanded file path of the specified file.
/// </summary>
std::wstring GetFullPath(const std::wstring & fileName) noexcept
{
    std::vector<wchar_t> Text(32768);

    const DWORD Length = ::SearchPathW(nullptr, fileName.c_str(), nullptr, (DWORD) Text.size(), Text.data(), nullptr);

    if ((Length == 0) || (Length >= Text.size()))
        return L"";

    return std::wstring(Text.data(), Length);
}

/// <summary>
/// Displays a dialog to select a file for opening.
/// </summary>
bool OpenFileDialog(HWND hParent, const std::vector<std::pair<std::wstring_view, std::wstring_view>> & filters, uint32_t selectedFilter, const std::wstring_view & defaultExtension, const std::wstring_view & title, const std::wstring_view & directoryPath, std::wstring & filePath) noexcept
{
    std::wstring FilterText;

    // Construct the filter text.
    {
        for (auto Filter : filters)
        {
            FilterText.append(Filter.first);
            FilterText.push_back('\0');
            FilterText.append(Filter.second);
            FilterText.push_back('\0');
        }

        FilterText.push_back('\0');
        FilterText.push_back('\0');
    }

    OPENFILENAMEW ofn =
    {
        .lStructSize     = sizeof(ofn),
        .hwndOwner       = hParent,
        .lpstrFilter     = FilterText.c_str(),
        .nFilterIndex    = (DWORD) selectedFilter,
        .lpstrFile       = (LPWSTR) filePath.data(),
        .nMaxFile        = (DWORD) filePath.capacity(),
        .lpstrInitialDir = directoryPath.data(),
        .lpstrTitle      = title.data(),
        .Flags           = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_LONGNAMES | OFN_EXPLORER | OFN_ENABLESIZING,
        .lpstrDefExt     = defaultExtension.data(),
    };

    if (!::GetOpenFileNameW(&ofn))
        return false;

    filePath = ofn.lpstrFile;

    return true;
}

/// <summary>
/// Gets the DPI setting of the specified window.
/// </summary>
UINT GetDPI(HWND hWnd) noexcept
{
    assert(hWnd);

    // Define DEBUG_DPI to test rendering at other DPI settings without changing the system.
//  #define DEBUG_DPI 96

#if defined(_DEBUG) && defined(DEBUG_DPI)
    return DEBUG_DPI;
#endif

    // Windows 10 version 1607 or later. (Best choice)
    {
        auto Module = module_t(L"user32.dll");

        typedef UINT (WINAPI * GetDpiForWindow_t)(HWND hwnd);

        #pragma warning(disable: 4191) // 'type cast': unsafe conversion from 'FARPROC' to 'GetDPI::GetDpiForWindow_t'
        const auto GetDpiForWindow_ = (GetDpiForWindow_t) Module.GetFunctionAddress("GetDpiForWindow");
        #pragma warning(default: 4191)

        if (GetDpiForWindow_ != nullptr)
        {
            UINT DPI = GetDpiForWindow_(hWnd);

            return DPI;
        }
    }

    // Windows 8.1 or later. (Fallback)
    {
        HMONITOR Monitor = ::MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);

        UINT DPIX, DPIY;

        if (SUCCEEDED(::GetDpiForMonitor(Monitor, MDT_EFFECTIVE_DPI, &DPIX, &DPIY)))
            return (UINT) DPIX;
    }

    // Windows 7 (Legacy fallback)
    {
        ComPtr<ID2D1Factory> D2DFactory;

        D2D1_FACTORY_OPTIONS Options {};

    #if defined(_DEBUG)
        Options.debugLevel = D2D1_DEBUG_LEVEL_INFORMATION;
    #endif

        HRESULT hr = ::D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, Options, D2DFactory.GetAddressOf());

        if (SUCCEEDED(hr))
        {
            FLOAT DPIX, DPIY;

            #pragma warning(disable: 4996) // 'ID2D1Factory::GetDesktopDpi': Deprecated.
            D2DFactory->GetDesktopDpi(&DPIX, &DPIY);
            #pragma warning(default: 4996)

            return (UINT) DPIX;
        }
    }

    return USER_DEFAULT_SCREEN_DPI;
}

/// <summary>
/// Gets the DPI setting for the monitor of the specified window.
/// </summary>
uint32_t GetMonitorDPI(HWND hWnd) noexcept
{
    if (hWnd == nullptr)
        return USER_DEFAULT_SCREEN_DPI;

    const HMONITOR hMonitor = ::MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);

    if (hMonitor == nullptr)
        return USER_DEFAULT_SCREEN_DPI;

    UINT DPIX = 0, DPIY = 0;

    const HRESULT hr = ::GetDpiForMonitor(hMonitor, MDT_EFFECTIVE_DPI, &DPIX, &DPIY);

    if (FAILED(hr))
        return USER_DEFAULT_SCREEN_DPI;

    return DPIX;
}

/// <summary>
/// Gets the scale for the monitor of the specified window.
/// </summary>
uint32_t GetMonitorScale(HWND hWnd) noexcept
{
    if (hWnd == nullptr)
        return DEVICE_SCALE_FACTOR_INVALID;

    const HMONITOR hMonitor = ::MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);

    if (hMonitor == nullptr)
        return DEVICE_SCALE_FACTOR_INVALID;

    DEVICE_SCALE_FACTOR Scale = DEVICE_SCALE_FACTOR_INVALID;

    const HRESULT hr = ::GetScaleFactorForMonitor(hMonitor, &Scale);

    if (FAILED(hr))
        return DEVICE_SCALE_FACTOR_INVALID;

    return (uint32_t) Scale;
}

}
