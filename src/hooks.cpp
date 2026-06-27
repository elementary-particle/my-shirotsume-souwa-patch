#include "hooks.h"

#include "encoding.h"

#include <commdlg.h>
#include <detours.h>
#include <imm.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <vfw.h>
#include <winver.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace shiro {
namespace {

template <typename T>
void attach(T** target, T* replacement) {
    DetourAttach(reinterpret_cast<PVOID*>(target), reinterpret_cast<PVOID>(replacement));
}

template <typename T>
void detach(T** target, T* replacement) {
    DetourDetach(reinterpret_cast<PVOID*>(target), reinterpret_cast<PVOID>(replacement));
}

auto RealCreateFileA = CreateFileA;
auto RealDeleteFileA = DeleteFileA;
auto RealGetFileAttributesA = GetFileAttributesA;
auto RealCreateDirectoryA = CreateDirectoryA;
auto RealFindFirstFileA = FindFirstFileA;
auto RealFindNextFileA = FindNextFileA;
auto RealGetCurrentDirectoryA = GetCurrentDirectoryA;
auto RealGetTempPathA = GetTempPathA;
auto RealGetWindowsDirectoryA = GetWindowsDirectoryA;
auto RealGetSystemDirectoryA = GetSystemDirectoryA;
auto RealGetModuleFileNameA = GetModuleFileNameA;
auto RealGetModuleFileNameW = GetModuleFileNameW;
auto RealGetDriveTypeA = GetDriveTypeA;
auto RealGetDiskFreeSpaceA = GetDiskFreeSpaceA;
auto RealFindResourceA = FindResourceA;
auto RealGetCommandLineA = GetCommandLineA;
auto RealGetStartupInfoA = GetStartupInfoA;
auto RealFreeEnvironmentStringsA = FreeEnvironmentStringsA;
auto RealSetEnvironmentVariableA = SetEnvironmentVariableA;
auto RealGetComputerNameA = GetComputerNameA;
auto RealGetACP = GetACP;
auto RealMultiByteToWideChar = MultiByteToWideChar;
auto RealWideCharToMultiByte = WideCharToMultiByte;
auto RealGetLocaleInfoA = GetLocaleInfoA;
auto RealGetStringTypeA = GetStringTypeA;
auto RealCompareStringA = CompareStringA;
auto RealLCMapStringA = LCMapStringA;
auto RealGetVersionExA = GetVersionExA;
auto RealCreateProcessA = CreateProcessA;
auto RealCreateMutexA = CreateMutexA;
auto RealCreateEventA = CreateEventA;
auto RealLoadLibraryA = LoadLibraryA;
auto RealGetModuleHandleA = GetModuleHandleA;
auto RealFormatMessageA = FormatMessageA;

auto RealMessageBoxA = MessageBoxA;
auto RealMessageBoxIndirectA = MessageBoxIndirectA;
auto RealRegisterClassExA = RegisterClassExA;
auto RealCreateWindowExA = CreateWindowExA;
auto RealSetWindowTextA = SetWindowTextA;
auto RealGetWindowTextA = GetWindowTextA;
auto RealGetWindowTextLengthA = GetWindowTextLengthA;
auto RealGetClassNameA = GetClassNameA;
auto RealGetClassInfoExA = GetClassInfoExA;
auto RealLoadIconA = LoadIconA;
auto RealLoadCursorA = LoadCursorA;
auto RealSendMessageA = SendMessageA;
auto RealPostMessageA = PostMessageA;
auto RealDefWindowProcA = DefWindowProcA;
auto RealDispatchMessageA = DispatchMessageA;
auto RealPeekMessageA = PeekMessageA;
auto RealDialogBoxParamA = DialogBoxParamA;
auto RealCreateDialogParamA = CreateDialogParamA;

auto RealCreateFontA = CreateFontA;
auto RealTextOutA = TextOutA;
auto RealGetTextExtentPoint32A = GetTextExtentPoint32A;
auto RealGetTextMetricsA = GetTextMetricsA;
auto RealEnumFontFamiliesExA = EnumFontFamiliesExA;

auto RealImmSetCompositionFontA = ImmSetCompositionFontA;
auto RealImmGetCompositionStringA = ImmGetCompositionStringA;

auto RealShellExecuteA = ShellExecuteA;
auto RealRegCreateKeyExA = RegCreateKeyExA;
auto RealRegQueryValueExA = RegQueryValueExA;
auto RealGetOpenFileNameA = GetOpenFileNameA;
auto RealGetFileVersionInfoSizeA = GetFileVersionInfoSizeA;
auto RealGetFileVersionInfoA = GetFileVersionInfoA;
auto RealVerQueryValueA = VerQueryValueA;
auto RealAVIFileOpenA = AVIFileOpenA;
auto RealAVIStreamInfoA = AVIStreamInfoA;
auto RealMixerGetDevCapsA = mixerGetDevCapsA;
auto RealMixerGetLineInfoA = mixerGetLineInfoA;
auto RealMixerGetLineControlsA = mixerGetLineControlsA;
auto RealMixerGetControlDetailsA = mixerGetControlDetailsA;

using FileReadWholeFileAllocFn = int(__cdecl*)(int path_object, LPVOID* out_buffer, DWORD* out_size);
FileReadWholeFileAllocFn RealFileReadWholeFileAlloc = nullptr;
using ResourceLoadWholeFileOrPackFn = int(__thiscall*)(int resource, int path_object, char allow_filesystem);
ResourceLoadWholeFileOrPackFn RealResourceLoadWholeFileOrPack = nullptr;
using PathGetNarrowStringFn = int(__thiscall*)(int path_object);
PathGetNarrowStringFn GamePathGetNarrowString = nullptr;

std::string g_command_line_a;
thread_local std::string g_ver_query_a;

constexpr uintptr_t kFileReadWholeFileAllocRva = 0x53570;
constexpr uintptr_t kResourceLoadWholeFileOrPackRva = 0x4F980;
constexpr uintptr_t kPathGetNarrowStringRva = 0x51570;

std::filesystem::path patch_module_dir();

bool script_hook_enabled() {
    wchar_t value[8]{};
    return GetEnvironmentVariableW(L"SHIRO_ENABLE_INTERNAL_SCRIPT_HOOK", value, static_cast<DWORD>(std::size(value))) != 0;
}

void debug_log(const std::wstring& message) {
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    std::ofstream log(patch_module_dir() / L"shiro_patch.log", std::ios::binary | std::ios::app);
    if (log) {
        const int size = WideCharToMultiByte(CP_UTF8, 0, message.c_str(), static_cast<int>(message.size()), nullptr, 0, nullptr, nullptr);
        if (size > 0) {
            std::string utf8(static_cast<size_t>(size), '\0');
            WideCharToMultiByte(CP_UTF8, 0, message.c_str(), static_cast<int>(message.size()), utf8.data(), size, nullptr, nullptr);
            log << utf8;
        }
        log << "\n";
    }
}

const char* game_string_data(int string_object) {
    if (!string_object || IsBadReadPtr(reinterpret_cast<const void*>(string_object), 28)) {
        return nullptr;
    }
    const auto capacity = *reinterpret_cast<const unsigned int*>(string_object + 24);
    if (capacity < 0x10) {
        return reinterpret_cast<const char*>(string_object + 4);
    }
    const auto text = *reinterpret_cast<const char* const*>(string_object + 4);
    return text && !IsBadReadPtr(text, 1) ? text : nullptr;
}

std::string game_path_object_to_sjis(int path_object) {
    if (!path_object || IsBadReadPtr(reinterpret_cast<const void*>(path_object + 4), sizeof(int))) {
        return {};
    }
    const int backing = *reinterpret_cast<const int*>(path_object + 4);
    if (!backing || IsBadReadPtr(reinterpret_cast<const void*>(backing), 0x40)) {
        return {};
    }

    const int original_string = backing + 4;
    if (const char* text = game_string_data(original_string)) {
        return text;
    }
    if (GamePathGetNarrowString) {
        const int generated_string = GamePathGetNarrowString(path_object);
        if (const char* text = game_string_data(generated_string)) {
            return text;
        }
    }
    return {};
}

std::filesystem::path patch_module_dir() {
    HMODULE module = nullptr;
    GetModuleHandleExW(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&patch_module_dir),
        &module);

    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(module, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return std::filesystem::current_path();
        }
        if (length < buffer.size() - 1) {
            buffer.resize(length);
            return std::filesystem::path(buffer).parent_path();
        }
        buffer.resize(buffer.size() * 2);
    }
}

std::vector<std::filesystem::path> script_patch_roots() {
    return {patch_module_dir() / L"patch"};
}

