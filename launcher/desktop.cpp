// Asks the desktop (Explorer) to start a program, so that it doesn't become a child of ours.
#include <windows.h>
#include <exdisp.h>
#include <shldisp.h>
#include <shlobj.h>
#include "hidpads.h"

namespace {
template <class T> struct Held {  // Lets go of a COM object at the end.
    T *p = nullptr;
    ~Held() { if (p) p->Release(); }
    T *operator->() { return p; }
};

bool ask(const wchar_t *file, const wchar_t *args) {
    Held<IShellWindows> windows;
    Held<IDispatch> found, background, app;
    Held<IServiceProvider> provider;
    Held<IShellBrowser> browser;
    Held<IShellView> view;
    Held<IShellFolderViewDual> folder;
    Held<IShellDispatch2> shell;
    VARIANT desktop, none;
    VariantInit(&desktop);
    VariantInit(&none);
    desktop.vt = VT_I4;
    desktop.lVal = CSIDL_DESKTOP;
    long window;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, NULL, CLSCTX_LOCAL_SERVER, IID_IShellWindows, (void **)&windows.p)) ||
        windows->FindWindowSW(&desktop, &none, SWC_DESKTOP, &window, SWFO_NEEDDISPATCH, &found.p) != S_OK || !found.p ||
        FAILED(found->QueryInterface(IID_IServiceProvider, (void **)&provider.p)) ||
        FAILED(provider->QueryService(SID_STopLevelBrowser, IID_IShellBrowser, (void **)&browser.p)) ||
        FAILED(browser->QueryActiveShellView(&view.p)) ||
        FAILED(view->GetItemObject(SVGIO_BACKGROUND, IID_IDispatch, (void **)&background.p)) ||
        FAILED(background->QueryInterface(IID_IShellFolderViewDual, (void **)&folder.p)) ||
        FAILED(folder->get_Application(&app.p)) ||
        FAILED(app->QueryInterface(IID_IShellDispatch2, (void **)&shell.p))) return false;
    BSTR name = SysAllocString(file);
    VARIANT given, show;
    VariantInit(&given);
    VariantInit(&show);
    given.vt = VT_BSTR;
    given.bstrVal = SysAllocString(args);
    show.vt = VT_I4;
    show.lVal = SW_SHOWNOACTIVATE;
    HRESULT result = shell->ShellExecute(name, given, none, none, show);
    SysFreeString(name);
    VariantClear(&given);
    return SUCCEEDED(result);
}
}  // namespace

extern "C" BOOL run_from_desktop(const wchar_t *file, const wchar_t *args) {
    HRESULT ready = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    bool done = ask(file, args);
    if (SUCCEEDED(ready)) CoUninitialize();
    return done;
}
