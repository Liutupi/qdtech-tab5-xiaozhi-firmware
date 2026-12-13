#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "tab5_audio_stream.h"

namespace tab5_nas_prefetch {
inline constexpr size_t kRingBytes = 256 * 1024;
inline constexpr size_t kLargeRingBytes = 512 * 1024;
inline constexpr size_t kRingReserve = 512 * 1024;
inline constexpr size_t kRingStep = 64 * 1024;
inline constexpr size_t kReadBytes = 16 * 1024;
inline constexpr size_t kStartBytes = 320 * 1024;
inline constexpr size_t kResumeBytes = 224 * 1024;
inline constexpr size_t kMinRunway = 224 * 1024;
// A measured 96 kb/s tunnel transfer fell about 25 seconds behind playback.
// On a healthy transfer the byte target starts audio immediately.
inline constexpr int64_t kStartWaitUs = 26000000;
inline constexpr size_t kRepairWater = 128 * 1024;
inline constexpr unsigned kMaxRepairs = 6;
inline constexpr int kReadTimeoutMs = 2500;
inline constexpr int kConnectTimeoutMs = 5000;
inline constexpr int64_t kRepairGapUs = 4500000;

inline size_t PreferredRing(size_t free_bytes) {
    if (free_bytes < kRingReserve + kRingBytes)
        return 0;
    const size_t affordable = (free_bytes - kRingReserve) / kRingStep * kRingStep;
    return affordable < kLargeRingBytes ? affordable : kLargeRingBytes;
}

// A trickling socket can return some bytes on every read while still starving
// the decoder. Only renew it after a previously well-filled ring is draining
// and the measured rate stays below two thirds of local96's 12,000 bytes/s.
class DownloadPace {
public:
    bool ShouldRenew(int64_t now, size_t received, size_t queued) {
        constexpr size_t watch_water = 160 * 1024;
        constexpr size_t renew_water = 112 * 1024;
        if (queued >= 192 * 1024)
            primed_ = true;
        if (!primed_ || now < next_check_us_ || queued > watch_water) {
            watching_ = false;
            return false;
        }
        if (!watching_) {
            watching_ = true;
            sample_us_ = now;
            sample_bytes_ = received;
            return false;
        }
        const int64_t elapsed = now - sample_us_;
        if (elapsed < 8LL * 1000000)
            return false;
        const uint64_t bytes = received - sample_bytes_;
        sample_us_ = now;
        sample_bytes_ = received;
        return queued <= renew_water && bytes * 1000000 < uint64_t(elapsed) * 8000;
    }

    void Restart(int64_t now) {
        // A ranged response continues the same song. If playback was already
        // draining its ring, the new connection may never refill it to 192 KiB.
        watching_ = false;
        next_check_us_ = now + 30LL * 1000000;
    }

private:
    int64_t next_check_us_ = 0;
    int64_t sample_us_ = 0;
    size_t sample_bytes_ = 0;
    bool primed_ = false;
    bool watching_ = false;
};

// A large read is from the current HTTP body, not a new HTTP range request.
// A short read timeout is recoverable on the existing socket while there is
// plenty of audio queued. A transport error always needs a fresh connection.
inline bool ShouldRepair(bool transport_failed, int64_t gap_us, size_t queued) {
    return transport_failed || (gap_us >= kRepairGapUs && queued <= kRepairWater);
}

// The SDK's blocking read can wait for several TLS records before returning.
inline size_t NextRead(size_t remaining, size_t queued) {
    const size_t block = queued <= kRepairWater ? 4096 : kReadBytes;
    return remaining < block ? remaining : block;
}

// Arm the independent socket watchdog before a body read. A slow read must leave
// enough queued audio for a new TLS handshake while the decoder keeps running.
inline int64_t BodyReadLimitUs(size_t queued) {
    if (queued <= kRepairWater)
        return kRepairGapUs;
    return queued >= kStartBytes ? 15LL * 1000000 : 9LL * 1000000;
}

// A command poll shares the radio with the current HTTPS file. Let it run
// once the decoder has a reserve, or as soon as the full file is in memory.
inline std::atomic<bool> defer_tunnel_poll{false};
class PlaybackReserve {
public:
    explicit PlaybackReserve(bool nas_file) : active_(nas_file) {
        if (active_)
            defer_tunnel_poll.store(true, std::memory_order_relaxed);
    }
    ~PlaybackReserve() {
        if (active_)
            defer_tunnel_poll.store(false, std::memory_order_relaxed);
    }
    void Update(size_t have, size_t capacity, bool reading) const {
        if (!active_)
            return;
        const size_t reserve = capacity - capacity / 4;
        const size_t threshold = reserve < kStartBytes ? reserve : kStartBytes;
        defer_tunnel_poll.store(reading && have < threshold, std::memory_order_relaxed);
    }

private:
    bool active_;
};

inline bool ValidResume(int status, int64_t body_bytes, tab5_audio_stream::Range range,
                        uint64_t next, uint64_t total) {
    return status == 206 && range.valid && total > next && range.first == next &&
           range.total == total && range.last == total - 1 && body_bytes > 0 &&
           static_cast<uint64_t>(body_bytes) == total - next;
}

inline size_t Target(size_t requested, size_t ring_capacity) {
    // Allow space for the next read even on the 96 KiB memory fallback.
    constexpr size_t kHeadroom = kReadBytes;
    return ring_capacity <= kHeadroom              ? ring_capacity
           : requested < ring_capacity - kHeadroom ? requested
                                                   : ring_capacity - kHeadroom;
}

struct StartCushion {
    size_t bytes;
    int64_t wait_us;
};

inline StartCushion StartFor(size_t capacity, int64_t elapsed_us) {
    const size_t normal = Target(kStartBytes, capacity);
    const size_t deep = Target(448 * 1024, capacity);
    // If the usual cushion has still not filled at 1.5 times the 96 kb/s
    // playback rate, use more of the existing ring before starting this file.
    if (deep > normal && elapsed_us >= int64_t(normal) * 1000000 / 18000)
        return {deep, kStartWaitUs + 10000000};
    return {normal, kStartWaitUs};
}
}  // namespace tab5_nas_prefetch
