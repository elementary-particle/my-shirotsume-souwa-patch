#pragma once

#include <string>
#include <string_view>
#include <vector>
#include <windows.h>

namespace shiro {

constexpr UINT kGameCodePage = 932;

std::wstring sjis_to_wide(const char* text, int length = -1);
std::wstring sjis_to_wide_display(const char* text, int length = -1);
std::string wide_to_sjis(const wchar_t* text, int length = -1);
bool wide_to_sjis_strict(const wchar_t* text, std::string* out, int length = -1);
std::string path_to_sjis(const wchar_t* path);
std::wstring map_japanese_font_face(std::wstring_view face);

template <typename WideChar>
bool write_sjis(char* out, DWORD cch_out, const WideChar* value, DWORD* required = nullptr) {
    const std::string sjis = wide_to_sjis(value);
    const DWORD need = static_cast<DWORD>(sjis.size());
    if (required) {
        *required = need;
    }
    if (!out || cch_out == 0) {
        return false;
    }
    const DWORD copy = (need < cch_out) ? need : cch_out - 1;
    memcpy(out, sjis.data(), copy);
    out[copy] = '\0';
    return need < cch_out;
}

template <typename WideChar>
bool write_sjis_path(char* out, DWORD cch_out, const WideChar* value, DWORD* required = nullptr) {
    const std::string sjis = path_to_sjis(value);
    const DWORD need = static_cast<DWORD>(sjis.size());
    if (required) {
        *required = need;
    }
    if (!out || cch_out == 0) {
        return false;
    }
    const DWORD copy = (need < cch_out) ? need : cch_out - 1;
    memcpy(out, sjis.data(), copy);
    out[copy] = '\0';
    return need < cch_out;
}

bool is_resource_id(const char* value);
LPCWSTR widen_resource(const char* value, std::wstring& storage);

void copy_find_data_w_to_a(const WIN32_FIND_DATAW& src, WIN32_FIND_DATAA* dst);
void copy_logfont_a_to_w(const LOGFONTA& src, LOGFONTW* dst);
void copy_logfont_w_to_a(const LOGFONTW& src, LOGFONTA* dst);

}  // namespace shiro