std::filesystem::path game_relative_script_path(const std::filesystem::path& script_path) {
    if (!script_path.is_absolute()) {
        return script_path;
    }

    std::wstring current_dir(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetCurrentDirectoryW(static_cast<DWORD>(current_dir.size()), current_dir.data());
        if (length == 0) {
            return {};
        }
        if (length < current_dir.size()) {
            current_dir.resize(length);
            break;
        }
        current_dir.resize(length + 1);
    }

    std::error_code ec;
    const auto relative = std::filesystem::relative(script_path, std::filesystem::path(current_dir), ec);
    if (ec || relative.empty() || relative.native().rfind(L"..", 0) == 0) {
        return {};
    }
    return relative;
}

bool is_txt_path(const std::filesystem::path& path) {
    return _wcsicmp(path.extension().c_str(), L".txt") == 0;
}

std::filesystem::path find_script_replacement(const std::string& sjis_path) {
    if (sjis_path.empty()) {
        return {};
    }

    std::wstring wide_path = sjis_to_wide(sjis_path.c_str(), static_cast<int>(sjis_path.size()));
    std::replace(wide_path.begin(), wide_path.end(), L'/', L'\\');
    const std::filesystem::path script_path(wide_path);
    if (!is_txt_path(script_path)) {
        return {};
    }

    const std::filesystem::path relative_script_path = game_relative_script_path(script_path);
    if (relative_script_path.empty() || relative_script_path.is_absolute() || !is_txt_path(relative_script_path)) {
        return {};
    }

    for (const auto& part : relative_script_path) {
        if (part == L".." || part == L".") {
            return {};
        }
    }

    for (const auto& root : script_patch_roots()) {
        const auto candidate = root / relative_script_path;
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec)) {
            return candidate;
        }
    }
    return {};
}

bool read_replacement_script(const std::filesystem::path& path, LPVOID* out_buffer, DWORD* out_size) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return false;
    }
    std::string data{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    if (data.size() > MAXDWORD - 1) {
        return false;
    }

    auto* buffer = static_cast<char*>(GlobalAlloc(0x10u, data.size() + 1));
    if (!buffer) {
        return false;
    }
    memcpy(buffer, data.data(), data.size());
    buffer[data.size()] = '\0';
    *out_buffer = buffer;
    *out_size = static_cast<DWORD>(data.size());
    return true;
}

int __cdecl HookFileReadWholeFileAlloc(int path_object, LPVOID* out_buffer, DWORD* out_size) {
    const std::string game_path = game_path_object_to_sjis(path_object);
    const std::filesystem::path replacement = find_script_replacement(game_path);
    if (!game_path.empty()) {
        std::wstring wide_path = sjis_to_wide(game_path.c_str(), static_cast<int>(game_path.size()));
        std::replace(wide_path.begin(), wide_path.end(), L'/', L'\\');
        if (is_txt_path(std::filesystem::path(wide_path))) {
            debug_log(L"read txt " + wide_path + (replacement.empty() ? L" miss" : L" hit"));
        }
    }
    if (!replacement.empty() && read_replacement_script(replacement, out_buffer, out_size)) {
        debug_log(
            L"replace " +
            sjis_to_wide(game_path.c_str(), static_cast<int>(game_path.size())) +
            L" <- " + replacement.wstring());
        return 0;
    }
    if (!replacement.empty()) {
        debug_log(L"replace failed " + replacement.wstring());
    }
    return RealFileReadWholeFileAlloc(path_object, out_buffer, out_size);
}

int __fastcall HookResourceLoadWholeFileOrPack(int resource, void*, int path_object, char allow_filesystem) {
    const std::string game_path = game_path_object_to_sjis(path_object);
    if (game_path.empty()) {
        return RealResourceLoadWholeFileOrPack(resource, path_object, allow_filesystem);
    }

    const std::wstring wide_path = sjis_to_wide(game_path.c_str(), static_cast<int>(game_path.size()));
    std::wstring normalized = wide_path;
    std::replace(normalized.begin(), normalized.end(), L'/', L'\\');
    const std::filesystem::path script_path(normalized);
    debug_log(L"resource allow=" + std::to_wstring(static_cast<int>(allow_filesystem)) + L" " + wide_path);
    if (!allow_filesystem && is_txt_path(script_path)) {
        debug_log(L"script fs-first " + wide_path);
        return RealResourceLoadWholeFileOrPack(resource, path_object, 1);
    }

    return RealResourceLoadWholeFileOrPack(resource, path_object, allow_filesystem);
}

std::wstring quote_wide_arg(const std::wstring& arg) {
    std::wstring quoted = L"\"";
    size_t slash_count = 0;
    for (const wchar_t ch : arg) {
        if (ch == L'\\') {
            ++slash_count;
            continue;
        }
        if (ch == L'"') {
            quoted.append(slash_count * 2 + 1, L'\\');
            quoted.push_back(ch);
            slash_count = 0;
            continue;
        }
        quoted.append(slash_count, L'\\');
        slash_count = 0;
        quoted.push_back(ch);
    }
    quoted.append(slash_count * 2, L'\\');
    quoted.push_back(L'"');
    return quoted;
}

std::wstring command_line_with_safe_argv0() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv || argc == 0) {
        if (argv) {
            LocalFree(argv);
        }
        return GetCommandLineW();
    }

    wchar_t module_path[MAX_PATH * 4]{};
    GetModuleFileNameW(nullptr, module_path, static_cast<DWORD>(std::size(module_path)));
    std::wstring command_line = quote_wide_arg(sjis_to_wide(path_to_sjis(module_path).c_str()));
    for (int i = 1; i < argc; ++i) {
        command_line.push_back(L' ');
        command_line += quote_wide_arg(argv[i]);
    }
    LocalFree(argv);
    return command_line;
}

std::wstring sjis_multisz_to_wide_multisz(const char* value) {
    if (!value) {
        return {};
    }
    std::wstring result;
    const char* cursor = value;
    while (*cursor) {
        const size_t len = strlen(cursor);
        result += sjis_to_wide(cursor, static_cast<int>(len));
        result.push_back(L'\0');
        cursor += len + 1;
    }
    result.push_back(L'\0');
    return result;
}

HANDLE WINAPI HookCreateFileA(LPCSTR file, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD creation, DWORD flags, HANDLE template_file) {
    const std::wstring wfile = sjis_to_wide(file);
    return CreateFileW(wfile.c_str(), access, share, sa, creation, flags, template_file);
}

BOOL WINAPI HookDeleteFileA(LPCSTR file) {
    const std::wstring wfile = sjis_to_wide(file);
    return DeleteFileW(wfile.c_str());
}

DWORD WINAPI HookGetFileAttributesA(LPCSTR file) {
    const std::wstring wfile = sjis_to_wide(file);
    return GetFileAttributesW(wfile.c_str());
}

BOOL WINAPI HookCreateDirectoryA(LPCSTR path, LPSECURITY_ATTRIBUTES sa) {
    const std::wstring wpath = sjis_to_wide(path);
    return CreateDirectoryW(wpath.c_str(), sa);
}

HANDLE WINAPI HookFindFirstFileA(LPCSTR pattern, LPWIN32_FIND_DATAA data) {
    WIN32_FIND_DATAW wide_data{};
    const std::wstring wpattern = sjis_to_wide(pattern);
    const HANDLE result = FindFirstFileW(wpattern.c_str(), &wide_data);
    if (result != INVALID_HANDLE_VALUE) {
        copy_find_data_w_to_a(wide_data, data);
    }
    return result;
}

BOOL WINAPI HookFindNextFileA(HANDLE find, LPWIN32_FIND_DATAA data) {
    WIN32_FIND_DATAW wide_data{};
    const BOOL result = FindNextFileW(find, &wide_data);
    if (result) {
        copy_find_data_w_to_a(wide_data, data);
    }
    return result;
}

DWORD WINAPI HookGetCurrentDirectoryA(DWORD size, LPSTR buffer) {
    std::vector<wchar_t> wide(MAX_PATH * 4);
    const DWORD result = GetCurrentDirectoryW(static_cast<DWORD>(wide.size()), wide.data());
    if (result == 0) {
        return 0;
    }
    DWORD need = 0;
    write_sjis_path(buffer, size, wide.data(), &need);
    return need;
}

DWORD WINAPI HookGetTempPathA(DWORD size, LPSTR buffer) {
    std::vector<wchar_t> wide(MAX_PATH * 4);
    const DWORD result = GetTempPathW(static_cast<DWORD>(wide.size()), wide.data());
    if (result == 0) {
        return 0;
    }
    DWORD need = 0;
    write_sjis_path(buffer, size, wide.data(), &need);
    return need;
}

