#include <cassert>
#include <cstdio>
#include "nabo_scene_stream.h"

using namespace nabo_sd;

int main() {
    StreamRecovery idle, sleep;
    uint64_t now = 0;
    for (unsigned i = 0; i < 32; ++i) {
        assert(idle.Ready(now));
        idle.Result(Error::Timeout, now);
        assert(!idle.Failed() && !idle.Ready(now));
        assert(sleep.Ready(now));  // Slow idle must not poison the sleep clip.
        now += 800;
    }
    assert(idle.Ready(now));
    idle.Result(Error::Ok, now);
    assert(idle.Ready(now));
    idle.Result(Error::Timeout, now);
    assert(!idle.Ready(now + 24) && idle.Ready(now + 25));
    idle.Result(Error::Cancelled, now);
    assert(!idle.Failed());
    assert(sleep.Result(Error::Crc, now));
    assert(!sleep.Failed() && sleep.Ready(now + 100));
    assert(sleep.Result(Error::Format, now + 100));
    assert(!sleep.Result(Error::Format, now + 300));
    assert(sleep.Failed() && !sleep.Ready(now + 100000));
    StreamRecovery transient;
    assert(transient.Result(Error::Bounds, now));
    transient.Opened();
    transient.Result(Error::Ok, now + 100, true);
    assert(!transient.Failed() && transient.Ready(now + 100));
    StreamRecovery payload;
    payload.Result(Error::Crc, now, true);
    assert(!payload.Failed() && payload.Ready(now + 25));

    StreamRecovery flaky;
    flaky.Opened();
    assert(flaky.Result(Error::Io, 0, true));
    flaky.Opened();
    flaky.Result(Error::Ok, 100);
    flaky.Result(Error::Ok, 105, true);
    assert(flaky.Result(Error::Io, 110, true));
    assert(!flaky.Ready(210) && flaky.Ready(310));
    flaky.Opened();
    for (int i = 0; i < 8; ++i)
        flaky.Result(Error::Ok, 310 + i, true);
    assert(flaky.Result(Error::Io, 320, true));
    assert(!flaky.Ready(419) && flaky.Ready(420));

    FrameContinuity video;
    video.Begin(0);
    video.Presented(100);
    video.Begin(1320);             // Transition -> sleep while the old frame stays held.
    assert(!video.Expired(1920));  // 600ms SD latency used to flash a static face.
    video.Presented(1920);
    assert(!video.Expired(3920) && video.Expired(3921));
    video.Begin(4000);
    assert(!video.Expired(5000) && video.Expired(5001));
    std::puts(
        "PASS repeated SD latency recovers, per-clip backoff resets, corrupt assets stop, "
        "video survives delayed sleep handoff with bounded fallback");
}
