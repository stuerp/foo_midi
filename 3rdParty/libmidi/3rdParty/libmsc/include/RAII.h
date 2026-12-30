
/** $VER: RAII.h (2026.12.28) P. Stuer - RAII wrappers **/

#pragma once

#include <CppCoreCheck/Warnings.h>

#pragma warning(disable: 4100 4625 4626 4710 4711 4820 5045 ALL_CPPCORECHECK_WARNINGS)

#define WIN32_LEAN_AND_MEAN

#include <SDKDDKVer.h>
#include <windows.h>
#include <CommCtrl.h>

#include <string>
#include <filesystem>
#include <system_error>
#include <utility>      // std::exchange

namespace msc
{

/// <summary>
/// Implements a RAII wrapper for HANDLE. 
/// </summary>
class handle_t final
{
public:
    explicit handle_t(HANDLE handle) noexcept : _Handle(handle)
    {
    }

    // Move-only type
    handle_t(const handle_t & other) = delete;

    handle_t(handle_t && other) noexcept : _Handle(other._Handle)
    {
        other._Handle = INVALID_HANDLE_VALUE;
    }

    handle_t & operator =(const handle_t & other) = delete;

    handle_t & operator =(handle_t && other) noexcept
    {
        if (this != &other)
        {
            Reset();

            _Handle = other._Handle;
            other._Handle = INVALID_HANDLE_VALUE;
        }

        return *this;
    }

    ~handle_t() noexcept
    {
        Reset();
    }

    HANDLE Get() const noexcept
    {
        return _Handle;
    }

    operator HANDLE() const noexcept
    {
        return _Handle;
    }

    explicit operator bool() const noexcept
    {
        return _Handle != INVALID_HANDLE_VALUE;
    }

    bool IsValid() const noexcept
    {
        return _Handle != INVALID_HANDLE_VALUE;
    }

    void Reset() noexcept
    {
        if (_Handle != INVALID_HANDLE_VALUE)
        {
            ::CloseHandle(_Handle);
            _Handle = INVALID_HANDLE_VALUE;
        }
    }

private:
    HANDLE _Handle = INVALID_HANDLE_VALUE;
};

/// <summary>
/// Implements a RAII wrapper for CRITICAL_SECTION. 
/// </summary>
class critical_section_t
{
public:
    critical_section_t() noexcept
    {
        ::InitializeCriticalSection(&_cs);
    }

    critical_section_t(const critical_section_t &) = delete;
    critical_section_t(critical_section_t &&) = delete;

    critical_section_t & operator=(const critical_section_t &) = delete;
    critical_section_t & operator=(critical_section_t &&) = delete;

    ~critical_section_t() noexcept
    {
        ::DeleteCriticalSection(&_cs);
    }

    CRITICAL_SECTION * Get() noexcept
    {
        return &_cs;
    }

    void Enter() noexcept
    {
        ::EnterCriticalSection(&_cs);
    }

    bool TryEnter() noexcept
    {
        return ::TryEnterCriticalSection(&_cs) != 0;
    }

    void Leave() noexcept
    {
        ::LeaveCriticalSection(&_cs);
    }

    /* Standard C++ mutex interface */
    
    void lock() noexcept
    {
        ::EnterCriticalSection(&_cs);
    }

    bool try_lock() noexcept
    {
        return ::TryEnterCriticalSection(&_cs) != FALSE;
    }

    void unlock() noexcept
    {
        ::LeaveCriticalSection(&_cs);
    }

private:
    CRITICAL_SECTION _cs;
};

/// <summary>
/// Implements a synchronization lock. 
/// </summary>
class lock_t final
{
public:
    lock_t(critical_section_t & cs) : _cs(cs)
    {
        _cs.Enter();
    }

    lock_t(const lock_t &) = delete;
    lock_t(lock_t &&) = delete;

    lock_t & operator =(const lock_t &) = delete;
    lock_t & operator =(lock_t &&) = delete;

    ~lock_t()
    {
        _cs.Leave();
    }
     
private:
    critical_section_t & _cs;
};

/// <summary>
/// Implements a RAII wrapper for HMODULE.
/// </summary>
class module_t final
{
public:
    explicit module_t(HMODULE hModule, bool takeOwnership = true) noexcept : _Handle(hModule), _IsOwner(takeOwnership)
    {
    }

    explicit module_t(const std::wstring & filePath, bool asDataFile = false) : _Handle(::LoadLibraryExW(filePath.c_str(), nullptr, asDataFile ? LOAD_LIBRARY_AS_DATAFILE : 0)), _IsOwner(true)
    {
        if (_Handle == nullptr)
            ThrowLastError("LoadLibraryW failed");
    }

    // Move-only type
    module_t(const module_t & other) = delete;
    module_t(module_t && other) noexcept : _Handle(other.Release()) { }

