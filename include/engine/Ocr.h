#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace Wincast::Engine::Ocr {

struct Box {
    std::wstring text;
    int x = 0, y = 0, w = 0, h = 0;   // picture pixels
};

struct Result {
    bool ok = false;
    std::wstring text;     // line breaks as '\n'; empty when the picture has no text
    std::wstring error;    // why it failed, in words for the user
    std::vector<Box> lines;                 // with positions (only when asked for)
    std::vector<std::vector<Box>> words;    // words[i] = the words of lines[i]
};

// Reads the text in a picture (top-down BGRA, width x height) with Windows' built-in OCR. The work is done by
// WincastOcr.exe next to the program: the Windows Runtime libraries it needs are loaded only while it runs.
// Blocks (typically well under a second); call it from a worker thread. `language` is a tag such as "en-US"
// (empty: the languages of the Windows profile). `withBoxes` also returns where each line and word is.
Result Recognize(const std::vector<uint8_t>& bgra, int width, int height, const std::wstring& language = std::wstring(),
                 bool withBoxes = false);

// Where `phrase` is in OCR output: the box around the matching words (case-insensitive, whole words first, then a
// line containing it). `occurrence` counts from 1. False when it isn't there.
bool FindText(const Result& ocr, const std::wstring& phrase, int occurrence, Box& out);

// Tidies recognised text for use: trims lines, drops empty ones, joins the rest with '\n'.
std::wstring Tidy(const std::wstring& raw);

} // namespace Wincast::Engine::Ocr