UINT WINAPI HookGetWindowsDirectoryA(LPSTR buffer, UINT size) {
    wchar_t wide[MAX_PATH]{};
    const UINT result = GetWindowsDirectoryW(wide, MAX_PATH);
    if (result == 0) {
        return 0;
    }
    DWORD need = 0;
    write_sjis_path(buffer, size, wide, &need);
    return need;
}

UINT WINAPI HookGetSystemDirectoryA(LPSTR buffer, UINT size) {
    wchar_t wide[MAX_PATH]{};
    const UINT result = GetSystemDirectoryW(wide, MAX_PATH);
    if (result == 0) {
        return 0;
    }
    DWORD need = 0;
    write_sjis_path(buffer, size, wide, &need);
    return need;
}

DWORD WINAPI HookGetModuleFileNameA(HMODULE module, LPSTR buffer, DWORD size) {
    std::vector<wchar_t> wide(MAX_PATH * 4);
    const DWORD result = GetModuleFileNameW(module, wide.data(), static_cast<DWORD>(wide.size()));
    if (result == 0) {
        return 0;
    }
    DWORD need = 0;
    write_sjis_path(buffer, size, wide.data(), &need);
    return need;
}

DWORD WINAPI HookGetModuleFileNameW(HMODULE module, LPWSTR buffer, DWORD size) {
    std::vector<wchar_t> wide(MAX_PATH * 4);
    const DWORD result = RealGetModuleFileNameW(module, wide.data(), static_cast<DWORD>(wide.size()));
    if (result == 0) {
        return 0;
    }

    const std::wstring safe = sjis_to_wide(path_to_sjis(wide.data()).c_str());
    const DWORD need = static_cast<DWORD>(safe.size());
    if (!buffer || size == 0) {
        return need;
    }

    const DWORD copy = (need < size) ? need : size - 1;
    std::copy_n(safe.c_str(), copy, buffer);
    buffer[copy] = L'\0';
    return need;
}

UINT WINAPI HookGetDriveTypeA(LPCSTR root) {
    const std::wstring wroot = sjis_to_wide(root);
    return GetDriveTypeW(root ? wroot.c_str() : nullptr);
}

BOOL WINAPI HookGetDiskFreeSpaceA(LPCSTR root, LPDWORD sectors, LPDWORD bytes, LPDWORD free_clusters, LPDWORD clusters) {
    const std::wstring wroot = sjis_to_wide(root);
    return GetDiskFreeSpaceW(root ? wroot.c_str() : nullptr, sectors, bytes, free_clusters, clusters);
}

HRSRC WINAPI HookFindResourceA(HMODULE module, LPCSTR name, LPCSTR type) {
    std::wstring wname;
    std::wstring wtype;
    return FindResourceW(module, widen_resource(name, wname), widen_resource(type, wtype));
}

LPSTR WINAPI HookGetCommandLineA() {
    const std::wstring command_line = command_line_with_safe_argv0();
    g_command_line_a = wide_to_sjis(command_line.c_str());
    return g_command_line_a.data();
}

void WINAPI HookGetStartupInfoA(LPSTARTUPINFOA info) {
    STARTUPINFOW wide_info{};
    wide_info.cb = sizeof(wide_info);
    GetStartupInfoW(&wide_info);
    info->cb = sizeof(*info);
    info->lpReserved = nullptr;
    info->lpDesktop = nullptr;
    info->lpTitle = nullptr;
    info->dwX = wide_info.dwX;
    info->dwY = wide_info.dwY;
    info->dwXSize = wide_info.dwXSize;
    info->dwYSize = wide_info.dwYSize;
    info->dwXCountChars = wide_info.dwXCountChars;
    info->dwYCountChars = wide_info.dwYCountChars;
    info->dwFillAttribute = wide_info.dwFillAttribute;
    info->dwFlags = wide_info.dwFlags;
    info->wShowWindow = wide_info.wShowWindow;
    info->cbReserved2 = wide_info.cbReserved2;
    info->lpReserved2 = wide_info.lpReserved2;
    info->hStdInput = wide_info.hStdInput;
    info->hStdOutput = wide_info.hStdOutput;
    info->hStdError = wide_info.hStdError;
}

BOOL WINAPI HookFreeEnvironmentStringsA(LPCH env) {
    return RealFreeEnvironmentStringsA(env);
}

BOOL WINAPI HookSetEnvironmentVariableA(LPCSTR name, LPCSTR value) {
    const std::wstring wname = sjis_to_wide(name);
    const std::wstring wvalue = sjis_to_wide(value);
    return SetEnvironmentVariableW(wname.c_str(), value ? wvalue.c_str() : nullptr);
}

BOOL WINAPI HookGetComputerNameA(LPSTR buffer, LPDWORD size) {
    wchar_t wide[MAX_COMPUTERNAME_LENGTH + 1]{};
    DWORD wide_size = MAX_COMPUTERNAME_LENGTH + 1;
    if (!GetComputerNameW(wide, &wide_size)) {
        return FALSE;
    }
    DWORD need = 0;
    const bool ok = write_sjis(buffer, size ? *size : 0, wide, &need);
    if (size) {
        *size = need;
    }
    return ok;
}

UINT WINAPI HookGetACP() {
    return kGameCodePage;
}

UINT effective_game_code_page(UINT code_page) {
    return (code_page == CP_ACP) ? kGameCodePage : code_page;
}

int WINAPI HookMultiByteToWideChar(UINT code_page, DWORD flags, LPCCH multi_byte, int multi_byte_count, LPWSTR wide, int wide_count) {
    return RealMultiByteToWideChar(effective_game_code_page(code_page), flags, multi_byte, multi_byte_count, wide, wide_count);
}

int WINAPI HookWideCharToMultiByte(
    UINT code_page,
    DWORD flags,
    LPCWCH wide,
    int wide_count,
    LPSTR multi_byte,
    int multi_byte_count,
    LPCCH default_char,
    LPBOOL used_default_char) {
    return RealWideCharToMultiByte(
        effective_game_code_page(code_page),
        flags,
        wide,
        wide_count,
        multi_byte,
        multi_byte_count,
        default_char,
        used_default_char);
}

int WINAPI HookGetLocaleInfoA(LCID locale, LCTYPE type, LPSTR data, int cch_data) {
    wchar_t wide[256]{};
    const int result = GetLocaleInfoW(locale, type, wide, 256);
    if (result == 0) {
        return 0;
    }
    DWORD need = 0;
    write_sjis(data, cch_data, wide, &need);
    return static_cast<int>(need + 1);
}

BOOL WINAPI HookGetStringTypeA(LCID, DWORD info_type, LPCSTR src, int cch_src, LPWORD chartype) {
    const std::wstring wide = sjis_to_wide(src, cch_src);
    return GetStringTypeW(info_type, wide.c_str(), cch_src == -1 ? -1 : static_cast<int>(wide.size()), chartype);
}

int WINAPI HookCompareStringA(LCID locale, DWORD flags, LPCSTR left, int cch_left, LPCSTR right, int cch_right) {
    const std::wstring wleft = sjis_to_wide(left, cch_left);
    const std::wstring wright = sjis_to_wide(right, cch_right);
    return CompareStringW(locale, flags, wleft.c_str(), cch_left == -1 ? -1 : static_cast<int>(wleft.size()), wright.c_str(), cch_right == -1 ? -1 : static_cast<int>(wright.size()));
}

int WINAPI HookLCMapStringA(LCID locale, DWORD flags, LPCSTR src, int cch_src, LPSTR dst, int cch_dst) {
    const std::wstring wsrc = sjis_to_wide(src, cch_src);
    const int wdst_len = LCMapStringW(locale, flags, wsrc.c_str(), cch_src == -1 ? -1 : static_cast<int>(wsrc.size()), nullptr, 0);
    if (wdst_len <= 0) {
        return 0;
    }
    std::wstring wdst(static_cast<size_t>(wdst_len), L'\0');
    const int mapped = LCMapStringW(locale, flags, wsrc.c_str(), cch_src == -1 ? -1 : static_cast<int>(wsrc.size()), wdst.data(), wdst_len);
    if (mapped <= 0) {
        return 0;
    }
    DWORD need = 0;
    write_sjis(dst, cch_dst, wdst.c_str(), &need);
    return static_cast<int>(need + (cch_src == -1 ? 1 : 0));
}

