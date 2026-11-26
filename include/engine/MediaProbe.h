#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Wincast::Engine::MediaProbe {

// Picture size (and video length) read straight from the file headers: MP4/MOV/3GP, MKV/WebM, AVI, JPEG (with the
// EXIF orientation), PNG, GIF, BMP, WebP, HEIC/AVIF. No codecs, no shell property handlers: a few small reads per
// file, nothing extra loaded into the launcher.

struct Info {
    bool ok = false;
    int width = 0;          // as it is shown (a phone video recorded sideways with a 90° rotation flag is reported upright)
    int height = 0;
    double seconds = 0;     // videos; 0 = unknown
};

class Reader {
public:
    virtual ~Reader() = default;
    virtual uint64_t Size() const = 0;
    // Reads up to n bytes at `offset`; returns how many were read.
    virtual size_t ReadAt(uint64_t offset, void* buffer, size_t n) = 0;
};

class MemoryReader final : public Reader {
public:
    explicit MemoryReader(std::vector<uint8_t> bytes) : m_bytes(std::move(bytes)) {}
    uint64_t Size() const override { return m_bytes.size(); }
    size_t ReadAt(uint64_t offset, void* buffer, size_t n) override;
private:
    std::vector<uint8_t> m_bytes;
};

// `extensionLower` like ".mp4"; the content decides when the extension is wrong.
Info Probe(Reader& reader, const std::wstring& extensionLower);
Info ProbeFile(const std::wstring& path);

// "vertical", "horizontal" or "square" (within 2%); empty when the size is unknown.
std::wstring Orientation(const Info& info);

bool IsVideoExtension(const std::wstring& extensionLower);
bool IsImageExtension(const std::wstring& extensionLower);

} // namespace Wincast::Engine::MediaProbe
