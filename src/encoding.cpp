#include "encoding.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace shiro {
namespace {

using CharMap = std::unordered_map<unsigned int, wchar_t>;

HMODULE current_module() {
    HMODULE module = nullptr;
    GetModuleHandleExW(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&current_module),
        &module);
    return module;
}

std::wstring module_dir() {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(current_module(), buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return {};
        }
        if (length < buffer.size() - 1) {
            buffer.resize(length);
            const size_t slash = buffer.find_last_of(L"\\/");
            return slash == std::wstring::npos ? std::wstring{} : buffer.substr(0, slash);
        }
        buffer.resize(buffer.size() * 2);
    }
}

std::string read_file_utf8(const std::wstring& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return {};
    }
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

bool read_json_string(const std::string& json, size_t* cursor, std::string* out) {
    if (*cursor >= json.size() || json[*cursor] != '"') {
        return false;
    }
    ++*cursor;
    std::string result;
    while (*cursor < json.size()) {
        const char ch = json[(*cursor)++];
        if (ch == '"') {
            *out = std::move(result);
            return true;
        }
        if (ch == '\\' && *cursor < json.size()) {
            const char escaped = json[(*cursor)++];
            if (escaped == '"' || escaped == '\\' || escaped == '/') {
                result.push_back(escaped);
            } else if (escaped == 'n') {
                result.push_back('\n');
            } else if (escaped == 'r') {
                result.push_back('\r');
            } else if (escaped == 't') {
                result.push_back('\t');
            }
            continue;
        }
        result.push_back(ch);
    }
    return false;
}

std::wstring utf8_to_wide(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
    return result;
}

unsigned int parse_hex(const std::string& text) {
    unsigned int value = 0;
    for (const char ch : text) {
        value <<= 4;
        if (ch >= '0' && ch <= '9') {
            value += ch - '0';
        } else if (ch >= 'a' && ch <= 'f') {
            value += ch - 'a' + 10;
        } else if (ch >= 'A' && ch <= 'F') {
            value += ch - 'A' + 10;
        }
    }
    return value;
}

CharMap load_custom_charmap() {
    std::string json = read_file_utf8(module_dir() + L"\\patch\\shiro_patch_charmap.json");

    CharMap map;
    size_t cursor = 0;
    while (cursor < json.size()) {
        if (json[cursor] != '"') {
            ++cursor;
            continue;
        }
        std::string utf8_key;
        if (!read_json_string(json, &cursor, &utf8_key)) {
            break;
        }
        while (cursor < json.size() && json[cursor] != '"') {
            ++cursor;
        }
        std::string hex_value;
        if (!read_json_string(json, &cursor, &hex_value)) {
            break;
        }
        const std::wstring wide_key = utf8_to_wide(utf8_key);
        if (wide_key.size() == 1) {
            map.emplace(parse_hex(hex_value), wide_key[0]);
        }
    }
    return map;
}

const CharMap& custom_charmap() {
    static const CharMap map = load_custom_charmap();
    return map;
}

bool is_custom_lead(unsigned char ch) {
    return ch >= 0xF0 && ch <= 0xF9;
}

bool is_custom_trail(unsigned char ch) {
    return (ch >= 0x40 && ch <= 0x7E) || (ch >= 0x80 && ch <= 0xFC);
}

}  // namespace

std::wstring sjis_to_wide(const char* text, int length) {
    if (!text) {
        return {};
    }

    const int wide_len = MultiByteToWideChar(kGameCodePage, 0, text, length, nullptr, 0);
    if (wide_len <= 0) {
        return {};
    }
    std::wstring wide(static_cast<size_t>(wide_len), L'\0');
    MultiByteToWideChar(kGameCodePage, 0, text, length, wide.data(), wide_len);
    if (length == -1 && !wide.empty() && wide.back() == L'\0') {
        wide.pop_back();
    }
    return wide;
}