BOOL WINAPI HookGetVersionExA(LPOSVERSIONINFOA info) {
    if (!info) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (info->dwOSVersionInfoSize >= sizeof(OSVERSIONINFOEXA)) {
        OSVERSIONINFOEXW wide{};
        wide.dwOSVersionInfoSize = sizeof(wide);
        const BOOL result = GetVersionExW(reinterpret_cast<LPOSVERSIONINFOW>(&wide));
        if (!result) {
            return FALSE;
        }
        auto* out = reinterpret_cast<OSVERSIONINFOEXA*>(info);
        out->dwMajorVersion = wide.dwMajorVersion;
        out->dwMinorVersion = wide.dwMinorVersion;
        out->dwBuildNumber = wide.dwBuildNumber;
        out->dwPlatformId = wide.dwPlatformId;
        write_sjis(out->szCSDVersion, sizeof(out->szCSDVersion), wide.szCSDVersion);
        out->wServicePackMajor = wide.wServicePackMajor;
        out->wServicePackMinor = wide.wServicePackMinor;
        out->wSuiteMask = wide.wSuiteMask;
        out->wProductType = wide.wProductType;
        out->wReserved = wide.wReserved;
        return TRUE;
    }

    OSVERSIONINFOW wide{};
    wide.dwOSVersionInfoSize = sizeof(wide);
    const BOOL result = GetVersionExW(&wide);
    if (!result) {
        return FALSE;
    }
    info->dwMajorVersion = wide.dwMajorVersion;
    info->dwMinorVersion = wide.dwMinorVersion;
    info->dwBuildNumber = wide.dwBuildNumber;
    info->dwPlatformId = wide.dwPlatformId;
    write_sjis(info->szCSDVersion, sizeof(info->szCSDVersion), wide.szCSDVersion);
    return TRUE;
}

BOOL WINAPI HookCreateProcessA(LPCSTR app, LPSTR cmd, LPSECURITY_ATTRIBUTES proc_sa, LPSECURITY_ATTRIBUTES thread_sa, BOOL inherit, DWORD flags, LPVOID env, LPCSTR dir, LPSTARTUPINFOA si, LPPROCESS_INFORMATION pi) {
    const std::wstring wapp = sjis_to_wide(app);
    std::wstring wcmd = sjis_to_wide(cmd);
    const std::wstring wdir = sjis_to_wide(dir);
    STARTUPINFOW wide_si{};
    std::wstring desktop;
    std::wstring title;
    if (si) {
        wide_si.cb = sizeof(wide_si);
        wide_si.lpReserved = nullptr;
        desktop = sjis_to_wide(si->lpDesktop);
        title = sjis_to_wide(si->lpTitle);
        wide_si.lpDesktop = si->lpDesktop ? desktop.data() : nullptr;
        wide_si.lpTitle = si->lpTitle ? title.data() : nullptr;
        wide_si.dwX = si->dwX;
        wide_si.dwY = si->dwY;
        wide_si.dwXSize = si->dwXSize;
        wide_si.dwYSize = si->dwYSize;
        wide_si.dwXCountChars = si->dwXCountChars;
        wide_si.dwYCountChars = si->dwYCountChars;
        wide_si.dwFillAttribute = si->dwFillAttribute;
        wide_si.dwFlags = si->dwFlags;
        wide_si.wShowWindow = si->wShowWindow;
        wide_si.cbReserved2 = si->cbReserved2;
        wide_si.lpReserved2 = si->lpReserved2;
        wide_si.hStdInput = si->hStdInput;
        wide_si.hStdOutput = si->hStdOutput;
        wide_si.hStdError = si->hStdError;
    }
    return CreateProcessW(app ? wapp.c_str() : nullptr, cmd ? wcmd.data() : nullptr, proc_sa, thread_sa, inherit, flags, env, dir ? wdir.c_str() : nullptr, si ? &wide_si : nullptr, pi);
}

HANDLE WINAPI HookCreateMutexA(LPSECURITY_ATTRIBUTES sa, BOOL owner, LPCSTR name) {
    const std::wstring wname = sjis_to_wide(name);
    return CreateMutexW(sa, owner, name ? wname.c_str() : nullptr);
}

HANDLE WINAPI HookCreateEventA(LPSECURITY_ATTRIBUTES sa, BOOL manual, BOOL initial, LPCSTR name) {
    const std::wstring wname = sjis_to_wide(name);
    return CreateEventW(sa, manual, initial, name ? wname.c_str() : nullptr);
}

HMODULE WINAPI HookLoadLibraryA(LPCSTR file) {
    const std::wstring wfile = sjis_to_wide(file);
    return LoadLibraryW(wfile.c_str());
}

HMODULE WINAPI HookGetModuleHandleA(LPCSTR module) {
    const std::wstring wmodule = sjis_to_wide(module);
    return GetModuleHandleW(module ? wmodule.c_str() : nullptr);
}

DWORD WINAPI HookFormatMessageA(DWORD flags, LPCVOID source, DWORD msgid, DWORD langid, LPSTR buffer, DWORD size, va_list* args) {
    if (flags & FORMAT_MESSAGE_ALLOCATE_BUFFER) {
        LPWSTR wide_alloc = nullptr;
        const DWORD result = FormatMessageW(flags, source, msgid, langid, reinterpret_cast<LPWSTR>(&wide_alloc), size, args);
        if (result == 0) {
            return 0;
        }
        const std::string sjis = wide_to_sjis(wide_alloc);
        LocalFree(wide_alloc);
        auto** out = reinterpret_cast<LPSTR*>(buffer);
        *out = static_cast<LPSTR>(LocalAlloc(LMEM_FIXED, sjis.size() + 1));
        if (!*out) {
            SetLastError(ERROR_OUTOFMEMORY);
            return 0;
        }
        memcpy(*out, sjis.c_str(), sjis.size() + 1);
        return static_cast<DWORD>(sjis.size());
    }

    std::vector<wchar_t> wide(size ? size * 2 : 2048);
    const DWORD result = FormatMessageW(flags, source, msgid, langid, wide.data(), static_cast<DWORD>(wide.size()), args);
    if (result == 0) {
        return 0;
    }
    DWORD need = 0;
    write_sjis(buffer, size, wide.data(), &need);
    return need;
}

int WINAPI HookMessageBoxA(HWND hwnd, LPCSTR text, LPCSTR caption, UINT type) {
    const std::wstring wtext = sjis_to_wide(text);
    const std::wstring wcaption = sjis_to_wide(caption);
    return MessageBoxW(hwnd, text ? wtext.c_str() : nullptr, caption ? wcaption.c_str() : nullptr, type);
}

int WINAPI HookMessageBoxIndirectA(const MSGBOXPARAMSA* params) {
    if (!params) {
        return MessageBoxIndirectW(nullptr);
    }
    MSGBOXPARAMSW wide_params{};
    std::wstring text;
    std::wstring caption;
    std::wstring icon;
    wide_params.cbSize = sizeof(wide_params);
    wide_params.hwndOwner = params->hwndOwner;
    wide_params.hInstance = params->hInstance;
    wide_params.lpszText = widen_resource(params->lpszText, text);
    wide_params.lpszCaption = widen_resource(params->lpszCaption, caption);
    wide_params.dwStyle = params->dwStyle;
    wide_params.lpszIcon = widen_resource(params->lpszIcon, icon);
    wide_params.dwContextHelpId = params->dwContextHelpId;
    wide_params.lpfnMsgBoxCallback = params->lpfnMsgBoxCallback;
    wide_params.dwLanguageId = params->dwLanguageId;
    return MessageBoxIndirectW(&wide_params);
}

ATOM WINAPI HookRegisterClassExA(const WNDCLASSEXA* cls) {
    if (!cls) {
        return 0;
    }
    WNDCLASSEXW wide{};
    std::wstring menu;
    std::wstring class_name;
    wide.cbSize = sizeof(wide);
    wide.style = cls->style;
    wide.lpfnWndProc = cls->lpfnWndProc;
    wide.cbClsExtra = cls->cbClsExtra;
    wide.cbWndExtra = cls->cbWndExtra;
    wide.hInstance = cls->hInstance;
    wide.hIcon = cls->hIcon;
    wide.hCursor = cls->hCursor;
    wide.hbrBackground = cls->hbrBackground;
    wide.lpszMenuName = widen_resource(cls->lpszMenuName, menu);
    wide.lpszClassName = widen_resource(cls->lpszClassName, class_name);
    wide.hIconSm = cls->hIconSm;
    return RegisterClassExW(&wide);
}

HWND WINAPI HookCreateWindowExA(DWORD ex_style, LPCSTR class_name, LPCSTR window_name, DWORD style, int x, int y, int width, int height, HWND parent, HMENU menu, HINSTANCE instance, LPVOID param) {
    std::wstring wclass;
    std::wstring wname;
    return CreateWindowExW(ex_style, widen_resource(class_name, wclass), window_name ? (wname = sjis_to_wide(window_name)).c_str() : nullptr, style, x, y, width, height, parent, menu, instance, param);
}

