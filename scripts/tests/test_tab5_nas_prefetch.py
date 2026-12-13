"""Drive the actual Tab5 NAS reader through 96 kbps consumption and stalled TLS bodies."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

BOARD = Path(__file__).resolve().parents[2] / "main/boards/qdtech/tab5"


@unittest.skipUnless(shutil.which("c++"), "C++ compiler required")
class NasPrefetchTests(unittest.TestCase):
    def test_whole_song_reader_keeps_queued_audio_across_range_recovery(self):
        source = (BOARD / "radio_service.cc").read_text()
        reader = source[source.index("struct StreamResponse {"):
                        source.index("struct DeferredReader {")]
        # A NAS request must never enter the separate live segment transport.
        reader = (reader[:reader.index("struct SegmentHttp {")] +
                  "void ReadLiveSegments(StreamReader*) { assert(false); }\n" +
                  reader[reader.index("void StreamReaderTask(void* arg) {"):])
        harness = r'''
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "tab5_nas_prefetch.h"

constexpr uint64_t kSongSize = 12000 * 250, kConsumeBytes = 12000;
constexpr int kReadChunkBytes = 4096, MALLOC_CAP_SPIRAM = 1, MALLOC_CAP_8BIT = 2;
constexpr int ESP_ERR_HTTP_EAGAIN = 0x7007, ESP_OK = 0, portMAX_DELAY = 100;
constexpr int pdMS_TO_TICKS(int ticks) { return ticks; }
struct FakeClient {
    uint64_t cursor = 0, request_at = 0;
    int timeout = 0, get_count = 1;
    bool stalled = false, sent_stall = false, sent_disconnect = false;
    bool faulty = false, wrong_range = false, sent_blocking_read = false;
    bool slow_body = false;
    int64_t armed = 0, limit = 0;
    tab5_audio_stream::Range* response = nullptr;
    std::vector<uint64_t> ranges;
};
using esp_http_client_handle_t = FakeClient*;
struct Ring {
    std::deque<unsigned char> bytes;
    uint64_t played = 0, credit = 0;
    unsigned underruns = 0;
    bool started = false;
};
using StreamBufferHandle_t = Ring*;
using SemaphoreHandle_t = int*;
constexpr auto kCapacity = tab5_nas_prefetch::kRingBytes;
static Ring* active;
static int64_t now_us;
static std::mutex g_stream_client_mutex;
static std::atomic<esp_http_client_handle_t> g_active_stream_client;
static std::atomic<int64_t> g_last_stream_progress_us;
unsigned char sample(uint64_t offset) { return (offset * 13 + (offset >> 11) * 17) & 255; }
void advance(int64_t us) {
    now_us += us;
    assert(now_us < 330000000);
    auto& ring = *active;
    if (!ring.started && ring.bytes.size() >=
        tab5_nas_prefetch::Target(tab5_nas_prefetch::kStartBytes,kCapacity))
        ring.started = true;
    if (!ring.started)
        return;
    ring.credit += uint64_t(us) * kConsumeBytes;
    const size_t demand = std::min<uint64_t>(ring.credit / 1000000, kSongSize - ring.played);
    ring.credit %= 1000000;
    if (ring.bytes.size() < demand) ++ring.underruns;
    for (size_t i = 0; i < demand && !ring.bytes.empty(); ++i) {
        assert(ring.bytes.front() == sample(ring.played++));
        ring.bytes.pop_front();
    }
}
int64_t esp_timer_get_time() { return now_us; }
void vTaskDelay(int ms) { advance(int64_t(ms) * 1000); }
void UpdateStreamProgress(FakeClient* c, int64_t when, int64_t limit=25000000) {
    c->armed=when;c->limit=limit;
}
void* heap_caps_malloc(size_t n,int) { return std::malloc(n); }
void heap_caps_free(void* p) { std::free(p); }
size_t xStreamBufferSpacesAvailable(StreamBufferHandle_t r) { return kCapacity - r->bytes.size(); }
size_t xStreamBufferBytesAvailable(StreamBufferHandle_t r) { return r->bytes.size(); }
bool xStreamBufferIsEmpty(StreamBufferHandle_t r) { return r->bytes.empty(); }
size_t xStreamBufferSend(StreamBufferHandle_t r, const uint8_t* p, size_t n, int) {
    assert(n <= xStreamBufferSpacesAvailable(r));
    r->bytes.insert(r->bytes.end(), p, p+n);
    return n;
}
void xSemaphoreGive(SemaphoreHandle_t s) { ++*s; }
struct Finished {};
void vTaskSuspend(void*) { throw Finished{}; }
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
int esp_http_client_close(FakeClient*) { return ESP_OK; }
int esp_http_client_clear_response_buffer(FakeClient*) { return ESP_OK; }
int esp_http_client_set_timeout_ms(FakeClient* c,int t) { c->timeout=t; return ESP_OK; }
int esp_http_client_set_header(FakeClient* c, const char* key, const char* value) {
    assert(std::string(key)=="Range" && std::string(value).find("bytes=")==0);
    c->request_at=std::stoull(std::string(value).substr(6));
    return ESP_OK;
}
int esp_http_client_open(FakeClient* c, int) {
    assert(c->timeout==tab5_nas_prefetch::kConnectTimeoutMs);
    assert(c->request_at == c->cursor);  // request begins after all queued bytes
    c->ranges.push_back(c->request_at);
    ++c->get_count;
    advance(600000);
    return ESP_OK;
}
int esp_http_client_get_status_code(FakeClient*) { return 206; }
int esp_http_client_fetch_headers(FakeClient* c) {
    advance(1000000);
    c->stalled=false;
    *c->response={true,c->cursor+(c->wrong_range?1:0),kSongSize-1,kSongSize};
    return kSongSize-c->cursor;
}
bool esp_http_client_is_complete_data_received(FakeClient* c) { return c->cursor==kSongSize; }
int esp_http_client_read(FakeClient* c,char* out,int count) {
    assert(count<=16384 && c->timeout==tab5_nas_prefetch::kReadTimeoutMs);
    if (c->faulty && now_us>=35000000 && !c->sent_stall) {
        c->sent_stall=true; c->stalled=true;
    }
    if (c->stalled) {
        advance(int64_t(c->timeout)*1000);
        return -ESP_ERR_HTTP_EAGAIN;
    }
    if (c->faulty && now_us>=125000000 && !c->sent_disconnect) {
        c->sent_disconnect=true;
        return -1;
    }
    if (c->faulty && now_us>=175000000 && !c->sent_blocking_read) {
        c->sent_blocking_read=true;
        assert(c->armed>0 && c->limit>0 && c->limit<=9000000);
        advance(std::max<int64_t>(1,c->armed+c->limit-now_us));
        return -1;
    }
    auto n=std::min<uint64_t>(count,kSongSize-c->cursor);
    const bool trickling = c->slow_body && now_us >= 60000000 && c->get_count == 1;
    const int bytes_per_second = trickling ? 6000 : 400000;
    advance(int64_t(n)*1000000/bytes_per_second+1000);
    for (uint64_t i=0;i<n;++i) out[i]=sample(c->cursor++);
    return n;
}
''' + reader + r'''
void scenario(bool fault, bool bad_range, bool slow_body = false) {
    Ring ring;
    active=&ring; now_us=0;
    FakeClient c;
    c.faulty=fault; c.wrong_range=bad_range; c.slow_body=slow_body;
    StreamReader r;
    int done=0;
    r.client=&c; r.ring=&ring; r.done=&done; r.nas_file=true;
    r.content_length=kSongSize; r.response=std::make_unique<StreamResponse>();
    c.response=&r.response->range;
    g_active_stream_client.store(&c);
    try { StreamReaderTask(&r); assert(false); } catch (const Finished&) {}
    assert(done==1);
    if (bad_range) {
        assert(r.state.load()==2 && c.get_count==3 && c.ranges[0]==c.ranges[1]);
        assert(r.total.load()==c.cursor && ring.underruns==0);
        return;
    }
    assert(r.state.load()==1 && r.total.load()==kSongSize);
    const int expected_requests = fault ? 4 : (slow_body ? 2 : 1);
    assert(c.sent_blocking_read==fault && c.get_count==expected_requests);
    while(ring.played<kSongSize) advance(10000);
    assert(ring.bytes.empty() && ring.underruns==0);
}
int main() {
    using namespace tab5_nas_prefetch;
    assert(PreferredRing(kRingReserve+kRingBytes-1)==0);
    assert(PreferredRing(kRingReserve+470*1024)==448*1024);
    assert(PreferredRing(kRingReserve+400*1024)==384*1024);
    assert(PreferredRing(kRingReserve+600*1024)==kLargeRingBytes);
    const size_t board_capacity = 448*1024-1;
    const auto fast = StartFor(board_capacity,15400000);
    assert(fast.bytes==kStartBytes && fast.wait_us==kStartWaitUs);
    const auto slow = StartFor(board_capacity,22300000);
    assert(slow.bytes==board_capacity-kReadBytes && slow.wait_us==kStartWaitUs+10000000);
    const auto small = StartFor(kCapacity-1,25000000);
    assert(small.bytes==kCapacity-1-kReadBytes && small.wait_us==kStartWaitUs);
    {
        DownloadPace pace;
        assert(!pace.ShouldRenew(1000000,300000,224*1024));
        assert(!pace.ShouldRenew(2000000,310000,150*1024));
        assert(!pace.ShouldRenew(10000000,406000,110*1024)); // healthy 12 KB/s
        assert(pace.ShouldRenew(19000000,452000,65*1024));   // slow, still buffered
        pace.Restart(20000000);
        assert(!pace.ShouldRenew(22000000,510000,164*1024));
        assert(!pace.ShouldRenew(31000000,520000,110*1024));
        assert(!pace.ShouldRenew(40000000,530000,60*1024));
        // The second socket in the real session never rebuilt the initial
        // cushion. It still needs protection after the repair cooldown.
        assert(!pace.ShouldRenew(51000000,640000,110*1024));
        assert(pace.ShouldRenew(60000000,682000,62*1024));
        DownloadPace cold;
        assert(!cold.ShouldRenew(1000000,50000,50000));
        assert(!cold.ShouldRenew(10000000,85000,85000));
    }
    assert(!ShouldRepair(false,2500000,30*1024));
    assert(!ShouldRepair(false,6000000,160*1024));
    assert(ShouldRepair(false,5000000,90*1024));
    assert(ShouldRepair(true,0,kCapacity));
    assert(Target(kStartBytes,96*1024)==80*1024);
    assert(NextRead(8000,8192)==4096 && NextRead(27,8192)==27);
    assert(NextRead(64000,kCapacity)==kReadBytes);
    assert(BodyReadLimitUs(64000)<BodyReadLimitUs(kCapacity));
    assert(Target(kStartBytes,kLargeRingBytes)>=kMinRunway && kMinRunway>190000);
    assert(BodyReadLimitUs(kLargeRingBytes)>BodyReadLimitUs(kRepairWater));
    {
        PlaybackReserve reserve(true);
        assert(defer_tunnel_poll.load());
        reserve.Update(151552,kLargeRingBytes,true); // measured first start on the device
        assert(defer_tunnel_poll.load());
        reserve.Update(kStartBytes,kLargeRingBytes,true);
        assert(!defer_tunnel_poll.load());
        reserve.Update(48000,96*1024,true);assert(defer_tunnel_poll.load());
        reserve.Update(80*1024,96*1024,true);assert(!defer_tunnel_poll.load());
        reserve.Update(10000,kLargeRingBytes,false);assert(!defer_tunnel_poll.load());
        reserve.Update(0,kLargeRingBytes,true);assert(defer_tunnel_poll.load());
    }
    assert(!defer_tunnel_poll.load());
    assert(!ValidResume(200,900,{true,100,999,1000},100,1000));
    assert(!ValidResume(206,800,{true,100,899,1000},100,1000));
    scenario(false,false);
    scenario(true,false);
    scenario(true,true);
    scenario(false,false,true);
}
'''
        with tempfile.TemporaryDirectory() as folder:
            cpp, binary = Path(folder) / "reader.cc", Path(folder) / "reader"
            cpp.write_text(harness)
            subprocess.run(["c++", "-std=c++17", "-O2", "-I", str(BOARD),
                            str(cpp), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=20)