    module_t & operator =(const module_t & other) = delete;
    module_t & operator =(module_t && other) noexcept
    {
        if (this != &other)
        {
            Reset();

            _Handle = other.Release();
        }

        return *this;
    }

    ~module_t() noexcept
    {
        Reset();
    }

    HMODULE Get() const noexcept
    {
        return _Handle;
    }

    explicit operator HMODULE() const noexcept
    {
        return _Handle;
    }

    explicit operator bool() const noexcept
    {
        return _Handle != nullptr;
    }

    HMODULE Release() noexcept
    {
        return std::exchange(_Handle, nullptr);
    }

    bool Reset() noexcept
    {
        if (_Handle == nullptr)
            return true;

        const BOOL Result = _IsOwner ? ::FreeLibrary(_Handle) : TRUE;

        if (Result)
            _Handle = nullptr;

        return Result != FALSE;
    }

    FARPROC GetFunctionAddress(const char * functionName) const noexcept
    {
        if ((_Handle == nullptr) || (functionName == nullptr))
            return nullptr;

        return ::GetProcAddress(_Handle, functionName);
    }

    template<typename Function>
    Function GetFunction(const char * functionName) const
    {
        if (_Handle == nullptr)
            throw std::logic_error("Module handle is null");

        if (functionName == nullptr)
            throw std::invalid_argument("Function name is null");

        const auto Address = ::GetProcAddress(_Handle, functionName);

        if (Address == nullptr)
            ThrowLastError("GetProcAddress failed");

        return (Function) Address;
    }

private:
    [[noreturn]]
    static void ThrowLastError(const char * message)
    {
        throw std::system_error((int) ::GetLastError(), std::system_category(), message);
    }

private:
    HMODULE _Handle = nullptr;
    bool _IsOwner = false;
};

/// <summary>
/// Implements a RAII wrapper for HIMAGELIST.
/// </summary>
class imagelist_t final
{
public:
    imagelist_t() noexcept : _hImageList(nullptr) { }
    imagelist_t(HIMAGELIST hImageList) noexcept : _hImageList(hImageList) { }

    // Move-only type
    imagelist_t(const imagelist_t & other) = delete;
    imagelist_t(imagelist_t && other) noexcept : _hImageList(other.Release()) { }

    imagelist_t & operator =(const imagelist_t & other) = delete;
    imagelist_t & operator =(imagelist_t && other) noexcept
    {
        if (this != &other)
        {
            Reset();

            _hImageList = other.Release();
        }

        return *this;
    }

    imagelist_t & operator =(HIMAGELIST hImageList) noexcept
    {
        Reset();

        _hImageList = hImageList;

        return *this;
    }

    ~imagelist_t()
    {
        Reset();
    }

    HIMAGELIST Get() const noexcept
    {
        return _hImageList;
    }

    operator HIMAGELIST() const noexcept
    {
        return _hImageList;
    }

    explicit operator bool() const noexcept
    {
        return _hImageList != nullptr;
    }

    HIMAGELIST Release() noexcept
    {
        return std::exchange(_hImageList, nullptr);
    }

    bool Reset() noexcept
    {
        if (_hImageList == nullptr)
            return true;

        const BOOL Result = ::ImageList_Destroy(_hImageList);

        _hImageList = nullptr;

        return Result != FALSE;
    }

private:
    HIMAGELIST _hImageList = nullptr;
};

/// <summary>
/// Implements a RAII wrapper for HICON.
/// </summary>
class icon_t final
{
public:
    icon_t() noexcept : _hIcon(nullptr) { }
    icon_t(HICON hIcon) noexcept : _hIcon(hIcon) { } // Take ownership

    // Move-only type
    icon_t(const icon_t & other) = delete;
    icon_t(icon_t && other) noexcept : _hIcon(other.Release()) { }

    icon_t & operator =(const icon_t & other) = delete;
    icon_t & operator =(icon_t && other) noexcept
    {
        if (this != &other)
        {
            Reset();

            _hIcon = other.Release();
        }

        return *this;
    }

    icon_t & operator =(HICON hIcon) noexcept
    {
        Reset();

        _hIcon = hIcon;

        return *this;
    }

    ~icon_t()
    {
        Reset();
    }

    HICON Get() const noexcept
    {
        return _hIcon;
    }

    operator HICON() const noexcept
    {
        return _hIcon;
    }

    explicit operator bool() const noexcept
    {
        return _hIcon != nullptr;
    }

    HICON Release() noexcept
    {
        return std::exchange(_hIcon, nullptr);
    }

