
/** $VER: CLAPWindow.cpp (2026.12.26) P. Stuer **/

#include "pch.h"

#include "CLAPWindow.h"
#include "CLAPPlugIn.h"
#include "CLAPHost.h"
#include "Encoding.h"

#include "Log.h"

namespace CLAP
{

/// <summary>
/// Initializes the dialog.
/// </summary>
BOOL Window::OnInitDialog(CWindow w, LPARAM lParam) noexcept
{
    if (lParam == NULL)
        return FALSE;

    try
    {
        _Context = *(Context *) lParam;

        _Context._PlugIn->GetPreferredGUISize(_MinMaxBounds);

        AdjustSize(_MinMaxBounds);

        if (::IsRectEmpty(&_Context._Bounds))
            _Context._Bounds = _MinMaxBounds;

        // _Bounds is stored as a window rect (screen position + size) from OnClose.
        MoveWindow(&_Context._Bounds);

        std::wstring Text = L"CLAP Plug-in ";

        Text += msc::UTF8ToWide(_Context._Host->GetPlugInName());

        SetWindowTextW(Text.c_str());

        _Context._Host->SetEditorWindow(m_hWnd);

        if (!_Context._PlugIn->ShowGUI(m_hWnd))
        {
            _Context._Host->SetEditorWindow(NULL);
            return FALSE;
        }

        return TRUE;
    }
    catch (std::exception & e)
    {
        if (_Context._PlugIn != nullptr)
            _Context._PlugIn->HideGUI();

        if (_Context._Host != nullptr)
            _Context._Host->SetEditorWindow(NULL);

        Log.AtError().Write(STR_COMPONENT_BASENAME " failed to initialize the host window for the CLAP editor: %s", e.what());

        return FALSE;
    }
}

/// <summary>
/// Handles the WM_CLOSE message.
/// </summary>
void Window::OnClose() noexcept
{
    GetWindowRect(&_Context._Bounds);

    _Context._PlugIn->HideGUI();
    _Context._Host->SetEditorWindow(NULL);

    EndDialog(0);
}

/// <summary>
/// Handles the WM_GETMINMAXINFO message.
/// </summary>
void Window::OnGetMinMaxInfo(LPMINMAXINFO mmi) const noexcept
{
    // Floor so a tiny preferred size stays usable; do not clamp max to preferred size.
    const LONG MinWidth  = std::max<LONG>(64, _MinMaxBounds.Width());
    const LONG MinHeight = std::max<LONG>(48, _MinMaxBounds.Height());

    mmi->ptMinTrackSize.x = MinWidth;
    mmi->ptMinTrackSize.y = MinHeight;
}

/// <summary>
/// Handles the WM_TIMER message.
/// </summary>
void Window::OnTimer(UINT_PTR timerId) noexcept
{
    if (_Context._Host != nullptr)
        _Context._Host->OnTimer(timerId);
}

/// <summary>
/// Gets the size of the host window.
/// </summary>
void Window::AdjustSize(RECT & wr) const noexcept
{
    LONG Style = GetWindowLongW(GWL_STYLE);

    ::AdjustWindowRect(&wr, (DWORD) Style, FALSE);

    wr.right  -= wr.left;
    wr.bottom -= wr.top;

    wr.left = wr.top = 0;
}

}
