#pragma once

#include "nabo_framepack.h"

namespace nabo_sd {
// Confirm an invalid header on fresh file handles before retiring a clip.
class StreamRecovery {
public:
    bool Ready(uint64_t now) const { return !failed_ && now >= retry_at_; }
    bool Failed() const { return failed_; }
    void Opened() {
        opened_ = true;
        open_errors_ = 0;
    }
    bool Result(Error error, uint64_t now, bool payload = false) {
        if (error == Error::Cancelled)
            return false;
        if (error == Error::Ok) {
            // A successful reopen or an unchanged frame says nothing
            // about whether subsequent payloads can be read reliably.
            if (!recovering_io_ || (payload && ++good_frames_ >= 8)) {
                timeouts_ = 0;
                recovering_io_ = false;
                good_frames_ = 0;
            }
            retry_at_ = 0;
            return false;
        }
        bool reopen = opened_ && error == Error::Io;
        if (!reopen && !payload &&
            (error == Error::Io || error == Error::Format || error == Error::Bounds ||
             error == Error::Crc))
            reopen = ++open_errors_ < 3;
        if (!reopen && error != Error::Timeout && !(payload && error == Error::Crc)) {
            failed_ = true;
            return false;
        }
        good_frames_ = 0;
        if (reopen && error == Error::Io)
            recovering_io_ = true;
        timeouts_ = std::min(timeouts_ + 1, 6u);
        retry_at_ = now + ((reopen ? 100u : 25u) << (timeouts_ - 1));
        return reopen;
    }

private:
    uint64_t retry_at_ = 0;
    unsigned timeouts_ = 0;
    unsigned open_errors_ = 0;
    unsigned good_frames_ = 0;
    bool recovering_io_ = false;
    bool failed_ = false;
    bool opened_ = false;
};

// A clip change gets its own first-frame budget while the previous video stays
// visible. Do not replace it with a neutral face just because storage is slower
// than the 40ms source cadence.
class FrameContinuity {
public:
    static constexpr uint64_t kFirstFrameMs = 1000, kHoldVideoMs = 2000;
    void Begin(uint64_t now) {
        since_ = now;
        received_ = false;
    }
    void Presented(uint64_t now) {
        since_ = now;
        received_ = true;
    }
    bool Expired(uint64_t now) const {
        return now - since_ > (received_ ? kHoldVideoMs : kFirstFrameMs);
    }

private:
    uint64_t since_ = 0;
    bool received_ = false;
};
}  // namespace nabo_sd
