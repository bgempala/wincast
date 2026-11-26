#include "engine/MediaProbe.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>

namespace Wincast::Engine::MediaProbe {

size_t MemoryReader::ReadAt(uint64_t offset, void* buffer, size_t n) {
    if (offset >= m_bytes.size()) return 0;
    const size_t count = static_cast<size_t>(std::min<uint64_t>(n, m_bytes.size() - offset));
    std::memcpy(buffer, m_bytes.data() + offset, count);
    return count;
}

namespace {

class FileReader final : public Reader {
public:
    explicit FileReader(const std::wstring& path) {
        m_file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                             OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, nullptr);
        LARGE_INTEGER size{};
        if (m_file != INVALID_HANDLE_VALUE && GetFileSizeEx(m_file, &size)) m_size = static_cast<uint64_t>(size.QuadPart);
    }
    ~FileReader() override { if (m_file != INVALID_HANDLE_VALUE) CloseHandle(m_file); }
    bool Ok() const { return m_file != INVALID_HANDLE_VALUE; }
    uint64_t Size() const override { return m_size; }
    size_t ReadAt(uint64_t offset, void* buffer, size_t n) override {
        if (m_file == INVALID_HANDLE_VALUE || offset >= m_size) return 0;
        OVERLAPPED ov{};
        ov.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFull);
        ov.OffsetHigh = static_cast<DWORD>(offset >> 32);
        DWORD read = 0;
        if (!ReadFile(m_file, buffer, static_cast<DWORD>(std::min<size_t>(n, 1u << 30)), &read, &ov)) return 0;
        return read;
    }
private:
    HANDLE m_file = INVALID_HANDLE_VALUE;
    uint64_t m_size = 0;
};

uint16_t Be16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
uint32_t Be32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }
uint64_t Be64(const uint8_t* p) { return (uint64_t(Be32(p)) << 32) | Be32(p + 4); }
uint16_t Le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t Le32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }

std::vector<uint8_t> ReadBytes(Reader& r, uint64_t offset, size_t n) {
    std::vector<uint8_t> buf(n);
    buf.resize(r.ReadAt(offset, buf.data(), n));
    return buf;
}

Info Make(int w, int h, double seconds = 0) {
    Info i;
    if (w > 0 && h > 0 && w < 100000 && h < 100000) {
        i.ok = true;
        i.width = w;
        i.height = h;
        i.seconds = seconds > 0 && seconds < 1e7 ? seconds : 0;
    }
    return i;
}

// ---- ISO base media (MP4, MOV, 3GP, HEIC, AVIF) ---------------------------------------------------------------

struct Box { uint32_t type = 0; uint64_t start = 0, payload = 0, end = 0; };

constexpr uint32_t Fourcc(const char (&s)[5]) { return (uint32_t(uint8_t(s[0])) << 24) | (uint32_t(uint8_t(s[1])) << 16) | (uint32_t(uint8_t(s[2])) << 8) | uint8_t(s[3]); }

// The boxes directly inside [begin, end).
std::vector<Box> Children(Reader& r, uint64_t begin, uint64_t end) {
    std::vector<Box> out;
    uint64_t pos = begin;
    while (pos + 8 <= end && out.size() < 4096) {
        uint8_t h[16];
        if (r.ReadAt(pos, h, 8) < 8) break;
        uint64_t size = Be32(h);
        Box b;
        b.type = Be32(h + 4);
        b.start = pos;
        b.payload = pos + 8;
        if (size == 1) {
            if (r.ReadAt(pos + 8, h + 8, 8) < 8) break;
            size = Be64(h + 8);
            b.payload = pos + 16;
        } else if (size == 0) {
            size = end - pos;
        }
        if (size < b.payload - pos || pos + size > end + 0 || pos + size < pos) {
            // A box that claims to run past its parent: keep what is inside the parent and stop there
            if (size >= b.payload - pos) { b.end = end; out.push_back(b); }
            break;
        }
        b.end = pos + size;
        out.push_back(b);
        pos = b.end;
    }
    return out;
}

const Box* Find(const std::vector<Box>& boxes, uint32_t type) {
    for (const auto& b : boxes) if (b.type == type) return &b;
    return nullptr;
}

