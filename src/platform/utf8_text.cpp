// NOT ORIGINAL - text across to the OS as UTF-8 (ours). See utf8_text.h.

#include "platform/utf8_text.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <share.h>

#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>

#include "base/core/str.h"

namespace platform {

std::wstring wide(std::string_view text)
{
    if (text.empty()) {
        return {};
    }
    // (well-formed UTF-8, else the system's code page: a name an older build made, an old file's)
    const UINT page = text::is_utf8(text) ? CP_UTF8 : CP_ACP;
    const int length = MultiByteToWideChar(page, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(page, 0, text.data(), static_cast<int>(text.size()), out.data(), length);
    return out;
}

std::string utf8(std::wstring_view text)
{
    if (text.empty()) {
        return {};
    }
    const int length =
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (length <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length, nullptr, nullptr);
    return out;
}

std::string module_file(void* module)
{
    constexpr std::size_t kFirst = 260;
    std::wstring path(kFirst, L'\0');
    for (;;) {
        const DWORD length =
            GetModuleFileNameW(static_cast<HMODULE>(module), path.data(), static_cast<DWORD>(path.size()));
        if (length == 0) {
            return {};
        }
        if (length < path.size()) {
            path.resize(length);
            return utf8(path);
        }
        path.resize(path.size() * 2); // (cut off: a bigger buffer)
    }
}

std::string ini_text(const char* path, const char* section, const char* key, const char* fallback, std::size_t most)
{
    const std::wstring wide_path = wide(path);
    const std::wstring wide_section = wide(section);
    const std::wstring wide_key = wide(key);
    const std::wstring wide_fallback = wide(fallback != nullptr ? fallback : "");
    std::wstring buffer(most + 1, L'\0');
    const DWORD length = GetPrivateProfileStringW(wide_section.c_str(), key != nullptr ? wide_key.c_str() : nullptr,
                                                  wide_fallback.c_str(), buffer.data(),
                                                  static_cast<DWORD>(buffer.size()), wide_path.c_str());
    buffer.resize(length);
    return utf8(buffer);
}

int ini_int(const char* path, const char* section, const char* key, int fallback)
{
    return static_cast<int>(
        GetPrivateProfileIntW(wide(section).c_str(), wide(key).c_str(), fallback, wide(path).c_str()));
}

bool ini_write(const char* path, const char* section, const char* key, const char* value)
{
    const std::wstring wide_value = wide(value != nullptr ? value : "");
    return WritePrivateProfileStringW(wide(section).c_str(), wide(key).c_str(),
                                      value != nullptr ? wide_value.c_str() : nullptr, wide(path).c_str()) != 0;
}

std::FILE* open_file(const char* path, const char* mode, int share)
{
    const std::wstring wide_mode = wide(mode);
    if (share != 0) {
        return _wfsopen(wide(path).c_str(), wide_mode.c_str(), share);
    }
    std::FILE* file = nullptr;
    if (_wfopen_s(&file, wide(path).c_str(), wide_mode.c_str()) != 0) {
        return nullptr;
    }
    return file;
}

std::string environment(const char* name)
{
    const std::wstring wide_name = wide(name);
    const DWORD size = GetEnvironmentVariableW(wide_name.c_str(), nullptr, 0);
    if (size == 0) {
        return {};
    }
    std::wstring value(size, L'\0');
    const DWORD length = GetEnvironmentVariableW(wide_name.c_str(), value.data(), size);
    value.resize(length);
    return utf8(value);
}

} // namespace platform