std::wstring sjis_to_wide_display(const char* text, int length) {
    if (!text) {
        return {};
    }

    const int byte_len = length == -1 ? static_cast<int>(strlen(text)) : length;
    const CharMap& map = custom_charmap();
    if (!map.empty()) {
        std::wstring result;
        std::string chunk;
        auto flush_chunk = [&]() {
            if (chunk.empty()) {
                return;
            }
            const int wide_len = MultiByteToWideChar(kGameCodePage, 0, chunk.data(), static_cast<int>(chunk.size()), nullptr, 0);
            if (wide_len > 0) {
                const size_t old_size = result.size();
                result.resize(old_size + static_cast<size_t>(wide_len));
                MultiByteToWideChar(kGameCodePage, 0, chunk.data(), static_cast<int>(chunk.size()), result.data() + old_size, wide_len);
            }
            chunk.clear();
        };

        for (int i = 0; i < byte_len; ++i) {
            const unsigned char lead = static_cast<unsigned char>(text[i]);
            if (i + 1 < byte_len && is_custom_lead(lead)) {
                const unsigned char trail = static_cast<unsigned char>(text[i + 1]);
                if (is_custom_trail(trail)) {
                    const unsigned int code = (static_cast<unsigned int>(lead) << 8) | trail;
                    const auto found = map.find(code);
                    if (found != map.end()) {
                        flush_chunk();
                        result.push_back(found->second);
                        ++i;
                        continue;
                    }
                }
            }
            chunk.push_back(text[i]);
        }
        flush_chunk();
        return result;
    }

    return sjis_to_wide(text, length);
}

std::string wide_to_sjis(const wchar_t* text, int length) {
    if (!text) {
        return {};
    }
    const int sjis_len = WideCharToMultiByte(kGameCodePage, 0, text, length, nullptr, 0, nullptr, nullptr);
    if (sjis_len <= 0) {
        return {};
    }
    std::string sjis(static_cast<size_t>(sjis_len), '\0');
    WideCharToMultiByte(kGameCodePage, 0, text, length, sjis.data(), sjis_len, nullptr, nullptr);
    if (length == -1 && !sjis.empty() && sjis.back() == '\0') {
        sjis.pop_back();
    }
    return sjis;
}

bool wide_to_sjis_strict(const wchar_t* text, std::string* out, int length) {
    if (!text || !out) {
        return false;
    }

    BOOL used_default = FALSE;
    const int sjis_len = WideCharToMultiByte(
        kGameCodePage,
        WC_NO_BEST_FIT_CHARS,
        text,
        length,
        nullptr,
        0,
        nullptr,
        &used_default);
    if (sjis_len <= 0 || used_default) {
        return false;
    }

    std::string sjis(static_cast<size_t>(sjis_len), '\0');
    used_default = FALSE;
    WideCharToMultiByte(
        kGameCodePage,
        WC_NO_BEST_FIT_CHARS,
        text,
        length,
        sjis.data(),
        sjis_len,
        nullptr,
        &used_default);
    if (used_default) {
        return false;
    }
    if (length == -1 && !sjis.empty() && sjis.back() == '\0') {
        sjis.pop_back();
    }
    *out = std::move(sjis);
    return true;
}

std::string path_to_sjis(const wchar_t* path) {
    if (!path) {
        return {};
    }

    std::string sjis;
    if (wide_to_sjis_strict(path, &sjis)) {
        return sjis;
    }

    DWORD short_len = GetShortPathNameW(path, nullptr, 0);
    if (short_len != 0) {
        std::wstring short_path(static_cast<size_t>(short_len), L'\0');
        short_len = GetShortPathNameW(path, short_path.data(), short_len);
        if (short_len != 0) {
            short_path.resize(short_len);
            if (wide_to_sjis_strict(short_path.c_str(), &sjis)) {
                return sjis;
            }
        }
    }

    return wide_to_sjis(path);
}

