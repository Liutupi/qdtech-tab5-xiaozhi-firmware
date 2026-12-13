#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace tab5_mp3 {

// MPEG Layer III only. The radio service also supports lower-rate non-relay
// streams on non-native builds. Free-format frames have no bounded length.
struct Frame {
    int bytes = 0;
    int bitrate = 0;
    int rate = 0;
    int channels = 0;
};

inline Frame Header(const uint8_t* p) {
    constexpr int mpeg1[] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
    constexpr int mpeg2[] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
    constexpr int rates[] = {44100, 48000, 32000};
    const unsigned version = (p[1] >> 3) & 3;
    const unsigned freq = (p[2] >> 2) & 3;
    if (p[0] != 0xff || (p[1] & 0xe6) != 0xe2 || version == 1 || freq == 3 || (p[3] & 3) == 2)
        return {};
    const int rate = rates[freq] >> (version == 3 ? 0 : version == 2 ? 1 : 2);
    const int bitrate = (version == 3 ? mpeg1 : mpeg2)[p[2] >> 4] * 1000;
    if (!bitrate)
        return {};
    const int bytes = (version == 3 ? 144 : 72) * bitrate / rate + ((p[2] >> 1) & 1);
    return {bytes, bitrate, rate, (p[3] >> 6) == 3 ? 1 : 2};
}

// Always rewind even when the previous frame consumed the last byte. The
// network reader appends at base + left, never at the old decoder position.
inline void Compact(uint8_t* base, uint8_t*& cursor, int left) {
    if (cursor != base && left > 0)
        std::memmove(base, cursor, size_t(left));
    cursor = base;
}

class Framer {
public:
    // Acquire lock only on a pair of matching headers. An HTTP body can
    // start halfway through audio data, including a false sync word.
    Frame Find(uint8_t*& p, int& left, bool ended) {
        while (left >= 4) {
            const Frame frame = Header(p);
            if (frame.bytes) {
                if (frame.bytes > left || (!locked_ && frame.bytes + 4 > left)) {
                    if (!ended)
                        return {};
                } else if (locked_ || Matches(frame, Header(p + frame.bytes))) {
                    locked_ = true;
                    return frame;
                }
            }
            locked_ = false;
            ++p;
            --left;
            ++skipped_;
        }
        return {};
    }
    bool Lost() const { return skipped_ > 128 * 1024; }
    void Decoded() { skipped_ = 0; }

private:
    static bool Matches(const Frame& a, const Frame& b) {
        return b.bytes && a.rate == b.rate && a.channels == b.channels;
    }
    bool locked_ = false;
    size_t skipped_ = 0;
};

}  // namespace tab5_mp3