    bool Reset() noexcept
    {
        if (_hIcon == nullptr)
            return true;

        const BOOL Result = ::DestroyIcon(_hIcon);

        _hIcon = nullptr;

        return Result != FALSE;
    }

private:
    HICON _hIcon = nullptr;
};

/// <summary>
/// Implements a RAII wrapper for HBRUSH.
/// </summary>
class brush_t final
{
public:
    explicit brush_t() : _hBrush(nullptr) { }

    explicit brush_t(COLORREF color) : _hBrush(::CreateSolidBrush(color))
    {
        if (_hBrush == nullptr)
            throw std::runtime_error("CreateSolidBrush() failed");
    }

    brush_t(int style, COLORREF color) : _hBrush(::CreateHatchBrush(style, color))
    {
        if (_hBrush == nullptr)
            throw std::runtime_error("CreateHatchBrush() failed");
    }

    explicit brush_t(HBRUSH hBrush) noexcept : _hBrush(hBrush) { } // Take ownership

    // Move-only type
    brush_t(const brush_t & other) = delete;
    brush_t(brush_t && other) noexcept : _hBrush(std::exchange(other._hBrush, nullptr)) { }

    brush_t & operator =(const brush_t & other) = delete;
    brush_t & operator =(brush_t && other) noexcept
    {
        if (this != &other)
        {
            Reset();

            _hBrush = std::exchange(other._hBrush, nullptr);
        }

        return *this;
    }

    ~brush_t() noexcept
    {
        Reset();
    }

    HBRUSH Get() const noexcept
    {
        return _hBrush;
    }

    operator HBRUSH() const noexcept
    {
        return _hBrush;
    }

    operator HGDIOBJ() const noexcept
    {
        return (HGDIOBJ) _hBrush;
    }

    explicit operator bool() const noexcept
    {
        return _hBrush != nullptr;
    }

    bool Reset() noexcept
    {
        if (_hBrush == nullptr)
            return true;

        const BOOL Result = ::DeleteObject(_hBrush);

        _hBrush = nullptr;

        return Result != FALSE;
    }

private:
    HBRUSH _hBrush = nullptr;
};

inline HGDIOBJ SelectObject(HDC hDC, const brush_t & brush) noexcept
{
    return ::SelectObject(hDC, brush.Get());
}

/// <summary>
/// Implements a RAII wrapper for HPEN.
/// </summary>
class pen_t final
{
public:
    explicit pen_t() : _hPen(nullptr) { }

    explicit pen_t(int width, COLORREF color) : _hPen(::CreatePen(PS_SOLID, width, color))
    {
        if (_hPen == nullptr)
            throw std::runtime_error("CreatePen() failed");
    }

    explicit pen_t(HPEN hPen) noexcept : _hPen(hPen) { } // Take ownership

    // Move-only type
    pen_t(const pen_t & other) = delete;
    pen_t(pen_t && other) noexcept : _hPen(std::exchange(other._hPen, nullptr)) { }

    pen_t & operator =(const pen_t & other) = delete;
    pen_t & operator =(pen_t && other) noexcept
    {
        if (this != &other)
        {
            Reset();

            _hPen = std::exchange(other._hPen, nullptr);
        }

        return *this;
    }

    ~pen_t() noexcept
    {
        Reset();
    }

    HPEN Get() const noexcept
    {
        return _hPen;
    }

    operator HPEN() const noexcept
    {
        return _hPen;
    }

    operator HGDIOBJ() const noexcept
    {
        return (HGDIOBJ) _hPen;
    }

    explicit operator bool() const noexcept
    {
        return _hPen != nullptr;
    }

    bool Reset() noexcept
    {
        if (_hPen == nullptr)
            return true;

        const BOOL Result = ::DeleteObject(_hPen);

        _hPen = nullptr;

        return Result != FALSE;
    }

private:
    HPEN _hPen = nullptr;
};

inline HGDIOBJ SelectObject(HDC hDC, const pen_t & pen) noexcept
{
    return ::SelectObject(hDC, pen.Get());
}

/// <summary>
/// Implements a RAII wrapper for SetThreadDpiAwarenessContext().
/// </summary>
class scoped_dpi_awareness_t
{
public:
    explicit scoped_dpi_awareness_t(DPI_AWARENESS_CONTEXT context) noexcept : _Previous(::SetThreadDpiAwarenessContext(context))
    {
    }

    ~scoped_dpi_awareness_t() noexcept
    {
        if (_Previous)
            ::SetThreadDpiAwarenessContext(_Previous);
    }

    scoped_dpi_awareness_t(const scoped_dpi_awareness_t&) = delete;
    scoped_dpi_awareness_t& operator=(const scoped_dpi_awareness_t&) = delete;

    bool IsValid() const noexcept
    {
        return _Previous != nullptr;
    }

private:
    DPI_AWARENESS_CONTEXT _Previous = nullptr;
};

}