Info ProbeIsoVideo(Reader& r) {
    const auto top = Children(r, 0, r.Size());
    const Box* moov = Find(top, Fourcc("moov"));
    if (!moov) return {};
    const auto inMoov = Children(r, moov->payload, moov->end);
    double seconds = 0;
    if (const Box* mvhd = Find(inMoov, Fourcc("mvhd"))) {
        auto d = ReadBytes(r, mvhd->payload, 32);
        if (d.size() >= 32) {
            if (d[0] == 1) {
                const uint32_t scale = Be32(&d[20]);
                const uint64_t dur = Be64(&d[24]);
                if (scale) seconds = static_cast<double>(dur) / scale;
            } else {
                const uint32_t scale = Be32(&d[12]);
                const uint32_t dur = Be32(&d[16]);
                if (scale) seconds = static_cast<double>(dur) / scale;
            }
        }
    }
    for (const auto& trak : inMoov) {
        if (trak.type != Fourcc("trak")) continue;
        const auto inTrak = Children(r, trak.payload, trak.end);
        const Box* tkhd = Find(inTrak, Fourcc("tkhd"));
        if (!tkhd) continue;
        auto d = ReadBytes(r, tkhd->payload, 96);
        if (d.empty()) continue;
        const bool v1 = d[0] == 1;
        const size_t matrixAt = v1 ? 52 : 40, sizeAt = v1 ? 88 : 76;
        if (d.size() < sizeAt + 8) continue;
        const int w = static_cast<int>(Be32(&d[sizeAt]) >> 16);
        const int h = static_cast<int>(Be32(&d[sizeAt + 4]) >> 16);
        if (w <= 0 || h <= 0) continue;   // audio / text tracks have no size
        const int32_t a = static_cast<int32_t>(Be32(&d[matrixAt]));
        const int32_t b = static_cast<int32_t>(Be32(&d[matrixAt + 4]));
        const int32_t dd = static_cast<int32_t>(Be32(&d[matrixAt + 16]));
        const bool quarterTurn = a == 0 && dd == 0 && b != 0;   // rotated 90° or 270°: shown the other way round
        return quarterTurn ? Make(h, w, seconds) : Make(w, h, seconds);
    }
    return {};
}

Info ProbeIsoImage(Reader& r) {
    const auto top = Children(r, 0, r.Size());
    const Box* meta = Find(top, Fourcc("meta"));
    if (!meta) return {};
    const auto inMeta = Children(r, meta->payload + 4, meta->end);   // a full box: version + flags first
    const Box* iprp = Find(inMeta, Fourcc("iprp"));
    if (!iprp) return {};
    const Box* ipco = Find(Children(r, iprp->payload, iprp->end), Fourcc("ipco"));
    if (!ipco) return {};
    int w = 0, h = 0, turns = 0;
    for (const auto& prop : Children(r, ipco->payload, ipco->end)) {
        if (prop.type == Fourcc("ispe")) {   // the biggest one is the picture; the small ones are thumbnails
            auto d = ReadBytes(r, prop.payload, 12);
            if (d.size() < 12) continue;
            const int pw = static_cast<int>(Be32(&d[4])), ph = static_cast<int>(Be32(&d[8]));
            if (static_cast<long long>(pw) * ph > static_cast<long long>(w) * h) { w = pw; h = ph; }
        } else if (prop.type == Fourcc("irot")) {
            auto d = ReadBytes(r, prop.payload, 1);
            if (!d.empty()) turns = d[0] & 3;
        }
    }
    return (turns & 1) ? Make(h, w) : Make(w, h);
}

// ---- Matroska / WebM -------------------------------------------------------------------------------------------

struct Ebml {
    const uint8_t* p;
    size_t n;

    // Element id with its length marker kept (0x1A45DFA3); 0 on error.
    static uint32_t ReadId(const uint8_t* p, size_t n, size_t& len) {
        if (n == 0) return 0;
        const uint8_t first = p[0];
        len = first & 0x80 ? 1 : first & 0x40 ? 2 : first & 0x20 ? 3 : first & 0x10 ? 4 : 0;
        if (len == 0 || len > n) return 0;
        uint32_t id = 0;
        for (size_t i = 0; i < len; ++i) id = (id << 8) | p[i];
        return id;
    }
    // Size with the marker removed; UINT64_MAX = unknown size.
    static uint64_t ReadSize(const uint8_t* p, size_t n, size_t& len) {
        if (n == 0) { len = 0; return 0; }
        const uint8_t first = p[0];
        len = 0;
        for (int bit = 0; bit < 8; ++bit) if (first & (0x80 >> bit)) { len = static_cast<size_t>(bit) + 1; break; }
        if (len == 0 || len > n) { len = 0; return 0; }
        uint64_t v = first & (0xFF >> len);
        bool allOnes = v == (0xFFu >> len);
        for (size_t i = 1; i < len; ++i) { v = (v << 8) | p[i]; allOnes = allOnes && p[i] == 0xFF; }
        return allOnes ? UINT64_MAX : v;
    }
};

