// WincastOcr.exe: reads text out of a picture with Windows' built-in OCR (the same engine as Snipping Tool's
// "Text actions"; offline, nothing leaves the PC). It is a separate small program so that the Windows Runtime
// libraries it needs are loaded only while text is being read, never inside the launcher.
//
//   stdin : uint32 width, uint32 height, then width*height*4 bytes of top-down BGRA pixels
//   argv  : optional  --lang <tag>   (for example en-US); default: the languages of the Windows profile
//   stdout: the recognised text as UTF-8, one line per text line; on failure a short reason
//   exit  : 0 text read (possibly none) | 2 no OCR language available | 3 unusable input | 4 Windows refused
//
// --jpeg <quality 30-95> turns the same input into a JPEG on stdout instead (a screenshot the launcher hands to a
// vision model), so the image encoder never loads into the launcher either.
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <unknwn.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace winrt;
using namespace winrt::Windows::Graphics::Imaging;
using namespace winrt::Windows::Media::Ocr;
using namespace winrt::Windows::Storage::Streams;

namespace {

bool ReadAll(void* dst, size_t bytes) {
    auto* p = static_cast<uint8_t*>(dst);
    while (bytes > 0) {
        const size_t want = bytes > (1u << 20) ? (1u << 20) : bytes;
        const size_t n = fread(p, 1, want, stdin);
        if (n == 0) return false;
        p += n;
        bytes -= n;
    }
    return true;
}

std::string Utf8(const std::wstring_view w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

int Fail(int code, const char* message) {
    fputs(message, stdout);
    return code;
}

} // namespace

// `WincastOcr --startup on|off|query`: "Start with Windows" for the Store package, through its StartupTask (needs the
// package identity this helper shares with Wincast.exe). Exit code: 0 on, 1 off, 4 turned off by the user in Windows
// Settings (only they can turn it back on there), 3 failed / not packaged.
int StartupMain(const std::string& verb) {
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        using winrt::Windows::ApplicationModel::StartupTask;
        using winrt::Windows::ApplicationModel::StartupTaskState;
        // Every startup task of the package (the task sits on the hidden background app entry, not on this one)
        StartupTask task{ nullptr };
        for (const auto& t : StartupTask::GetForCurrentPackageAsync().get())
            if (t.TaskId() == L"WincastStartup") task = t;
        if (!task) return Fail(3, "This package has no WincastStartup task.");
        auto code = [](StartupTaskState s) {
            switch (s) {
                case StartupTaskState::Enabled:
                case StartupTaskState::EnabledByPolicy: return 0;
                case StartupTaskState::DisabledByUser:
                case StartupTaskState::DisabledByPolicy: return 4;
                default: return 1;
            }
        };
        if (verb == "on") return code(task.RequestEnableAsync().get());
        if (verb == "off") {
            task.Disable();
            return 0;
        }
        return code(task.State());
    } catch (const winrt::hresult_error& e) {
        printf("StartupTask failed: 0x%08X %ls\n", static_cast<unsigned>(e.code()), e.message().c_str());
        return 3;
    } catch (...) {
        return 3;
    }
}

