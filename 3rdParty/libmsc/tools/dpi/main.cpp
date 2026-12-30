
/// <summary>
/// 
/// </summary>
#ifdef _DEBUG
static void ExamineDPIAwarenessContext(const module_t & module, HWND hWnd) noexcept
{
    typedef DPI_AWARENESS_CONTEXT (WINAPI * GetThreadDpiAwarenessContext_t)(HWND hwnd);
    typedef BOOL (WINAPI * AreDpiAwarenessContextsEqual_t)(DPI_AWARENESS_CONTEXT dpiContextA, DPI_AWARENESS_CONTEXT dpiContextB);

    #pragma warning(disable: 4191) // 'type cast': unsafe conversion from 'FARPROC' to 'GetDPI::GetThreadDpiAwarenessContext_'
    const auto GetThreadDpiAwarenessContext_ = (GetThreadDpiAwarenessContext_t) module.GetFunctionAddress("GetThreadDpiAwarenessContext"); // Windows 10 or higher
    const auto AreDpiAwarenessContextsEqual_ = (AreDpiAwarenessContextsEqual_t) module.GetFunctionAddress("AreDpiAwarenessContextsEqual"); // Windows 10 or higher

    if (GetThreadDpiAwarenessContext_ != nullptr)
    {
        const DPI_AWARENESS_CONTEXT Context = GetThreadDpiAwarenessContext_(hWnd);

        if (AreDpiAwarenessContextsEqual_(Context, DPI_AWARENESS_CONTEXT_UNAWARE))
        {
            Log.AtDebug().Write("DPI unaware.");
        }
        else
        if (AreDpiAwarenessContextsEqual_(Context, DPI_AWARENESS_CONTEXT_SYSTEM_AWARE))
        {
            Log.AtDebug().Write("System DPI unaware.");
        }
        else
        if (AreDpiAwarenessContextsEqual_(Context, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE))
        {
            Log.AtDebug().Write("Per monitor DPI aware.");
        }
        else
        if (AreDpiAwarenessContextsEqual_(Context, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        {
            Log.AtDebug().Write("Per monitor DPI aware v2.");
        }
        else
        if (AreDpiAwarenessContextsEqual_(Context, DPI_AWARENESS_CONTEXT_UNAWARE_GDISCALED))
        {
            Log.AtDebug().Write("DPI unaware with improved quality of GDI-based content.");
        }
        else
            Log.AtDebug().Write("Unknown DPI Awareness Context.");
    }
}
#endif