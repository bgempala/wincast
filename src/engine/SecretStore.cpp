#include "engine/SecretStore.h"
#include "utils/JsonUtil.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <dpapi.h>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace Wincast::Engine::SecretStore {

namespace {

std::mutex g_mutex;
std::wstring g_fileOverride;

std::wstring KeyFile() { return g_fileOverride.empty() ? Util::GetDataDir() + L"\\keys.dat" : g_fileOverride; }

// Extra entropy so another program reading keys.dat as this user still has to know it came from Wincast
const char kEntropy[] = "Wincast AI provider keys v1";

Util::JsonValue Load() {
    std::ifstream in(std::filesystem::path(KeyFile()), std::ios::binary);
    if (!in) return Util::JsonValue(Util::JsonValue::ObjectType{});
    std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::string plain = Unprotect(bytes);
    auto parsed = Util::JsonValue::parse(plain);
    return parsed && parsed->is_object() ? *parsed : Util::JsonValue(Util::JsonValue::ObjectType{});
}

bool Save(const Util::JsonValue& keys) {
    const auto sealed = Protect(keys.serialize(false));
    if (sealed.empty()) return false;
    const std::wstring file = KeyFile(), tmp = file + L".tmp";
    {
        std::ofstream out(std::filesystem::path(tmp), std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(reinterpret_cast<const char*>(sealed.data()), static_cast<std::streamsize>(sealed.size()));
        if (!out.good()) return false;
    }
    return MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

std::wstring EnvValue(const wchar_t* name) {
    if (!name) return {};
    wchar_t buf[1024];
    const DWORD n = GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf)));
    return n > 0 && n < std::size(buf) ? Util::TrimW(std::wstring(buf, n)) : std::wstring();
}

// crypt32.dll is loaded only when a key or the clipboard history is read or saved, not at startup
using ProtectFn = BOOL(WINAPI*)(DATA_BLOB*, LPCWSTR, DATA_BLOB*, PVOID, CRYPTPROTECT_PROMPTSTRUCT*, DWORD, DATA_BLOB*);
using UnprotectFn = BOOL(WINAPI*)(DATA_BLOB*, LPWSTR*, DATA_BLOB*, PVOID, CRYPTPROTECT_PROMPTSTRUCT*, DWORD, DATA_BLOB*);

HMODULE Crypt32() {
    static HMODULE module = LoadLibraryExW(L"crypt32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return module;
}

} // namespace

std::vector<unsigned char> Protect(const std::string& plain) {
    DATA_BLOB in{ static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE*>(const_cast<char*>(plain.data())) };
    DATA_BLOB entropy{ static_cast<DWORD>(sizeof(kEntropy) - 1), reinterpret_cast<BYTE*>(const_cast<char*>(kEntropy)) };
    DATA_BLOB out{};
    auto protect = Crypt32() ? reinterpret_cast<ProtectFn>(GetProcAddress(Crypt32(), "CryptProtectData")) : nullptr;
    if (!protect || !protect(&in, L"Wincast", &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
    std::vector<unsigned char> sealed(out.pbData, out.pbData + out.cbData);
    LocalFree(out.pbData);
    return sealed;
}

std::string Unprotect(const std::vector<unsigned char>& sealed) {
    if (sealed.empty()) return {};
    DATA_BLOB in{ static_cast<DWORD>(sealed.size()), const_cast<BYTE*>(sealed.data()) };
    DATA_BLOB entropy{ static_cast<DWORD>(sizeof(kEntropy) - 1), reinterpret_cast<BYTE*>(const_cast<char*>(kEntropy)) };
    DATA_BLOB out{};
    auto unprotect = Crypt32() ? reinterpret_cast<UnprotectFn>(GetProcAddress(Crypt32(), "CryptUnprotectData")) : nullptr;
    if (!unprotect || !unprotect(&in, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
    std::string plain(reinterpret_cast<char*>(out.pbData), out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return plain;
}

const wchar_t* EnvironmentVariable(const std::wstring& provider) {
    if (provider == L"openai") return L"OPENAI_API_KEY";
    if (provider == L"anthropic") return L"ANTHROPIC_API_KEY";
    if (provider == L"gemini") return L"GEMINI_API_KEY";
    if (provider == L"openrouter") return L"OPENROUTER_API_KEY";
    return nullptr;
}

std::wstring GetKey(const std::wstring& provider) {
    {
        std::lock_guard lock(g_mutex);
        const auto keys = Load();
        const std::string id = Util::ToUtf8(provider);
        if (keys.contains(id) && keys[id].is_string() && !keys[id].as_string().empty()) return Util::ToWide(keys[id].as_string());
    }
    std::wstring env = EnvValue(EnvironmentVariable(provider));
    if (env.empty() && provider == L"gemini") env = EnvValue(L"GOOGLE_API_KEY");
    return env;
}

bool HasStoredKey(const std::wstring& provider) {
    std::lock_guard lock(g_mutex);
    const auto keys = Load();
    const std::string id = Util::ToUtf8(provider);
    return keys.contains(id) && keys[id].is_string() && !keys[id].as_string().empty();
}

bool SetKey(const std::wstring& provider, const std::wstring& key) {
    std::lock_guard lock(g_mutex);
    auto keys = Load();
    const std::string id = Util::ToUtf8(provider);
    const std::wstring clean = Util::TrimW(key);
    if (clean.empty()) keys.as_object().erase(id);
    else keys[id] = Util::ToUtf8(clean);
    return Save(keys);
}

std::wstring Describe(const std::wstring& provider) {
    if (HasStoredKey(provider)) {
        const std::wstring k = GetKey(provider);
        if (k.size() <= 8) return L"Set";
        return k.substr(0, 3) + L"…" + k.substr(k.size() - 4);
    }
    if (const wchar_t* env = EnvironmentVariable(provider); env && !EnvValue(env).empty()) return std::wstring(L"From ") + env;
    if (provider == L"gemini" && !EnvValue(L"GOOGLE_API_KEY").empty()) return L"From GOOGLE_API_KEY";
    return L"Not set";
}

void SetFileForTests(const std::wstring& path) {
    std::lock_guard lock(g_mutex);
    g_fileOverride = path;
}

} // namespace Wincast::Engine::SecretStore