BOOL WINAPI HookSetWindowTextA(HWND hwnd, LPCSTR text) {
    const std::wstring wtext = sjis_to_wide(text);
    return SetWindowTextW(hwnd, text ? wtext.c_str() : nullptr);
}

int WINAPI HookGetWindowTextA(HWND hwnd, LPSTR text, int max_count) {
    const int wide_len = GetWindowTextLengthW(hwnd);
    std::wstring wide(static_cast<size_t>(wide_len) + 1, L'\0');
    GetWindowTextW(hwnd, wide.data(), wide_len + 1);
    DWORD need = 0;
    write_sjis(text, max_count, wide.c_str(), &need);
    return need;
}

int WINAPI HookGetWindowTextLengthA(HWND hwnd) {
    const int wide_len = GetWindowTextLengthW(hwnd);
    std::wstring wide(static_cast<size_t>(wide_len) + 1, L'\0');
    GetWindowTextW(hwnd, wide.data(), wide_len + 1);
    return static_cast<int>(wide_to_sjis(wide.c_str()).size());
}

int WINAPI HookGetClassNameA(HWND hwnd, LPSTR class_name, int max_count) {
    wchar_t wide[256]{};
    const int result = GetClassNameW(hwnd, wide, 256);
    if (result == 0) {
        return 0;
    }
    DWORD need = 0;
    write_sjis(class_name, max_count, wide, &need);
    return need;
}

BOOL WINAPI HookGetClassInfoExA(HINSTANCE instance, LPCSTR class_name, LPWNDCLASSEXA cls) {
    std::wstring wclass;
    WNDCLASSEXW wide{};
    wide.cbSize = sizeof(wide);
    const BOOL result = GetClassInfoExW(instance, widen_resource(class_name, wclass), &wide);
    if (result && cls) {
        cls->cbSize = sizeof(*cls);
        cls->style = wide.style;
        cls->lpfnWndProc = wide.lpfnWndProc;
        cls->cbClsExtra = wide.cbClsExtra;
        cls->cbWndExtra = wide.cbWndExtra;
        cls->hInstance = wide.hInstance;
        cls->hIcon = wide.hIcon;
        cls->hCursor = wide.hCursor;
        cls->hbrBackground = wide.hbrBackground;
        cls->lpszMenuName = nullptr;
        cls->lpszClassName = class_name;
        cls->hIconSm = wide.hIconSm;
    }
    return result;
}

HICON WINAPI HookLoadIconA(HINSTANCE instance, LPCSTR icon) {
    std::wstring wicon;
    return LoadIconW(instance, widen_resource(icon, wicon));
}

HCURSOR WINAPI HookLoadCursorA(HINSTANCE instance, LPCSTR cursor) {
    std::wstring wcursor;
    return LoadCursorW(instance, widen_resource(cursor, wcursor));
}

LRESULT WINAPI HookSendMessageA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if ((msg == WM_SETTEXT || msg == WM_GETTEXT) && lp) {
        if (msg == WM_SETTEXT) {
            const std::wstring text = sjis_to_wide(reinterpret_cast<LPCSTR>(lp));
            return SendMessageW(hwnd, msg, wp, reinterpret_cast<LPARAM>(text.c_str()));
        }
        std::vector<wchar_t> wide(static_cast<size_t>(wp));
        const LRESULT result = SendMessageW(hwnd, msg, wp, reinterpret_cast<LPARAM>(wide.data()));
        write_sjis(reinterpret_cast<LPSTR>(lp), static_cast<DWORD>(wp), wide.data());
        return result;
    }
    return SendMessageW(hwnd, msg, wp, lp);
}

BOOL WINAPI HookPostMessageA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_SETTEXT && lp) {
        const std::wstring text = sjis_to_wide(reinterpret_cast<LPCSTR>(lp));
        return SendMessageW(hwnd, msg, wp, reinterpret_cast<LPARAM>(text.c_str())) != 0;
    }
    return PostMessageW(hwnd, msg, wp, lp);
}

LRESULT WINAPI HookDefWindowProcA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT WINAPI HookDispatchMessageA(const MSG* msg) {
    return DispatchMessageW(msg);
}

BOOL WINAPI HookPeekMessageA(LPMSG msg, HWND hwnd, UINT min_filter, UINT max_filter, UINT remove) {
    return PeekMessageW(msg, hwnd, min_filter, max_filter, remove);
}

INT_PTR WINAPI HookDialogBoxParamA(HINSTANCE instance, LPCSTR template_name, HWND parent, DLGPROC proc, LPARAM init) {
    std::wstring wtemplate;
    return DialogBoxParamW(instance, widen_resource(template_name, wtemplate), parent, proc, init);
}

HWND WINAPI HookCreateDialogParamA(HINSTANCE instance, LPCSTR template_name, HWND parent, DLGPROC proc, LPARAM init) {
    std::wstring wtemplate;
    return CreateDialogParamW(instance, widen_resource(template_name, wtemplate), parent, proc, init);
}

HFONT WINAPI HookCreateFontA(int height, int width, int escapement, int orientation, int weight, DWORD italic, DWORD underline, DWORD strikeout, DWORD charset, DWORD out_precision, DWORD clip_precision, DWORD quality, DWORD pitch_family, LPCSTR face) {
    const std::wstring wface = sjis_to_wide(face);
    const std::wstring mapped_face = face ? map_japanese_font_face(wface) : std::wstring{};
    const DWORD mapped_charset = mapped_face != wface ? DEFAULT_CHARSET : charset;
    static std::mutex font_log_mutex;
    static std::set<std::wstring> seen_fonts;
    const std::wstring key =
        wface + L"|" + mapped_face + L"|" + std::to_wstring(charset) + L"|" +
        std::to_wstring(mapped_charset) + L"|" + std::to_wstring(height) + L"|" +
        std::to_wstring(weight);
    bool should_log = false;
    {
        std::lock_guard lock(font_log_mutex);
        should_log = seen_fonts.insert(key).second;
    }
    if (should_log) {
        debug_log(
            L"font create face=\"" + wface +
            L"\" mapped=\"" + mapped_face +
            L"\" charset=" + std::to_wstring(charset) +
            L"->" + std::to_wstring(mapped_charset) +
            L" height=" + std::to_wstring(height) +
            L" weight=" + std::to_wstring(weight));
    }
    return CreateFontW(height, width, escapement, orientation, weight, italic, underline, strikeout, mapped_charset, out_precision, clip_precision, quality, pitch_family, face ? mapped_face.c_str() : nullptr);
}

BOOL WINAPI HookTextOutA(HDC dc, int x, int y, LPCSTR text, int count) {
    const std::wstring wtext = sjis_to_wide_display(text, count);
    return TextOutW(dc, x, y, wtext.c_str(), static_cast<int>(wtext.size()));
}

BOOL WINAPI HookGetTextExtentPoint32A(HDC dc, LPCSTR text, int count, LPSIZE size) {
    const std::wstring wtext = sjis_to_wide_display(text, count);
    return GetTextExtentPoint32W(dc, wtext.c_str(), static_cast<int>(wtext.size()), size);
}

BOOL WINAPI HookGetTextMetricsA(HDC dc, LPTEXTMETRICA metrics) {
    TEXTMETRICW wide{};
    const BOOL result = GetTextMetricsW(dc, &wide);
    if (result && metrics) {
        metrics->tmHeight = wide.tmHeight;
        metrics->tmAscent = wide.tmAscent;
        metrics->tmDescent = wide.tmDescent;
        metrics->tmInternalLeading = wide.tmInternalLeading;
        metrics->tmExternalLeading = wide.tmExternalLeading;
        metrics->tmAveCharWidth = wide.tmAveCharWidth;
        metrics->tmMaxCharWidth = wide.tmMaxCharWidth;
        metrics->tmWeight = wide.tmWeight;
        metrics->tmOverhang = wide.tmOverhang;
        metrics->tmDigitizedAspectX = wide.tmDigitizedAspectX;
        metrics->tmDigitizedAspectY = wide.tmDigitizedAspectY;
        metrics->tmFirstChar = static_cast<BYTE>(wide.tmFirstChar);
        metrics->tmLastChar = static_cast<BYTE>(wide.tmLastChar);
        metrics->tmDefaultChar = static_cast<BYTE>(wide.tmDefaultChar);
        metrics->tmBreakChar = static_cast<BYTE>(wide.tmBreakChar);
        metrics->tmItalic = wide.tmItalic;
        metrics->tmUnderlined = wide.tmUnderlined;
        metrics->tmStruckOut = wide.tmStruckOut;
        metrics->tmPitchAndFamily = wide.tmPitchAndFamily;
        metrics->tmCharSet = wide.tmCharSet;
    }
    return result;
}