int main(int argc, char** argv) {
    if (argc >= 3 && std::string(argv[1]) == "--startup") return StartupMain(argv[2]);
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);

    std::string lang;
    int jpegQuality = 0;
    bool boxes = false;   // --boxes: every line and word with its position (for clicking on text)
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--boxes") boxes = true;
        if (i + 1 >= argc) continue;
        if (std::string(argv[i]) == "--lang") lang = argv[i + 1];
        if (std::string(argv[i]) == "--jpeg") jpegQuality = atoi(argv[i + 1]);
    }

    uint32_t header[2] = {};
    if (!ReadAll(header, sizeof(header))) return Fail(3, "No picture was received.");
    const uint32_t width = header[0], height = header[1];

    if (jpegQuality > 0) {
        if (width < 4 || height < 4 || width > 8192 || height > 8192) return Fail(3, "The picture is too small or too large.");
        std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
        if (!ReadAll(pixels.data(), pixels.size())) return Fail(3, "The picture was cut short.");
        try {
            init_apartment();
            InMemoryRandomAccessStream stream;
            BitmapPropertySet props;
            const float q = static_cast<float>(jpegQuality < 30 ? 30 : jpegQuality > 95 ? 95 : jpegQuality) / 100.0f;
            props.Insert(L"ImageQuality", BitmapTypedValue(box_value(q), Windows::Foundation::PropertyType::Single));
            BitmapEncoder encoder = BitmapEncoder::CreateAsync(BitmapEncoder::JpegEncoderId(), stream, props).get();
            encoder.SetPixelData(BitmapPixelFormat::Bgra8, BitmapAlphaMode::Ignore, width, height, 96.0, 96.0,
                                 array_view<const uint8_t>(pixels.data(), pixels.data() + pixels.size()));
            encoder.FlushAsync().get();
            const uint32_t size = static_cast<uint32_t>(stream.Size());
            DataReader reader(stream.GetInputStreamAt(0));
            reader.LoadAsync(size).get();
            std::vector<uint8_t> jpeg(size);
            reader.ReadBytes(jpeg);
            fwrite(jpeg.data(), 1, jpeg.size(), stdout);
            return 0;
        } catch (...) {
            return Fail(4, "Windows couldn't compress the picture.");
        }
    }

    const uint32_t maxSide = OcrEngine::MaxImageDimension();
    if (width < 4 || height < 4 || width > maxSide || height > maxSide) return Fail(3, "The picture is too small or too large to read.");
    const uint64_t total = static_cast<uint64_t>(width) * height * 4;
    if (total > (96ull << 20)) return Fail(3, "The picture is too large to read.");

    std::vector<uint8_t> pixels(static_cast<size_t>(total));
    if (!ReadAll(pixels.data(), pixels.size())) return Fail(3, "The picture was cut short.");

    try {
        init_apartment();

        OcrEngine engine{ nullptr };
        if (!lang.empty()) {
            const std::wstring tag(lang.begin(), lang.end());
            Windows::Globalization::Language language{ tag };
            if (OcrEngine::IsLanguageSupported(language)) engine = OcrEngine::TryCreateFromLanguage(language);
        }
        if (!engine) engine = OcrEngine::TryCreateFromUserProfileLanguages();
        if (!engine) {
            auto available = OcrEngine::AvailableRecognizerLanguages();
            if (available.Size() > 0) engine = OcrEngine::TryCreateFromLanguage(available.GetAt(0));
        }
        if (!engine) return Fail(2, "Windows has no text-recognition language installed. Add one under Settings > Time & language > Language & region.");

        DataWriter writer;
        writer.WriteBytes(array_view<const uint8_t>(pixels.data(), pixels.data() + pixels.size()));
        SoftwareBitmap bitmap = SoftwareBitmap::CreateCopyFromBuffer(writer.DetachBuffer(), BitmapPixelFormat::Bgra8,
                                                                     static_cast<int32_t>(width), static_cast<int32_t>(height), BitmapAlphaMode::Ignore);
        OcrResult result = engine.RecognizeAsync(bitmap).get();

        std::string out;
        if (boxes) {
            // "L|W <tab> x <tab> y <tab> w <tab> h <tab> text" in picture pixels; each line is followed by its words
            auto box = [](float x, float y, float w, float h) {
                char buf[96];
                snprintf(buf, sizeof(buf), "%d\t%d\t%d\t%d\t", static_cast<int>(x), static_cast<int>(y), static_cast<int>(w + 0.5f), static_cast<int>(h + 0.5f));
                return std::string(buf);
            };
            for (auto const& line : result.Lines()) {
                float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
                std::string words;
                for (auto const& word : line.Words()) {
                    const auto r = word.BoundingRect();
                    x0 = (std::min)(x0, r.X); y0 = (std::min)(y0, r.Y);
                    x1 = (std::max)(x1, r.X + r.Width); y1 = (std::max)(y1, r.Y + r.Height);
                    words += "W\t" + box(r.X, r.Y, r.Width, r.Height) + Utf8(word.Text().c_str()) + "\n";
                }
                if (x1 < x0) continue;
                out += "L\t" + box(x0, y0, x1 - x0, y1 - y0) + Utf8(line.Text().c_str()) + "\n" + words;
            }
            fwrite(out.data(), 1, out.size(), stdout);
            return 0;
        }
        for (auto const& line : result.Lines()) out += Utf8(line.Text().c_str()) + "\n";
        fwrite(out.data(), 1, out.size(), stdout);
        return 0;
    } catch (hresult_error const& e) {
        const std::string message = "Windows couldn't read the picture: " + Utf8(e.message().c_str());
        fputs(message.c_str(), stdout);
        return 4;
    } catch (...) {
        return Fail(4, "Windows couldn't read the picture.");
    }
}
