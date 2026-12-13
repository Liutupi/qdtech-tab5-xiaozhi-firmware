"""Bounded ingestion of the public Qingting HLS audio rendition."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

BOARD = Path(__file__).resolve().parents[2] / "main/boards/qdtech/tab5"


@unittest.skipUnless(shutil.which("c++"), "C++ compiler required")
class Tab5Live(unittest.TestCase):
    def test_segment_validation(self):
        source = r'''
#include <cassert>
#include <vector>
#include "tab5_live_segments.h"
using namespace tab5_live;

int main() {
    assert(PlaylistFor("https://lhttp.qtfm.cn/live/1260/64k.mp3") ==
           "https://ls-hw.qtfm.cn/live/1260/64k.m3u8");
    assert(PlaylistFor("https://lhttp.qtfm.cn/live/../64k.mp3").empty());
    assert(PlaylistFor("https://example.com/live/1260/64k.mp3").empty());
    const std::string base="#EXTM3U\r\n#EXT-X-MEDIA-SEQUENCE:900\r\n";
    const std::string seg="#EXTINF:7.04, no desc\n//ls-hw-ot.qtfm.cn/live/1260/64k/20261213/17/1101-2-3.ts\n";
    Playlist list;
    const auto valid=base+seg+seg+seg+seg;
    assert(list.Parse(valid,"1260") && list.count==4 && list.first==900 && list.Start()==901);
    assert(!list.Parse(valid,"1259"));
    assert(!list.Parse(base+"#EXT-X-KEY:METHOD=AES-128\n"+seg,"1260"));
    assert(!list.Parse(base+"#EXTINF:7.04,\nhttps://other.example/path.ts\n","1260"));
    assert(!list.Parse(base+"#EXTINF:7.04,\n//ls-hw-ot.qtfm.cn/live/1260/64k/../a.ts","1260"));
    assert(!list.Parse(base+"#EXTINF:7.04,\na","1260"));
    assert(!list.Parse(base+std::string(kManifestBytes,'a'),"1260"));

    // One stereo ADTS frame spanning two transport packets, with an
    // adaptation field on the second packet.
    std::vector<uint8_t> ts(376);
    uint8_t pes[]={0x47,0x41,1,0x1f,0,0,1,0xc0,0,208,0x80,0x80,5,0,0,0,0,0,
                   0xff,0xf9,0x58,0x80,0x19,0x1f,0xfc};
    std::memcpy(ts.data(),pes,sizeof(pes));
    uint8_t tail[]={0x47,1,1,0x30,153,0};
    std::memcpy(ts.data()+188,tail,sizeof(tail));
    auto good=ts;
    assert(Unpack(good.data(),good.size())==200);
    auto frame=Header(good.data(),200);
    assert(frame.bytes==200 && frame.rate==24000);
    assert(!Header(good.data(),6).bytes);
    assert(!Unpack(ts.data(),375));
    for (size_t i : {0,1,3,7,12,18,19,20,22,188,191,192}) {
        auto bad=ts;
        bad[i]^=0xff;
        assert(!Unpack(bad.data(),bad.size()));
    }
}
'''
        with tempfile.TemporaryDirectory() as directory:
            exe = Path(directory) / 'segments'
            subprocess.run(['c++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', str(BOARD),
                            '-x', 'c++', '-', '-o', str(exe)], input=source, text=True, check=True)
            subprocess.run([str(exe)], timeout=10, check=True)

    def test_manifest_data_delivered_with_headers(self):
        # The HTTP client can have parsed the full body in fetch_headers().
        # Its ready flag is independent of the caller draining the cache.
        service = (BOARD / 'radio_service.cc').read_text()
        read = service[service.index('bool ReadPlaylist('):service.index('void ReadLiveSegments(')]
        source = r'''
#include <algorithm>
#include <cassert>
#include "tab5_live_segments.h"
constexpr int ESP_OK=0;
struct Cached {
    std::string body;
    bool complete=true;
    int pos=0, status=200, reads=0;
};
struct StreamReader {
    Cached* client;
    int content_length;
    const char* live_id="1260";
    bool stop=false;
};
void esp_http_client_clear_response_buffer(Cached*) {}
int esp_http_client_open(Cached*,int) {return ESP_OK;}
int64_t esp_http_client_fetch_headers(Cached* c) {return c->body.size();}
int esp_http_client_get_status_code(Cached* c) {return c->status;}
bool esp_http_client_is_complete_data_received(Cached* c) {return c->complete;}
int esp_http_client_read(Cached* c,char* dest,int cap) {
    ++c->reads;
    int n=std::min({32, cap, int(c->body.size()) - c->pos});
    if (c->complete) n=std::min(cap, int(c->body.size())-c->pos);
    std::memcpy(dest, c->body.data()+c->pos, n);
    c->pos+=n;
    c->complete=c->pos==int(c->body.size());
    return n;
}
void esp_http_client_close(Cached*) {}
''' + read + r'''
int main() {
    const std::string body="#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:9\n#EXTINF:7.04,\n"
                           "//ls-hw-ot.qtfm.cn/live/1260/64k/20261213/17/234-1-0.ts\n";
    tab5_live::Playlist list;
    uint8_t text[tab5_live::kManifestBytes]{};
    for (bool complete : {true,false}) {
        for (bool first : {true,false}) {
            for (int size : {0,int(body.size())}) {
                Cached cache{body,complete};
                StreamReader r{&cache,size};
                assert(ReadPlaylist(&r,text,first,list));
                assert(list.count==1 && list.first==9 && cache.reads>0);
            }
        }
    }
    Cached truncated{body};
    StreamReader r{&truncated,int(body.size())+1};
    assert(!ReadPlaylist(&r,text,true,list));
    truncated.status=502;
    assert(!ReadPlaylist(&r,text,false,list));
}
'''
        with tempfile.TemporaryDirectory() as directory:
            exe = Path(directory) / 'cached'
            subprocess.run(['c++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', str(BOARD),
                            '-x', 'c++', '-', '-o', str(exe)], input=source, text=True, check=True)
            subprocess.run([str(exe)], timeout=10, check=True)