struct EnumFontContext {
    FONTENUMPROCA callback;
    LPARAM param;
};

int CALLBACK EnumFontThunk(const LOGFONTW* lf, const TEXTMETRICW* tm, DWORD type, LPARAM param) {
    auto* ctx = reinterpret_cast<EnumFontContext*>(param);
    LOGFONTA lfa{};
    TEXTMETRICA tma{};
    copy_logfont_w_to_a(*lf, &lfa);
    tma.tmHeight = tm->tmHeight;
    tma.tmAscent = tm->tmAscent;
    tma.tmDescent = tm->tmDescent;
    tma.tmAveCharWidth = tm->tmAveCharWidth;
    tma.tmMaxCharWidth = tm->tmMaxCharWidth;
    tma.tmWeight = tm->tmWeight;
    tma.tmItalic = tm->tmItalic;
    tma.tmCharSet = tm->tmCharSet;
    return ctx->callback(&lfa, &tma, type, ctx->param);
}

int WINAPI HookEnumFontFamiliesExA(HDC dc, LPLOGFONTA lf, FONTENUMPROCA proc, LPARAM param, DWORD flags) {
    LOGFONTW wide{};
    if (lf) {
        copy_logfont_a_to_w(*lf, &wide);
        debug_log(
            L"font enum face=\"" + sjis_to_wide(lf->lfFaceName) +
            L"\" mapped=\"" + std::wstring(wide.lfFaceName) +
            L"\" charset=" + std::to_wstring(lf->lfCharSet) +
            L"->" + std::to_wstring(wide.lfCharSet));
    }
    EnumFontContext ctx{proc, param};
    return EnumFontFamiliesExW(dc, lf ? &wide : nullptr, EnumFontThunk, reinterpret_cast<LPARAM>(&ctx), flags);
}

BOOL WINAPI HookImmSetCompositionFontA(HIMC imc, LPLOGFONTA lf) {
    LOGFONTW wide{};
    if (lf) {
        copy_logfont_a_to_w(*lf, &wide);
        debug_log(
            L"font ime face=\"" + sjis_to_wide(lf->lfFaceName) +
            L"\" mapped=\"" + std::wstring(wide.lfFaceName) +
            L"\" charset=" + std::to_wstring(lf->lfCharSet) +
            L"->" + std::to_wstring(wide.lfCharSet));
    }
    return ImmSetCompositionFontW(imc, lf ? &wide : nullptr);
}

LONG WINAPI HookImmGetCompositionStringA(HIMC imc, DWORD index, LPVOID buffer, DWORD buffer_len) {
    const LONG wide_bytes = ImmGetCompositionStringW(imc, index, nullptr, 0);
    if (wide_bytes <= 0) {
        return wide_bytes;
    }
    std::wstring wide(static_cast<size_t>(wide_bytes / sizeof(wchar_t)), L'\0');
    const LONG result = ImmGetCompositionStringW(imc, index, wide.data(), wide_bytes);
    if (result <= 0) {
        return result;
    }
    const std::string sjis = wide_to_sjis(wide.c_str(), static_cast<int>(wide.size()));
    if (buffer && buffer_len) {
        memcpy(buffer, sjis.data(), std::min<DWORD>(buffer_len, static_cast<DWORD>(sjis.size())));
    }
    return static_cast<LONG>(sjis.size());
}

HINSTANCE WINAPI HookShellExecuteA(HWND hwnd, LPCSTR op, LPCSTR file, LPCSTR params, LPCSTR dir, INT show) {
    const std::wstring wop = sjis_to_wide(op);
    const std::wstring wfile = sjis_to_wide(file);
    const std::wstring wparams = sjis_to_wide(params);
    const std::wstring wdir = sjis_to_wide(dir);
    return ShellExecuteW(hwnd, op ? wop.c_str() : nullptr, file ? wfile.c_str() : nullptr, params ? wparams.c_str() : nullptr, dir ? wdir.c_str() : nullptr, show);
}

LSTATUS WINAPI HookRegCreateKeyExA(HKEY key, LPCSTR subkey, DWORD reserved, LPSTR cls, DWORD options, REGSAM sam, const LPSECURITY_ATTRIBUTES sa, PHKEY result_key, LPDWORD disposition) {
    const std::wstring wsubkey = sjis_to_wide(subkey);
    const std::wstring wclass = sjis_to_wide(cls);
    return RegCreateKeyExW(key, subkey ? wsubkey.c_str() : nullptr, reserved, cls ? const_cast<LPWSTR>(wclass.c_str()) : nullptr, options, sam, sa, result_key, disposition);
}

LSTATUS WINAPI HookRegQueryValueExA(HKEY key, LPCSTR name, LPDWORD reserved, LPDWORD type, LPBYTE data, LPDWORD cb_data) {
    const std::wstring wname = sjis_to_wide(name);
    std::vector<BYTE> wide_data(cb_data && *cb_data ? *cb_data * sizeof(wchar_t) : 4096);
    DWORD wide_cb = static_cast<DWORD>(wide_data.size());
    const LSTATUS status = RegQueryValueExW(key, name ? wname.c_str() : nullptr, reserved, type, wide_data.data(), &wide_cb);
    if (status != ERROR_SUCCESS) {
        return status;
    }
    if (type && (*type == REG_SZ || *type == REG_EXPAND_SZ || *type == REG_MULTI_SZ)) {
        const std::string sjis = wide_to_sjis(reinterpret_cast<const wchar_t*>(wide_data.data()), static_cast<int>(wide_cb / sizeof(wchar_t)));
        if (cb_data) {
            if (data && *cb_data >= sjis.size()) {
                memcpy(data, sjis.data(), sjis.size());
            }
            *cb_data = static_cast<DWORD>(sjis.size());
        }
        return ERROR_SUCCESS;
    }
    if (cb_data) {
        if (data && *cb_data >= wide_cb) {
            memcpy(data, wide_data.data(), wide_cb);
        }
        *cb_data = wide_cb;
    }
    return ERROR_SUCCESS;
}

BOOL WINAPI HookGetOpenFileNameA(LPOPENFILENAMEA ofn) {
    if (!ofn) {
        return FALSE;
    }

    OPENFILENAMEW wide{};
    std::wstring filter = sjis_multisz_to_wide_multisz(ofn->lpstrFilter);
    std::wstring custom_filter = sjis_multisz_to_wide_multisz(ofn->lpstrCustomFilter);
    std::wstring file = sjis_to_wide(ofn->lpstrFile);
    std::wstring file_title = sjis_to_wide(ofn->lpstrFileTitle);
    std::wstring initial_dir = sjis_to_wide(ofn->lpstrInitialDir);
    std::wstring title = sjis_to_wide(ofn->lpstrTitle);
    std::wstring def_ext = sjis_to_wide(ofn->lpstrDefExt);
    std::vector<wchar_t> file_buffer(std::max<DWORD>(ofn->nMaxFile, MAX_PATH), L'\0');
    std::vector<wchar_t> title_buffer(std::max<DWORD>(ofn->nMaxFileTitle, MAX_PATH), L'\0');
    if (!file.empty()) {
        wcsncpy_s(file_buffer.data(), file_buffer.size(), file.c_str(), _TRUNCATE);
    }
    if (!file_title.empty()) {
        wcsncpy_s(title_buffer.data(), title_buffer.size(), file_title.c_str(), _TRUNCATE);
    }

    wide.lStructSize = sizeof(wide);
    wide.hwndOwner = ofn->hwndOwner;
    wide.hInstance = ofn->hInstance;
    wide.lpstrFilter = filter.empty() ? nullptr : filter.c_str();
    wide.lpstrCustomFilter = custom_filter.empty() ? nullptr : custom_filter.data();
    wide.nMaxCustFilter = ofn->nMaxCustFilter;
    wide.nFilterIndex = ofn->nFilterIndex;
    wide.lpstrFile = file_buffer.data();
    wide.nMaxFile = static_cast<DWORD>(file_buffer.size());
    wide.lpstrFileTitle = title_buffer.data();
    wide.nMaxFileTitle = static_cast<DWORD>(title_buffer.size());
    wide.lpstrInitialDir = ofn->lpstrInitialDir ? initial_dir.c_str() : nullptr;
    wide.lpstrTitle = ofn->lpstrTitle ? title.c_str() : nullptr;
    wide.Flags = ofn->Flags;
    wide.lpstrDefExt = ofn->lpstrDefExt ? def_ext.c_str() : nullptr;
    wide.lCustData = ofn->lCustData;
    wide.lpfnHook = ofn->lpfnHook;
    wide.lpTemplateName = nullptr;
    wide.FlagsEx = ofn->FlagsEx;

    const BOOL result = GetOpenFileNameW(&wide);
    if (result) {
        write_sjis(ofn->lpstrFile, ofn->nMaxFile, file_buffer.data());
        write_sjis(ofn->lpstrFileTitle, ofn->nMaxFileTitle, title_buffer.data());
        ofn->nFileOffset = wide.nFileOffset;
        ofn->nFileExtension = wide.nFileExtension;
        ofn->nFilterIndex = wide.nFilterIndex;
    }
    return result;
}

