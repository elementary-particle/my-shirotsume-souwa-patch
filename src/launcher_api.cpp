#include "launcher_api.h"

#include "encoding.h"

#include <windows.h>
#include <detours.h>

#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr wchar_t kGameExeName[] = L"\x767D\x8A70\x8349\x8A71.exe";
constexpr wchar_t kPatchDllName[] = L"shiro_patch.dll";

std::filesystem::path module_dir(HMODULE module) {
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

HMODULE current_module() {
    HMODULE module = nullptr;
    GetModuleHandleExW(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&current_module),
        &module);
    return module;
}

std::filesystem::path find_default_game_path(const std::filesystem::path& patch_dir) {
    const std::vector<std::filesystem::path> roots = {
        std::filesystem::current_path(),
        patch_dir,
        patch_dir.parent_path(),
        patch_dir.parent_path().parent_path(),
        patch_dir.parent_path().parent_path().parent_path(),
    };

    for (const auto& root : roots) {
        if (root.empty()) {
            continue;
        }
        const auto candidate = root / kGameExeName;
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }

    return std::filesystem::current_path() / kGameExeName;
}

std::wstring quote_arg(std::wstring_view arg) {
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

std::wstring make_command_line(const std::filesystem::path& game_path, int argc, wchar_t** argv, int first_game_arg) {
    std::wstring command_line = quote_arg(game_path.native());
    for (int i = first_game_arg; i < argc; ++i) {
        command_line.push_back(L' ');
        command_line += quote_arg(argv[i]);
    }
    return command_line;
}

std::filesystem::path cp932_safe_path_for_game(const std::filesystem::path& path) {
    const std::string safe_sjis = shiro::path_to_sjis(path.c_str());
    if (safe_sjis.empty()) {
        return path;
    }
    return std::filesystem::path(shiro::sjis_to_wide(safe_sjis.c_str()));
}

bool wide_to_acp_strict(const std::wstring& wide, std::string* narrow) {
    BOOL used_default = FALSE;
    const int length = WideCharToMultiByte(
        CP_ACP,
        WC_NO_BEST_FIT_CHARS,
        wide.c_str(),
        -1,
        nullptr,
        0,
        nullptr,
        &used_default);
    if (length <= 0) {
        return false;
    }
    std::string result(static_cast<size_t>(length), '\0');
    used_default = FALSE;
    WideCharToMultiByte(
        CP_ACP,
        WC_NO_BEST_FIT_CHARS,
        wide.c_str(),
        -1,
        result.data(),
        length,
        nullptr,
        &used_default);
    if (used_default) {
        return false;
    }
    if (!result.empty() && result.back() == '\0') {
        result.pop_back();
    }
    *narrow = std::move(result);
    return true;
}

std::wstring short_path(const std::filesystem::path& path) {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetShortPathNameW(path.c_str(), buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return {};
        }
        if (length < buffer.size()) {
            buffer.resize(length);
            return buffer;
        }
        buffer.resize(length + 1);
    }
}

std::filesystem::path windows_temp_staging_dir() {
    wchar_t windows_dir[MAX_PATH]{};
    if (!GetWindowsDirectoryW(windows_dir, MAX_PATH)) {
        return {};
    }
    return std::filesystem::path(windows_dir) / L"Temp" / L"shiro_patch_detours";
}

bool copy_patch_to_stage(const std::filesystem::path& patch_path, const std::filesystem::path& dir, std::filesystem::path* staged_path) {
    if (dir.empty()) {
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        return false;
    }
    const auto candidate = dir / kPatchDllName;
    if (!CopyFileW(patch_path.c_str(), candidate.c_str(), FALSE)) {
        return false;
    }
    const auto source_data_dir = patch_path.parent_path() / L"patch";
    const auto staged_data_dir = dir / L"patch";
    if (std::filesystem::is_directory(source_data_dir, ec)) {
        std::filesystem::create_directories(staged_data_dir, ec);
        if (!ec) {
            std::filesystem::copy(
                source_data_dir,
                staged_data_dir,
                std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing,
                ec);
        }
    }
    *staged_path = candidate;
    return true;
}

