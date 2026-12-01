// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "ShellRun.hpp"

#include "WinSdk.h"
#include "lighting/Log.hpp"

#include <exdisp.h>
#include <shellapi.h>
#include <shldisp.h>
#include <shlguid.h>
#include <shlobj.h>

namespace shell_run {

namespace {

/// COM on this thread for as long as it lives (any apartment will do for these calls)
struct ComScope
{
    bool uninit = false;
    ComScope()
    {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        uninit = SUCCEEDED(hr); // S_FALSE too; RPC_E_CHANGED_MODE: COM is already up (MTA)
    }
    ~ComScope()
    {
        if (uninit)
            CoUninitialize();
    }
};

template<typename T> void SafeRelease(T*& p)
{
    if (p)
        p->Release();
    p = nullptr;
}

VARIANT StringVariant(const std::wstring& s)
{
    VARIANT v;
    VariantInit(&v);
    if (!s.empty()) {
        v.vt = VT_BSTR;
        v.bstrVal = SysAllocString(s.c_str());
    }
    return v;
}

/* "Launch an unelevated process from an elevated one" (Raymond Chen): find the desktop's
 * shell view in Explorer and ask its Shell.Application object to do the ShellExecute. Explorer
 * runs as the signed-in user without elevation, so whatever starts gets the user's own rights. */
bool OpenThroughDesktop(const std::wstring& what, const std::wstring& args, const std::wstring& dir)
{
    ComScope com;
    IShellWindows* windows = nullptr;
    IDispatch* desktop = nullptr;
    IServiceProvider* provider = nullptr;
    IShellBrowser* browser = nullptr;
    IShellView* view = nullptr;
    IDispatch* background = nullptr;
    IShellFolderViewDual* folder_view = nullptr;
    IDispatch* application = nullptr;
    IShellDispatch2* shell = nullptr;
    bool ok = false;
    VARIANT location, empty;
    VariantInit(&location);
    VariantInit(&empty);
    location.vt = VT_I4;
    location.lVal = CSIDL_DESKTOP;
    long hwnd = 0;
    HRESULT hr = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_IShellWindows,
                                  reinterpret_cast<void**>(&windows));
    if (SUCCEEDED(hr))
        hr = windows->FindWindowSW(&location, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &desktop);
    if (hr == S_OK && desktop)
        hr = desktop->QueryInterface(IID_IServiceProvider, reinterpret_cast<void**>(&provider));
    else if (SUCCEEDED(hr))
        hr = E_FAIL;
    if (SUCCEEDED(hr))
        hr = provider->QueryService(SID_STopLevelBrowser, IID_IShellBrowser, reinterpret_cast<void**>(&browser));
    if (SUCCEEDED(hr))
        hr = browser->QueryActiveShellView(&view);
    if (SUCCEEDED(hr))
        hr = view->GetItemObject(SVGIO_BACKGROUND, IID_IDispatch, reinterpret_cast<void**>(&background));
    if (SUCCEEDED(hr))
        hr = background->QueryInterface(IID_IShellFolderViewDual, reinterpret_cast<void**>(&folder_view));
    if (SUCCEEDED(hr))
        hr = folder_view->get_Application(&application);
    if (SUCCEEDED(hr) && application)
        hr = application->QueryInterface(IID_IShellDispatch2, reinterpret_cast<void**>(&shell));
    else if (SUCCEEDED(hr))
        hr = E_FAIL;
    if (SUCCEEDED(hr)) {
        BSTR file = SysAllocString(what.c_str());
        VARIANT v_args = StringVariant(args), v_dir = StringVariant(dir), v_verb = StringVariant(L"open"), v_show;
        VariantInit(&v_show);
        v_show.vt = VT_I4;
        v_show.lVal = SW_SHOWNORMAL;
        hr = shell->ShellExecute(file, v_args, v_dir, v_verb, v_show);
        ok = SUCCEEDED(hr);
        SysFreeString(file);
        VariantClear(&v_args);
        VariantClear(&v_dir);
        VariantClear(&v_verb);
    }
    if (!ok)
        hdrlog::Write("Shell: asking the desktop to start a program failed (0x%08lx)", static_cast<unsigned long>(hr));
    SafeRelease(shell);
    SafeRelease(application);
    SafeRelease(folder_view);
    SafeRelease(background);
    SafeRelease(view);
    SafeRelease(browser);
    SafeRelease(provider);
    SafeRelease(desktop);
    SafeRelease(windows);
    return ok;
}

} // namespace

bool OpenAsUser(const std::wstring& what, const std::wstring& args, const std::wstring& dir)
{
    ComScope com;
    auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", what.c_str(), args.empty() ? nullptr : args.c_str(),
                                                          dir.empty() ? nullptr : dir.c_str(), SW_SHOWNORMAL));
    return result > 32;
}

bool RestartThroughDesktop(const std::wstring& exe, const std::wstring& args, const std::wstring& dir)
{
    return OpenThroughDesktop(exe, args, dir);
}

bool RunElevated(const std::wstring& exe, const std::wstring& params, const std::wstring& dir, bool wait, bool hidden, uint32_t wait_ms,
                 unsigned long* exit_code, unsigned long* start_error)
{
    if (start_error)
        *start_error = 0;
    ComScope com;
    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = exe.c_str();
    sei.lpParameters = params.empty() ? nullptr : params.c_str();
    sei.lpDirectory = dir.empty() ? nullptr : dir.c_str();
    sei.nShow = hidden ? SW_HIDE : SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) {
        if (start_error)
            *start_error = GetLastError();
        return false;
    }
    HANDLE process = sei.hProcess;
    bool ok = true;
    if (process && wait) {
        DWORD code = 1;
        ok = WaitForSingleObject(process, wait_ms) == WAIT_OBJECT_0 && GetExitCodeProcess(process, &code);
        if (exit_code)
            *exit_code = ok ? code : ~0ul;
    }
    if (process)
        CloseHandle(process);
    return ok;
}

} // namespace shell_run