DWORD WINAPI HookGetFileVersionInfoSizeA(LPCSTR file, LPDWORD handle) {
    const std::wstring wfile = sjis_to_wide(file);
    return GetFileVersionInfoSizeW(wfile.c_str(), handle);
}

BOOL WINAPI HookGetFileVersionInfoA(LPCSTR file, DWORD handle, DWORD len, LPVOID data) {
    const std::wstring wfile = sjis_to_wide(file);
    return GetFileVersionInfoW(wfile.c_str(), handle, len, data);
}

BOOL WINAPI HookVerQueryValueA(LPCVOID block, LPCSTR sub_block, LPVOID* buffer, PUINT len) {
    const std::wstring wsub = sjis_to_wide(sub_block);
    LPVOID wide_buffer = nullptr;
    UINT wide_len = 0;
    const BOOL result = VerQueryValueW(block, sub_block ? wsub.c_str() : nullptr, &wide_buffer, &wide_len);
    if (!result) {
        return FALSE;
    }
    if (sub_block && strstr(sub_block, "StringFileInfo") && wide_buffer) {
        g_ver_query_a = wide_to_sjis(static_cast<const wchar_t*>(wide_buffer), static_cast<int>(wide_len));
        *buffer = g_ver_query_a.data();
        if (len) {
            *len = static_cast<UINT>(g_ver_query_a.size());
        }
        return TRUE;
    }
    *buffer = wide_buffer;
    if (len) {
        *len = wide_len;
    }
    return TRUE;
}

HRESULT STDAPICALLTYPE HookAVIFileOpenA(PAVIFILE* file, LPCSTR name, UINT mode, LPCLSID handler) {
    const std::wstring wname = sjis_to_wide(name);
    return AVIFileOpenW(file, wname.c_str(), mode, handler);
}

HRESULT STDAPICALLTYPE HookAVIStreamInfoA(PAVISTREAM stream, AVISTREAMINFOA* info, LONG size) {
    AVISTREAMINFOW wide{};
    const HRESULT result = AVIStreamInfoW(stream, &wide, sizeof(wide));
    if (FAILED(result) || !info) {
        return result;
    }
    memset(info, 0, size);
    info->fccType = wide.fccType;
    info->fccHandler = wide.fccHandler;
    info->dwFlags = wide.dwFlags;
    info->dwCaps = wide.dwCaps;
    info->wPriority = wide.wPriority;
    info->wLanguage = wide.wLanguage;
    info->dwScale = wide.dwScale;
    info->dwRate = wide.dwRate;
    info->dwStart = wide.dwStart;
    info->dwLength = wide.dwLength;
    info->dwInitialFrames = wide.dwInitialFrames;
    info->dwSuggestedBufferSize = wide.dwSuggestedBufferSize;
    info->dwQuality = wide.dwQuality;
    info->dwSampleSize = wide.dwSampleSize;
    info->rcFrame = wide.rcFrame;
    info->dwEditCount = wide.dwEditCount;
    info->dwFormatChangeCount = wide.dwFormatChangeCount;
    write_sjis(info->szName, 64, wide.szName);
    return result;
}

MMRESULT WINAPI HookMixerGetDevCapsA(UINT_PTR id, LPMIXERCAPSA caps, UINT size) {
    MIXERCAPSW wide{};
    const MMRESULT result = mixerGetDevCapsW(id, &wide, sizeof(wide));
    if (result == MMSYSERR_NOERROR && caps) {
        caps->wMid = wide.wMid;
        caps->wPid = wide.wPid;
        caps->vDriverVersion = wide.vDriverVersion;
        write_sjis(caps->szPname, MAXPNAMELEN, wide.szPname);
        caps->fdwSupport = wide.fdwSupport;
        caps->cDestinations = wide.cDestinations;
    }
    return result;
}

MMRESULT WINAPI HookMixerGetLineInfoA(HMIXEROBJ mixer, LPMIXERLINEA line, DWORD flags) {
    return RealMixerGetLineInfoA(mixer, line, flags);
}

MMRESULT WINAPI HookMixerGetLineControlsA(HMIXEROBJ mixer, LPMIXERLINECONTROLSA controls, DWORD flags) {
    return RealMixerGetLineControlsA(mixer, controls, flags);
}

MMRESULT WINAPI HookMixerGetControlDetailsA(HMIXEROBJ mixer, LPMIXERCONTROLDETAILS details, DWORD flags) {
    return RealMixerGetControlDetailsA(mixer, details, flags);
}

}  // namespace

bool attach_hooks() {
    DetourRestoreAfterWith();
    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());

    if (script_hook_enabled()) {
        if (HMODULE exe = GetModuleHandleW(nullptr)) {
            RealResourceLoadWholeFileOrPack = reinterpret_cast<ResourceLoadWholeFileOrPackFn>(
                reinterpret_cast<uintptr_t>(exe) + kResourceLoadWholeFileOrPackRva);
            RealFileReadWholeFileAlloc = reinterpret_cast<FileReadWholeFileAllocFn>(
                reinterpret_cast<uintptr_t>(exe) + kFileReadWholeFileAllocRva);
            GamePathGetNarrowString = reinterpret_cast<PathGetNarrowStringFn>(
                reinterpret_cast<uintptr_t>(exe) + kPathGetNarrowStringRva);
            DetourAttach(
                reinterpret_cast<PVOID*>(&RealResourceLoadWholeFileOrPack),
                reinterpret_cast<PVOID>(HookResourceLoadWholeFileOrPack));
            attach(&RealFileReadWholeFileAlloc, HookFileReadWholeFileAlloc);
        }
    }

    attach(&RealCreateFileA, HookCreateFileA);
    attach(&RealDeleteFileA, HookDeleteFileA);
    attach(&RealGetFileAttributesA, HookGetFileAttributesA);
    attach(&RealCreateDirectoryA, HookCreateDirectoryA);
    attach(&RealFindFirstFileA, HookFindFirstFileA);
    attach(&RealFindNextFileA, HookFindNextFileA);
    attach(&RealGetCurrentDirectoryA, HookGetCurrentDirectoryA);
    attach(&RealGetTempPathA, HookGetTempPathA);
    attach(&RealGetWindowsDirectoryA, HookGetWindowsDirectoryA);
    attach(&RealGetSystemDirectoryA, HookGetSystemDirectoryA);
    attach(&RealGetModuleFileNameA, HookGetModuleFileNameA);
    attach(&RealGetModuleFileNameW, HookGetModuleFileNameW);
    attach(&RealGetDriveTypeA, HookGetDriveTypeA);
    attach(&RealGetDiskFreeSpaceA, HookGetDiskFreeSpaceA);
    attach(&RealFindResourceA, HookFindResourceA);
    attach(&RealGetCommandLineA, HookGetCommandLineA);
    attach(&RealGetStartupInfoA, HookGetStartupInfoA);
    attach(&RealFreeEnvironmentStringsA, HookFreeEnvironmentStringsA);
    attach(&RealSetEnvironmentVariableA, HookSetEnvironmentVariableA);
    attach(&RealGetComputerNameA, HookGetComputerNameA);
    attach(&RealGetACP, HookGetACP);
    attach(&RealMultiByteToWideChar, HookMultiByteToWideChar);
    attach(&RealWideCharToMultiByte, HookWideCharToMultiByte);
    attach(&RealGetLocaleInfoA, HookGetLocaleInfoA);
    attach(&RealGetStringTypeA, HookGetStringTypeA);
    attach(&RealCompareStringA, HookCompareStringA);
    attach(&RealLCMapStringA, HookLCMapStringA);
    attach(&RealGetVersionExA, HookGetVersionExA);
    attach(&RealCreateProcessA, HookCreateProcessA);
    attach(&RealCreateMutexA, HookCreateMutexA);
    attach(&RealCreateEventA, HookCreateEventA);
    attach(&RealLoadLibraryA, HookLoadLibraryA);
    attach(&RealGetModuleHandleA, HookGetModuleHandleA);
    attach(&RealFormatMessageA, HookFormatMessageA);

    attach(&RealMessageBoxA, HookMessageBoxA);
    attach(&RealMessageBoxIndirectA, HookMessageBoxIndirectA);
    attach(&RealRegisterClassExA, HookRegisterClassExA);
    attach(&RealCreateWindowExA, HookCreateWindowExA);
    attach(&RealSetWindowTextA, HookSetWindowTextA);
    attach(&RealGetWindowTextA, HookGetWindowTextA);
    attach(&RealGetWindowTextLengthA, HookGetWindowTextLengthA);
    attach(&RealGetClassNameA, HookGetClassNameA);
    attach(&RealGetClassInfoExA, HookGetClassInfoExA);
    attach(&RealLoadIconA, HookLoadIconA);
    attach(&RealLoadCursorA, HookLoadCursorA);
    attach(&RealSendMessageA, HookSendMessageA);
    attach(&RealPostMessageA, HookPostMessageA);
    attach(&RealDefWindowProcA, HookDefWindowProcA);
    attach(&RealDispatchMessageA, HookDispatchMessageA);
    attach(&RealPeekMessageA, HookPeekMessageA);
    attach(&RealDialogBoxParamA, HookDialogBoxParamA);
    attach(&RealCreateDialogParamA, HookCreateDialogParamA);

    attach(&RealCreateFontA, HookCreateFontA);
    attach(&RealTextOutA, HookTextOutA);
    attach(&RealGetTextExtentPoint32A, HookGetTextExtentPoint32A);
    attach(&RealGetTextMetricsA, HookGetTextMetricsA);
    attach(&RealEnumFontFamiliesExA, HookEnumFontFamiliesExA);

    attach(&RealImmSetCompositionFontA, HookImmSetCompositionFontA);
    attach(&RealImmGetCompositionStringA, HookImmGetCompositionStringA);

    attach(&RealShellExecuteA, HookShellExecuteA);
    attach(&RealRegCreateKeyExA, HookRegCreateKeyExA);
    attach(&RealRegQueryValueExA, HookRegQueryValueExA);
    attach(&RealGetOpenFileNameA, HookGetOpenFileNameA);
    attach(&RealGetFileVersionInfoSizeA, HookGetFileVersionInfoSizeA);
    attach(&RealGetFileVersionInfoA, HookGetFileVersionInfoA);
    attach(&RealVerQueryValueA, HookVerQueryValueA);
    attach(&RealAVIFileOpenA, HookAVIFileOpenA);
    attach(&RealAVIStreamInfoA, HookAVIStreamInfoA);
    attach(&RealMixerGetDevCapsA, HookMixerGetDevCapsA);
    attach(&RealMixerGetLineInfoA, HookMixerGetLineInfoA);
    attach(&RealMixerGetLineControlsA, HookMixerGetLineControlsA);
    attach(&RealMixerGetControlDetailsA, HookMixerGetControlDetailsA);

    return DetourTransactionCommit() == NO_ERROR;
}