uint64_t EbmlUint(const uint8_t* p, size_t n) { uint64_t v = 0; for (size_t i = 0; i < n && i < 8; ++i) v = (v << 8) | p[i]; return v; }
double EbmlFloat(const uint8_t* p, size_t n) {
    if (n == 4) { uint32_t u = Be32(p); float f; std::memcpy(&f, &u, 4); return f; }
    if (n == 8) { uint64_t u = Be64(p); double d; std::memcpy(&d, &u, 8); return d; }
    return 0;
}

struct MkvState {
    int pixelW = 0, pixelH = 0, displayW = 0, displayH = 0;
    bool inVideoTrack = false;
    bool done = false;
    uint64_t scale = 1000000;   // nanoseconds per timestamp unit
    double duration = 0;
};

void WalkMkv(const uint8_t* p, size_t n, MkvState& s, int depth) {
    size_t pos = 0;
    while (pos < n && !s.done && depth < 8) {
        size_t idLen = 0, sizeLen = 0;
        const uint32_t id = Ebml::ReadId(p + pos, n - pos, idLen);
        if (!id) return;
        const uint64_t size = Ebml::ReadSize(p + pos + idLen, n - pos - idLen, sizeLen);
        if (!sizeLen) return;
        const size_t dataAt = pos + idLen + sizeLen;
        const size_t avail = n - std::min(n, dataAt);
        const size_t len = size == UINT64_MAX ? avail : static_cast<size_t>(std::min<uint64_t>(size, avail));
        const uint8_t* d = p + dataAt;
        switch (id) {
            case 0x18538067:   // Segment
            case 0x1654AE6B:   // Tracks
            case 0x1549A966:   // Info
                WalkMkv(d, len, s, depth + 1);
                break;
            case 0xAE: {       // TrackEntry: look at it, keep its picture size if it is the first video track
                MkvState t;
                t.scale = s.scale;
                WalkMkv(d, len, t, depth + 1);
                if (t.inVideoTrack && t.pixelW > 0 && s.pixelW == 0) {
                    s.pixelW = t.pixelW; s.pixelH = t.pixelH; s.displayW = t.displayW; s.displayH = t.displayH;
                }
                break;
            }
            case 0x83: if (EbmlUint(d, len) == 1) s.inVideoTrack = true; break;   // TrackType: 1 = video
            case 0xE0: s.inVideoTrack = true; WalkMkv(d, len, s, depth + 1); break; // Video
            case 0xB0: s.pixelW = static_cast<int>(EbmlUint(d, len)); break;
            case 0xBA: s.pixelH = static_cast<int>(EbmlUint(d, len)); break;
            case 0x54B0: s.displayW = static_cast<int>(EbmlUint(d, len)); break;
            case 0x54BA: s.displayH = static_cast<int>(EbmlUint(d, len)); break;
            case 0x2AD7B1: s.scale = EbmlUint(d, len); break;
            case 0x4489: s.duration = EbmlFloat(d, len); break;
            case 0x1F43B675:   // Cluster: the pictures start, the headers are behind us
                if (s.pixelW > 0) s.done = true;
                break;
            default: break;
        }
        if (size == UINT64_MAX) return;
        pos = dataAt + len;
    }
}

Info ProbeMkv(Reader& r) {
    auto buf = ReadBytes(r, 0, 2 * 1024 * 1024);
    if (buf.size() < 4 || Be32(buf.data()) != 0x1A45DFA3) return {};
    MkvState s;
    WalkMkv(buf.data(), buf.size(), s, 0);
    // DisplayWidth/Height default to the pixel size; a different one means the picture is shown stretched
    int w = s.pixelW, h = s.pixelH;
    if (s.displayW > 0 && s.displayH > 0 && (s.displayW != w || s.displayH != h)) {
        // keep the pixel count, use the display aspect
        w = s.displayW; h = s.displayH;
    }
    const double seconds = s.duration > 0 ? s.duration * static_cast<double>(s.scale) / 1e9 : 0;
    return Make(w, h, seconds);
}