std::wstring map_japanese_font_face(std::wstring_view face) {
    if (face.empty()) {
        return {};
    }

    const std::wstring source(face);
    struct FontMap {
        std::wstring_view from;
        std::wstring_view to;
    };
    static constexpr FontMap kFontMap[] = {
        {L"\uFF2D\uFF33 \u30B4\u30B7\u30C3\u30AF", L"Microsoft YaHei"},
        {L"MS \u30B4\u30B7\u30C3\u30AF", L"Microsoft YaHei"},
        {L"\uFF2D\uFF33 \uFF30\u30B4\u30B7\u30C3\u30AF", L"Microsoft YaHei"},
        {L"MS PGothic", L"Microsoft YaHei"},
        {L"MS UI Gothic", L"Microsoft YaHei UI"},
        {L"\uFF2D\uFF33 \u660E\u671D", L"SimSun"},
        {L"MS \u660E\u671D", L"SimSun"},
        {L"\uFF2D\uFF33 \uFF30\u660E\u671D", L"SimSun"},
        {L"MS PMincho", L"SimSun"},
        {L"MS Mincho", L"SimSun"},
        {L"Yu Gothic", L"Microsoft YaHei"},
        {L"Yu Gothic UI", L"Microsoft YaHei UI"},
        {L"Yu Mincho", L"SimSun"},
        {L"\u30E1\u30A4\u30EA\u30AA", L"Microsoft YaHei"},
        {L"Meiryo", L"Microsoft YaHei"},
    };

    for (const auto& mapping : kFontMap) {
        const std::wstring from(mapping.from);
        if (_wcsicmp(source.c_str(), from.c_str()) == 0) {
            return std::wstring(mapping.to);
        }
    }
    return source;
}

bool is_resource_id(const char* value) {
    return IS_INTRESOURCE(value) != FALSE;
}

LPCWSTR widen_resource(const char* value, std::wstring& storage) {
    if (!value || is_resource_id(value)) {
        return reinterpret_cast<LPCWSTR>(value);
    }
    storage = sjis_to_wide(value);
    return storage.c_str();
}

void copy_find_data_w_to_a(const WIN32_FIND_DATAW& src, WIN32_FIND_DATAA* dst) {
    if (!dst) {
        return;
    }
    dst->dwFileAttributes = src.dwFileAttributes;
    dst->ftCreationTime = src.ftCreationTime;
    dst->ftLastAccessTime = src.ftLastAccessTime;
    dst->ftLastWriteTime = src.ftLastWriteTime;
    dst->nFileSizeHigh = src.nFileSizeHigh;
    dst->nFileSizeLow = src.nFileSizeLow;
    dst->dwReserved0 = src.dwReserved0;
    dst->dwReserved1 = src.dwReserved1;
    write_sjis(dst->cFileName, MAX_PATH, src.cFileName);
    write_sjis(dst->cAlternateFileName, 14, src.cAlternateFileName);
}

void copy_logfont_a_to_w(const LOGFONTA& src, LOGFONTW* dst) {
    if (!dst) {
        return;
    }
    dst->lfHeight = src.lfHeight;
    dst->lfWidth = src.lfWidth;
    dst->lfEscapement = src.lfEscapement;
    dst->lfOrientation = src.lfOrientation;
    dst->lfWeight = src.lfWeight;
    dst->lfItalic = src.lfItalic;
    dst->lfUnderline = src.lfUnderline;
    dst->lfStrikeOut = src.lfStrikeOut;
    dst->lfOutPrecision = src.lfOutPrecision;
    dst->lfClipPrecision = src.lfClipPrecision;
    dst->lfQuality = src.lfQuality;
    dst->lfPitchAndFamily = src.lfPitchAndFamily;
    const std::wstring face = sjis_to_wide(src.lfFaceName);
    const std::wstring mapped_face = map_japanese_font_face(face);
    dst->lfCharSet = mapped_face != face ? DEFAULT_CHARSET : src.lfCharSet;
    wcsncpy_s(dst->lfFaceName, mapped_face.c_str(), _TRUNCATE);
}

void copy_logfont_w_to_a(const LOGFONTW& src, LOGFONTA* dst) {
    if (!dst) {
        return;
    }
    dst->lfHeight = src.lfHeight;
    dst->lfWidth = src.lfWidth;
    dst->lfEscapement = src.lfEscapement;
    dst->lfOrientation = src.lfOrientation;
    dst->lfWeight = src.lfWeight;
    dst->lfItalic = src.lfItalic;
    dst->lfUnderline = src.lfUnderline;
    dst->lfStrikeOut = src.lfStrikeOut;
    dst->lfCharSet = src.lfCharSet;
    dst->lfOutPrecision = src.lfOutPrecision;
    dst->lfClipPrecision = src.lfClipPrecision;
    dst->lfQuality = src.lfQuality;
    dst->lfPitchAndFamily = src.lfPitchAndFamily;
    write_sjis(dst->lfFaceName, LF_FACESIZE, src.lfFaceName);
}

}  // namespace shiro