bool detours_ansi_dll_path(const std::filesystem::path& patch_path, std::string* detours_path, std::filesystem::path* staged_path) {
    if (wide_to_acp_strict(patch_path.native(), detours_path)) {
        return true;
    }

    const std::wstring short_original = short_path(patch_path);
    if (!short_original.empty() && wide_to_acp_strict(short_original, detours_path)) {
        return true;
    }

    wchar_t temp_path_buffer[MAX_PATH]{};
    const DWORD temp_length = GetTempPathW(MAX_PATH, temp_path_buffer);
    const std::vector<std::filesystem::path> staging_dirs = {
        temp_length ? std::filesystem::path(temp_path_buffer) / L"shiro_patch_detours" : std::filesystem::path{},
        windows_temp_staging_dir(),
    };

    for (const auto& dir : staging_dirs) {
        std::filesystem::path candidate;
        if (!copy_patch_to_stage(patch_path, dir, &candidate)) {
            continue;
        }

        if (wide_to_acp_strict(candidate.native(), detours_path)) {
            *staged_path = candidate;
            return true;
        }

        const std::wstring short_candidate = short_path(candidate);
        if (!short_candidate.empty() && wide_to_acp_strict(short_candidate, detours_path)) {
            *staged_path = candidate;
            return true;
        }
    }

    return false;
}

void print_last_error(const wchar_t* action) {
    const DWORD error = GetLastError();
    LPWSTR message = nullptr;
    FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        error,
        0,
        reinterpret_cast<LPWSTR>(&message),
        0,
        nullptr);
    std::wcerr << action << L" failed with error " << error;
    if (message) {
        std::wcerr << L": " << message;
        LocalFree(message);
    } else {
        std::wcerr << L'\n';
    }
}

}  // namespace

int WINAPI ShiroLaunchWithPatch(int argc, wchar_t** argv) {
    const auto patch_dir = module_dir(current_module());
    const auto patch_path = patch_dir / kPatchDllName;

    int first_game_arg = 1;
    std::filesystem::path game_path;
    if (argc > 1) {
        std::error_code ec;
        const std::filesystem::path requested_game = argv[1];
        const bool looks_like_path = requested_game.has_parent_path() || _wcsicmp(requested_game.extension().c_str(), L".exe") == 0;
        if (looks_like_path || std::filesystem::exists(requested_game, ec)) {
            game_path = std::filesystem::absolute(argv[1], ec);
            first_game_arg = 2;
        }
    }
    if (game_path.empty()) {
        game_path = find_default_game_path(patch_dir);
    }

    std::error_code ec;
    if (!std::filesystem::exists(patch_path, ec)) {
        std::wcerr << L"Patch DLL not found: " << patch_path.native() << L'\n';
        return 2;
    }
    if (!std::filesystem::exists(game_path, ec)) {
        std::wcerr << L"Game executable not found: " << game_path.native() << L'\n';
        std::wcerr << L"Usage: shiro_launcher.exe [path-to-game.exe] [game arguments...]\n";
        return 2;
    }

    const std::filesystem::path launch_game_path = cp932_safe_path_for_game(game_path);
    const std::filesystem::path launch_game_dir = cp932_safe_path_for_game(game_path.parent_path());
    std::wstring command_line = make_command_line(launch_game_path, argc, argv, first_game_arg);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    std::string detours_dll_path;
    std::filesystem::path staged_patch_path;
    if (!detours_ansi_dll_path(patch_path, &detours_dll_path, &staged_patch_path)) {
        std::wcerr << L"Could not prepare an ANSI-safe DLL path for Detours: " << patch_path.native() << L'\n';
        return 1;
    }

    SetEnvironmentVariableW(L"SHIRO_ENABLE_INTERNAL_SCRIPT_HOOK", L"1");

    const BOOL ok = DetourCreateProcessWithDllExW(
        launch_game_path.c_str(),
        command_line.data(),
        nullptr,
        nullptr,
        FALSE,
        0,
        nullptr,
        launch_game_dir.c_str(),
        &startup,
        &process,
        detours_dll_path.c_str(),
        nullptr);

    if (!ok) {
        print_last_error(L"DetourCreateProcessWithDllExW");
        return 1;
    }

    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return 0;
}