// ---- AVI ------------------------------------------------------------------------------------------------------

Info ProbeAvi(Reader& r) {
    auto buf = ReadBytes(r, 0, 8192);
    if (buf.size() < 64 || std::memcmp(buf.data(), "RIFF", 4) != 0 || std::memcmp(buf.data() + 8, "AVI ", 4) != 0) return {};
    for (size_t i = 12; i + 8 + 40 <= buf.size(); ++i) {
        if (std::memcmp(&buf[i], "avih", 4) != 0) continue;
        const uint8_t* h = &buf[i + 8];
        const uint32_t usPerFrame = Le32(h), frames = Le32(h + 16);
        const int w = static_cast<int>(Le32(h + 32)), ht = static_cast<int>(Le32(h + 36));
        return Make(w, ht, static_cast<double>(frames) * usPerFrame / 1e6);
    }
    return {};
}

// ---- Pictures ---------------------------------------------------------------------------------------------------

int ExifOrientation(const uint8_t* p, size_t n) {
    // "Exif\0\0" then a TIFF header
    if (n < 14 || std::memcmp(p, "Exif\0\0", 6) != 0) return 1;
    const uint8_t* t = p + 6;
    const size_t tn = n - 6;
    const bool le = t[0] == 'I' && t[1] == 'I';
    if (!le && !(t[0] == 'M' && t[1] == 'M')) return 1;
    auto u16 = [&](size_t at) -> uint32_t { return at + 2 <= tn ? (le ? Le16(t + at) : Be16(t + at)) : 0; };
    auto u32 = [&](size_t at) -> uint32_t { return at + 4 <= tn ? (le ? Le32(t + at) : Be32(t + at)) : 0; };
    const uint32_t ifd = u32(4);
    const uint32_t count = u16(ifd);
    for (uint32_t i = 0; i < count && i < 200; ++i) {
        const size_t e = ifd + 2 + static_cast<size_t>(i) * 12;
        if (e + 12 > tn) break;
        if (u16(e) == 0x0112) return static_cast<int>(u16(e + 8));
    }
    return 1;
}

Info ProbeJpeg(Reader& r) {
    auto buf = ReadBytes(r, 0, 512 * 1024);
    if (buf.size() < 4 || buf[0] != 0xFF || buf[1] != 0xD8) return {};
    int orientation = 1;
    size_t pos = 2;
    while (pos + 4 <= buf.size()) {
        if (buf[pos] != 0xFF) { ++pos; continue; }
        const uint8_t marker = buf[pos + 1];
        if (marker == 0xFF) { ++pos; continue; }
        if (marker == 0xD8 || marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) { pos += 2; continue; }
        if (marker == 0xD9 || marker == 0xDA) break;   // end, or the picture data starts
        const size_t len = Be16(&buf[pos + 2]);
        if (len < 2) break;
        const uint8_t* seg = &buf[pos + 4];
        const size_t segLen = std::min(len - 2, buf.size() - std::min(buf.size(), pos + 4));
        if (marker == 0xE1) orientation = ExifOrientation(seg, segLen);
        const bool sof = (marker >= 0xC0 && marker <= 0xCF) && marker != 0xC4 && marker != 0xC8 && marker != 0xCC;
        if (sof && segLen >= 5) {
            const int h = Be16(seg + 1), w = Be16(seg + 3);
            return orientation >= 5 && orientation <= 8 ? Make(h, w) : Make(w, h);
        }
        pos += 2 + len;
    }
    return {};
}

