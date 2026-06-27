#include "hooks.h"

#include <cwchar>
#include <windows.h>

namespace {

bool is_launcher_process() {
    wchar_t path[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, path, MAX_PATH)) {
        return false;
    }
    const wchar_t* name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    return _wcsicmp(name, L"shiro_launcher.exe") == 0;
}

bool g_hooks_attached = false;

}  // namespace

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        if (!is_launcher_process()) {
            g_hooks_attached = shiro::attach_hooks();
        }
    } else if (reason == DLL_PROCESS_DETACH) {
        if (g_hooks_attached) {
            shiro::detach_hooks();
            g_hooks_attached = false;
        }
    }
    return TRUE;
}
