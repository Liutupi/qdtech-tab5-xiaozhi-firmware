#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace tab5_live {

// Only Qingting's public 64k audio rendition. Other origins, variant lists,
// encryption, discontinuities and transport formats fall back to MP3.
constexpr std::string_view kManifest = "https://ls-hw.qtfm.cn/live/";
constexpr std::string_view kCdn = "//ls-hw-ot.qtfm.cn/live/";
constexpr size_t kManifestBytes = 8192;
constexpr size_t kSegmentBytes = 112 * 1024;

inline std::string_view Station(std::string_view url, std::string_view prefix,
                                std::string_view suffix) {
    if (url.size() <= prefix.size() + suffix.size() || url.substr(0, prefix.size()) != prefix ||
        url.substr(url.size() - suffix.size()) != suffix)
        return {};
    auto digits = url.substr(prefix.size(), url.size() - prefix.size() - suffix.size());
    if (digits.size() > 10 || digits.find_first_not_of("0123456789") != std::string_view::npos)
        return {};
    return digits;
}

inline std::string PlaylistFor(std::string_view url) {
    const auto id = Station(url, "https://lhttp.qtfm.cn/live/", "/64k.mp3");
    return id.empty() ? std::string() : std::string(kManifest) + std::string(id) + "/64k.m3u8";
}

struct Playlist {
    uint64_t first = 0;
    size_t count = 0;
    std::array<std::string_view, 16> urls{};
    bool Parse(std::string_view body, std::string_view id) {
        first = count = 0;
        if (id.empty() || body.size() > kManifestBytes || body.find('\0') != body.npos ||
            (body.substr(0, 8) != "#EXTM3U\n" && body.substr(0, 9) != "#EXTM3U\r\n"))
            return false;
        constexpr std::string_view tag = "#EXT-X-MEDIA-SEQUENCE:";
        bool have_sequence = false, pending = false;
        while (!body.empty()) {
            const auto pos = body.find('\n');
            auto line = body.substr(0, pos);
            body.remove_prefix(pos == body.npos ? body.size() : pos + 1);
            if (!line.empty() && line.back() == '\r')
                line.remove_suffix(1);
            if (line.empty())
                continue;
            if (line.substr(0, tag.size()) == tag) {
                line.remove_prefix(tag.size());
                if (have_sequence || count || line.empty() || line.size() > 18)
                    return false;
                for (char c : line) {
                    if (c < '0' || c > '9')
                        return false;
                    first = first * 10 + unsigned(c - '0');
                }
                have_sequence = true;
            } else if (line.substr(0, 8) == "#EXTINF:") {
                if (pending)
                    return false;
                pending = true;
            } else if (line.front() == '#') {
                if (line.find("#EXT-X-KEY") == 0 || line.find("#EXT-X-DISCONTINUITY") == 0 ||
                    line.find("#EXT-X-MAP") == 0 || line.find("#EXT-X-BYTERANGE") == 0 ||
                    line.find("#EXT-X-STREAM-INF") == 0 || line.find("#EXT-X-ENDLIST") == 0)
                    return false;
            } else {
                if (line.substr(0, 6) == "https:")
                    line.remove_prefix(6);
                if (!pending || !have_sequence || count == urls.size() || line.size() > 192 ||
                    line.substr(0, kCdn.size()) != kCdn || line.substr(line.size() - 3) != ".ts")
                    return false;
                auto path = line.substr(kCdn.size());
                if (path.substr(0, id.size()) != id || path.substr(id.size(), 5) != "/64k/")
                    return false;
                path.remove_prefix(id.size() + 5);
                if (path.size() <= 3 ||
                    path.substr(0, path.size() - 3).find_first_not_of("0123456789/-") != path.npos)
                    return false;
                urls[count++] = line;
                pending = false;
            }
        }
        return count && !pending;
    }
    uint64_t Start() const { return first + (count > 3 ? count - 3 : 0); }
};

struct Adts {
    int bytes = 0;
    int rate = 0;
};

inline Adts Header(const uint8_t* p, size_t left) {
    if (left < 7 || p[0] != 0xff || (p[1] & 0xf7) != 0xf1 || (p[2] >> 6) != 1 ||
        ((p[2] & 1) << 2 | (p[3] >> 6)) != 2 || (p[6] & 3))
        return {};
    constexpr int rate[] = {0, 0, 0, 48000, 44100, 32000, 24000, 22050};
    const unsigned index = (p[2] >> 2) & 15;
    if (index < 3 || index >= 8)
        return {};
    const int bytes = ((p[3] & 3) << 11) | (p[4] << 3) | (p[5] >> 5);
    if (bytes <= 7 || bytes > 2048)
        return {};
    return {bytes, rate[index]};
}

// Validate the audio PES continuity and all ADTS boundaries before a single
// byte reaches the player. Pack in place, always behind the input cursor.
inline size_t Unpack(uint8_t* buffer, size_t bytes) {
    if (!buffer || !bytes || bytes > kSegmentBytes || bytes % 188)
        return 0;
    int pid = -1, next = -1;
    size_t out = 0;
    for (size_t i = 0; i < bytes; i += 188) {
        const auto* p = buffer + i;
        if (p[0] != 0x47 || (p[1] & 0x80) || (p[3] & 0xc0))
            return 0;
        const int stream = ((p[1] & 31) << 8) | p[2];
        if (!(p[3] & 0x10))
            continue;
        size_t off = 4;
        if (p[3] & 0x20)
            off += 1 + p[4];
        if (off >= 188)
            return 0;
        if (p[1] & 0x40) {
            if (off + 9 > 188 || p[off] || p[off + 1] || p[off + 2] != 1 || p[off + 3] != 0xc0) {
                if (stream == pid)
                    return 0;
                continue;
            }
            if (pid != -1 && pid != stream)
                return 0;
            pid = stream;
            off += 9 + p[off + 8];
            if (off >= 188)
                return 0;
        }
        if (stream != pid)
            continue;
        if (next != -1 && next != (p[3] & 15))
            return 0;
        next = (p[3] + 1) & 15;
        std::memmove(buffer + out, p + off, 188 - off);
        out += 188 - off;
    }
    for (size_t pos = 0; pos < out;) {
        const auto frame = Header(buffer + pos, out - pos);
        if (!frame.bytes || size_t(frame.bytes) > out - pos)
            return 0;
        pos += frame.bytes;
    }
    return out;
}
}  // namespace tab5_live
