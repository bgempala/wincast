#include "engine/Ocr.h"
#include "utils/PathUtil.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <thread>

namespace Wincast::Engine::Ocr {

namespace {

bool WriteAll(HANDLE h, const void* data, size_t bytes) {
    auto* p = static_cast<const uint8_t*>(data);
    while (bytes > 0) {
        DWORD n = 0;
        if (!WriteFile(h, p, static_cast<DWORD>(std::min<size_t>(bytes, 1 << 20)), &n, nullptr) || n == 0) return false;
        p += n;
        bytes -= n;
    }
    return true;
}

} // namespace

std::wstring Tidy(const std::wstring& raw) {
    std::wstring out;
    size_t start = 0;
    while (start <= raw.size()) {
        size_t end = raw.find(L'\n', start);
        if (end == std::wstring::npos) end = raw.size();
        std::wstring line = Util::TrimW(raw.substr(start, end - start));
        if (!line.empty()) out += (out.empty() ? L"" : L"\n") + line;
        if (end == raw.size()) break;
        start = end + 1;
    }
    return out;
}

namespace {

// "L\tx\ty\tw\th\ttext" / "W\t..." lines from WincastOcr.exe --boxes
void ParseBoxes(const std::wstring& raw, Result& result) {
    std::wstring plain;
    for (const auto& line : Util::SplitW(raw, L'\n')) {
        if (line.size() < 3 || line[1] != L'\t' || (line[0] != L'L' && line[0] != L'W')) continue;
        std::vector<std::wstring> parts;
        size_t start = 2;
        for (int k = 0; k < 4; ++k) {
            const size_t tab = line.find(L'\t', start);
            if (tab == std::wstring::npos) break;
            parts.push_back(line.substr(start, tab - start));
            start = tab + 1;
        }
        if (parts.size() < 4) continue;
        Box b;
        b.x = _wtoi(parts[0].c_str()); b.y = _wtoi(parts[1].c_str()); b.w = _wtoi(parts[2].c_str()); b.h = _wtoi(parts[3].c_str());
        b.text = line.substr(start);
        if (!b.text.empty() && b.text.back() == L'\r') b.text.pop_back();
        if (line[0] == L'L') {
            result.lines.push_back(b);
            result.words.emplace_back();
            plain += b.text + L"\n";
        } else if (!result.words.empty()) {
            result.words.back().push_back(b);
        }
    }
    result.text = Tidy(plain);
}

std::wstring Fold(const std::wstring& s) {
    std::wstring out;
    for (wchar_t c : s) {
        if (iswalnum(c)) out += static_cast<wchar_t>(towlower(c));
        else if (!out.empty() && out.back() != L' ') out += L' ';
    }
    while (!out.empty() && out.back() == L' ') out.pop_back();
    return out;
}

} // namespace

bool FindText(const Result& ocr, const std::wstring& phrase, int occurrence, Box& out) {
    const std::wstring want = Fold(phrase);
    if (want.empty()) return false;
    std::vector<std::wstring> wantWords = Util::SplitW(want, L' ');
    int seen = 0;
    // Whole words in sequence, inside one line
    for (size_t li = 0; li < ocr.words.size(); ++li) {
        const auto& words = ocr.words[li];
        for (size_t i = 0; i + wantWords.size() <= words.size(); ++i) {
            bool match = true;
            for (size_t k = 0; k < wantWords.size() && match; ++k) match = Fold(words[i + k].text) == wantWords[k];
            if (!match || ++seen < std::max(1, occurrence)) continue;
            int x0 = words[i].x, y0 = words[i].y, x1 = words[i].x + words[i].w, y1 = words[i].y + words[i].h;
            for (size_t k = 1; k < wantWords.size(); ++k) {
                const Box& w = words[i + k];
                x0 = std::min(x0, w.x); y0 = std::min(y0, w.y); x1 = std::max(x1, w.x + w.w); y1 = std::max(y1, w.y + w.h);
            }
            out = { phrase, x0, y0, x1 - x0, y1 - y0 };
            return true;
        }
    }
    // A line that contains it (part of a word, or punctuation in between)
    seen = 0;
    for (const auto& line : ocr.lines) {
        if (Fold(line.text).find(want) == std::wstring::npos || ++seen < std::max(1, occurrence)) continue;
        out = line;
        return true;
    }
    return false;
}

Result Recognize(const std::vector<uint8_t>& bgra, int width, int height, const std::wstring& language, bool withBoxes) {
    Result result;
    if (width < 4 || height < 4 || bgra.size() != static_cast<size_t>(width) * height * 4) {
        result.error = L"That area is too small to read.";
        return result;
    }
    const std::wstring exe = Util::GetExeDir() + L"\\WincastOcr.exe";
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        result.error = L"WincastOcr.exe is missing next to Wincast.exe.";
        return result;
    }

    SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };
    HANDLE outRead = nullptr, outWrite = nullptr, inRead = nullptr, inWrite = nullptr;
    if (!CreatePipe(&outRead, &outWrite, &sa, 0)) { result.error = L"Couldn't start the text reader."; return result; }
    if (!CreatePipe(&inRead, &inWrite, &sa, 0)) {
        CloseHandle(outRead);
        CloseHandle(outWrite);
        result.error = L"Couldn't start the text reader.";
        return result;
    }
    SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);

    std::wstring cmd = L"\"" + exe + L"\"";
    if (!language.empty()) cmd += L" --lang " + language;
    if (withBoxes) cmd += L" --boxes";
    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = inRead;
    si.hStdOutput = outWrite;
    si.hStdError = outWrite;
    PROCESS_INFORMATION pi = {};
    const BOOL started = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                                        nullptr, nullptr, &si, &pi);
    CloseHandle(outWrite);
    CloseHandle(inRead);
    if (!started) {
        CloseHandle(outRead);
        CloseHandle(inWrite);
        result.error = L"Couldn't start the text reader.";
        return result;
    }
    CloseHandle(pi.hThread);

    // Feed the picture from a second thread so a helper that stops reading can never block us
    std::thread feeder([inWrite, &bgra, width, height]() {
        const uint32_t header[2] = { static_cast<uint32_t>(width), static_cast<uint32_t>(height) };
        if (WriteAll(inWrite, header, sizeof(header))) WriteAll(inWrite, bgra.data(), bgra.size());
        CloseHandle(inWrite);
    });

    std::string output;
    std::atomic<bool> timedOut{ false };
    std::thread watchdog([&]() {
        if (WaitForSingleObject(pi.hProcess, 30000) == WAIT_TIMEOUT) {
            timedOut = true;
            TerminateProcess(pi.hProcess, 1);
        }
    });
    char buf[8192];
    DWORD n = 0;
    while (ReadFile(outRead, buf, sizeof(buf), &n, nullptr) && n > 0) output.append(buf, n);
    watchdog.join();
    feeder.join();
    CloseHandle(outRead);

    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);

    const std::wstring text = Util::ToWide(output);
    if (timedOut) {
        result.error = L"Reading the text took too long.";
    } else if (code != 0) {
        result.error = text.empty() ? L"Windows couldn't read the text." : text;
    } else {
        result.ok = true;
        if (withBoxes) ParseBoxes(text, result);
        else result.text = Tidy(text);
    }
    return result;
}

} // namespace Wincast::Engine::Ocr