bool detach_hooks() {
    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());

    if (RealFileReadWholeFileAlloc) {
        detach(&RealFileReadWholeFileAlloc, HookFileReadWholeFileAlloc);
    }
    if (RealResourceLoadWholeFileOrPack) {
        DetourDetach(
            reinterpret_cast<PVOID*>(&RealResourceLoadWholeFileOrPack),
            reinterpret_cast<PVOID>(HookResourceLoadWholeFileOrPack));
    }

    detach(&RealCreateFileA, HookCreateFileA);
    detach(&RealDeleteFileA, HookDeleteFileA);
    detach(&RealGetFileAttributesA, HookGetFileAttributesA);
    detach(&RealCreateDirectoryA, HookCreateDirectoryA);
    detach(&RealFindFirstFileA, HookFindFirstFileA);
    detach(&RealFindNextFileA, HookFindNextFileA);
    detach(&RealGetCurrentDirectoryA, HookGetCurrentDirectoryA);
    detach(&RealGetTempPathA, HookGetTempPathA);
    detach(&RealGetWindowsDirectoryA, HookGetWindowsDirectoryA);
    detach(&RealGetSystemDirectoryA, HookGetSystemDirectoryA);
    detach(&RealGetModuleFileNameA, HookGetModuleFileNameA);
    detach(&RealGetModuleFileNameW, HookGetModuleFileNameW);
    detach(&RealGetDriveTypeA, HookGetDriveTypeA);
    detach(&RealGetDiskFreeSpaceA, HookGetDiskFreeSpaceA);
    detach(&RealFindResourceA, HookFindResourceA);
    detach(&RealGetCommandLineA, HookGetCommandLineA);
    detach(&RealGetStartupInfoA, HookGetStartupInfoA);
    detach(&RealFreeEnvironmentStringsA, HookFreeEnvironmentStringsA);
    detach(&RealSetEnvironmentVariableA, HookSetEnvironmentVariableA);
    detach(&RealGetComputerNameA, HookGetComputerNameA);
    detach(&RealGetACP, HookGetACP);
    detach(&RealMultiByteToWideChar, HookMultiByteToWideChar);
    detach(&RealWideCharToMultiByte, HookWideCharToMultiByte);
    detach(&RealGetLocaleInfoA, HookGetLocaleInfoA);
    detach(&RealGetStringTypeA, HookGetStringTypeA);
    detach(&RealCompareStringA, HookCompareStringA);
    detach(&RealLCMapStringA, HookLCMapStringA);
    detach(&RealGetVersionExA, HookGetVersionExA);
    detach(&RealCreateProcessA, HookCreateProcessA);
    detach(&RealCreateMutexA, HookCreateMutexA);
    detach(&RealCreateEventA, HookCreateEventA);
    detach(&RealLoadLibraryA, HookLoadLibraryA);
    detach(&RealGetModuleHandleA, HookGetModuleHandleA);
    detach(&RealFormatMessageA, HookFormatMessageA);

    detach(&RealMessageBoxA, HookMessageBoxA);
    detach(&RealMessageBoxIndirectA, HookMessageBoxIndirectA);
    detach(&RealRegisterClassExA, HookRegisterClassExA);
    detach(&RealCreateWindowExA, HookCreateWindowExA);
    detach(&RealSetWindowTextA, HookSetWindowTextA);
    detach(&RealGetWindowTextA, HookGetWindowTextA);
    detach(&RealGetWindowTextLengthA, HookGetWindowTextLengthA);
    detach(&RealGetClassNameA, HookGetClassNameA);
    detach(&RealGetClassInfoExA, HookGetClassInfoExA);
    detach(&RealLoadIconA, HookLoadIconA);
    detach(&RealLoadCursorA, HookLoadCursorA);
    detach(&RealSendMessageA, HookSendMessageA);
    detach(&RealPostMessageA, HookPostMessageA);
    detach(&RealDefWindowProcA, HookDefWindowProcA);
    detach(&RealDispatchMessageA, HookDispatchMessageA);
    detach(&RealPeekMessageA, HookPeekMessageA);
    detach(&RealDialogBoxParamA, HookDialogBoxParamA);
    detach(&RealCreateDialogParamA, HookCreateDialogParamA);

    detach(&RealCreateFontA, HookCreateFontA);
    detach(&RealTextOutA, HookTextOutA);
    detach(&RealGetTextExtentPoint32A, HookGetTextExtentPoint32A);
    detach(&RealGetTextMetricsA, HookGetTextMetricsA);
    detach(&RealEnumFontFamiliesExA, HookEnumFontFamiliesExA);

    detach(&RealImmSetCompositionFontA, HookImmSetCompositionFontA);
    detach(&RealImmGetCompositionStringA, HookImmGetCompositionStringA);

    detach(&RealShellExecuteA, HookShellExecuteA);
    detach(&RealRegCreateKeyExA, HookRegCreateKeyExA);
    detach(&RealRegQueryValueExA, HookRegQueryValueExA);
    detach(&RealGetOpenFileNameA, HookGetOpenFileNameA);
    detach(&RealGetFileVersionInfoSizeA, HookGetFileVersionInfoSizeA);
    detach(&RealGetFileVersionInfoA, HookGetFileVersionInfoA);
    detach(&RealVerQueryValueA, HookVerQueryValueA);
    detach(&RealAVIFileOpenA, HookAVIFileOpenA);
    detach(&RealAVIStreamInfoA, HookAVIStreamInfoA);
    detach(&RealMixerGetDevCapsA, HookMixerGetDevCapsA);
    detach(&RealMixerGetLineInfoA, HookMixerGetLineInfoA);
    detach(&RealMixerGetLineControlsA, HookMixerGetLineControlsA);
    detach(&RealMixerGetControlDetailsA, HookMixerGetControlDetailsA);

    return DetourTransactionCommit() == NO_ERROR;
}

}  // namespace shiro