Info ProbePicture(Reader& r) {
    auto b = ReadBytes(r, 0, 64);
    if (b.size() >= 24 && std::memcmp(b.data(), "\x89PNG\r\n\x1a\n", 8) == 0)
        return Make(static_cast<int>(Be32(&b[16])), static_cast<int>(Be32(&b[20])));
    if (b.size() >= 10 && (std::memcmp(b.data(), "GIF87a", 6) == 0 || std::memcmp(b.data(), "GIF89a", 6) == 0))
        return Make(Le16(&b[6]), Le16(&b[8]));
    if (b.size() >= 26 && b[0] == 'B' && b[1] == 'M') {
        const int w = static_cast<int>(static_cast<int32_t>(Le32(&b[18])));
        const int h = static_cast<int>(static_cast<int32_t>(Le32(&b[22])));
        return Make(std::abs(w), std::abs(h));
    }
    if (b.size() >= 30 && std::memcmp(b.data(), "RIFF", 4) == 0 && std::memcmp(b.data() + 8, "WEBP", 4) == 0) {
        if (std::memcmp(&b[12], "VP8X", 4) == 0) {
            const int w = 1 + static_cast<int>(b[24] | (b[25] << 8) | (b[26] << 16));
            const int h = 1 + static_cast<int>(b[27] | (b[28] << 8) | (b[29] << 16));
            return Make(w, h);
        }
        if (std::memcmp(&b[12], "VP8 ", 4) == 0 && b[23] == 0x9D && b[24] == 0x01 && b[25] == 0x2A)
            return Make(Le16(&b[26]) & 0x3FFF, Le16(&b[28]) & 0x3FFF);
        if (std::memcmp(&b[12], "VP8L", 4) == 0 && b[20] == 0x2F) {
            const uint32_t bits = Le32(&b[21]);
            return Make(static_cast<int>(bits & 0x3FFF) + 1, static_cast<int>((bits >> 14) & 0x3FFF) + 1);
        }
    }
    if (b.size() >= 2 && b[0] == 0xFF && b[1] == 0xD8) return ProbeJpeg(r);
    return {};
}

std::wstring Lower(std::wstring s) { for (auto& c : s) c = static_cast<wchar_t>(towlower(c)); return s; }

} // namespace

bool IsVideoExtension(const std::wstring& ext) {
    static const std::set<std::wstring> v = { L".mp4", L".m4v", L".mov", L".3gp", L".3g2", L".mkv", L".webm", L".mk3d", L".avi",
                                              L".wmv", L".flv", L".mts", L".m2ts", L".ts", L".mpg", L".mpeg", L".ogv" };
    return v.count(Lower(ext)) > 0;
}

bool IsImageExtension(const std::wstring& ext) {
    static const std::set<std::wstring> v = { L".jpg", L".jpeg", L".jfif", L".png", L".gif", L".bmp", L".webp", L".heic", L".heif",
                                              L".avif", L".tif", L".tiff", L".dng", L".cr2", L".cr3", L".nef", L".arw", L".raw" };
    return v.count(Lower(ext)) > 0;
}

Info Probe(Reader& r, const std::wstring& extensionLower) {
    if (r.Size() < 8) return {};
    uint8_t head[12] = {};
    r.ReadAt(0, head, sizeof(head));
    const bool iso = std::memcmp(head + 4, "ftyp", 4) == 0 || std::memcmp(head + 4, "moov", 4) == 0 ||
                     std::memcmp(head + 4, "mdat", 4) == 0 || std::memcmp(head + 4, "wide", 4) == 0 ||
                     std::memcmp(head + 4, "free", 4) == 0;
    if (iso) {
        const std::wstring e = Lower(extensionLower);
        const bool stillImage = e == L".heic" || e == L".heif" || e == L".avif" ||
                                std::memcmp(head + 8, "heic", 4) == 0 || std::memcmp(head + 8, "heix", 4) == 0 ||
                                std::memcmp(head + 8, "mif1", 4) == 0 || std::memcmp(head + 8, "avif", 4) == 0;
        Info i = stillImage ? ProbeIsoImage(r) : ProbeIsoVideo(r);
        if (!i.ok) i = stillImage ? ProbeIsoVideo(r) : ProbeIsoImage(r);
        return i;
    }
    if (Be32(head) == 0x1A45DFA3) return ProbeMkv(r);
    if (std::memcmp(head, "RIFF", 4) == 0 && std::memcmp(head + 8, "AVI ", 4) == 0) return ProbeAvi(r);
    return ProbePicture(r);
}

Info ProbeFile(const std::wstring& path) {
    FileReader r(path);
    if (!r.Ok()) return {};
    const size_t dot = path.find_last_of(L'.');
    return Probe(r, dot == std::wstring::npos ? std::wstring() : Lower(path.substr(dot)));
}

std::wstring Orientation(const Info& info) {
    if (!info.ok) return {};
    const double ratio = static_cast<double>(info.width) / info.height;
    if (ratio > 1.02) return L"horizontal";
    if (ratio < 0.98) return L"vertical";
    return L"square";
}

} // namespace Wincast::Engine::MediaProbe
