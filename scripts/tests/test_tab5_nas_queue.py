"""Run the native Tab5 NAS transport against a fake paged relay."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

BOARD = Path(__file__).resolve().parents[2] / "main/boards/qdtech/tab5"


@unittest.skipUnless(shutil.which("c++"), "C++ host compiler required")
class NasQueueTest(unittest.TestCase):
    def test_queue_keeps_its_page_and_advances_at_natural_end(self):
        header = (BOARD / "tab5_muse_inbox.h").read_text()
        model = header[header.index("enum class LibraryOp"):header.index("struct RelayConnection")]
        source = (BOARD / "tab5_native_apps.cc").read_text()
        step = source[source.index("bool Tab5NativeApps::LibraryTransportActive()"):
                      source.index("void Tab5NativeApps::PublishLibrary(")]
        tick = source[source.index("void Tab5NativeApps::TickLibrary()"):
                      source.index("void Tab5NativeApps::RefreshLibraryRows()")]
        code = r'''
#include <algorithm>
#include <cassert>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
namespace tab5_muse {
''' + model + r'''
struct Inbox {
    static Inbox& GetInstance() { static Inbox inbox; return inbox; }
    LibraryQuery query{LibraryOp::Categories};
    std::function<void(LibraryResult)> cb;
    void RequestLibrary(LibraryQuery next, std::function<void(LibraryResult)> done) {
        query = std::move(next);
        cb = std::move(done);
    }
};
}
using namespace tab5_muse;
void* lv_obj_get_child(void*, int) { return nullptr; }
class Tab5NativeApps {
public:
    struct Actions {
        std::function<bool()> nas_music, library_ended, radio_is_paused, radio_play_requested;
    } actions_;
    enum class LibraryRequest { Browse, Play, QueuePage };
    LibraryRequest library_request_ = LibraryRequest::Browse;
    LibraryQuery library_queue_query_{LibraryOp::Browse}, library_query_{LibraryOp::Categories};
    std::vector<LibraryItem> library_queue_, library_items_;
    int library_queue_index_ = -1, library_queue_total_ = 0;
    int library_next_offset_ = 0, library_next_index_ = 0, library_total_ = 0;
    bool library_busy_ = false, library_end_ = false;
    std::string library_current_id_, radio_link_state_;
    std::mutex library_mutex_;
    std::unique_ptr<LibraryResult> library_pending_;
    unsigned library_generation_ = 0;
    void *library_status_ = nullptr, *library_transport_status_ = nullptr, *library_play_button_ = nullptr;
    std::string note;
    bool active = true, ended = false;
    int plays = 0;
    Tab5NativeApps() {
        actions_.nas_music = [&] { return active; };
        actions_.library_ended = [&] { const bool e = ended; ended = false; return e; };
    }
    bool IsLibraryVisible() const { return false; }
    void SetLabelTextIfChanged(void*, const char* text) { note = text; }
    void PublishLibrary(unsigned generation, LibraryResult data) {
        if (generation == library_generation_) library_pending_ = std::make_unique<LibraryResult>(std::move(data));
    }
    void PlayQueuedLibraryItem(int index) { ++plays; library_queue_index_ = index; }
    void LoadLibrary(LibraryQuery) {}
    void RenderLibrary() {}
    void RefreshLibraryRows() {}
    bool LibraryTransportActive() const;
    void StepLibrary(int);
    void TickLibrary();
};
''' + step + tick + r'''
int main() {
    Tab5NativeApps app;
    auto& relay = Inbox::GetInstance();
    app.library_queue_query_.category = "经典粤语";
    app.library_queue_query_.artist = "歌手";
    app.library_queue_total_ = 22;
    app.library_queue_.resize(20);
    app.library_queue_index_ = 18;
    // The currently browsed collection is unrelated; the playback queue must not change.
    app.library_query_.category = "另一类";
    app.ended = true;
    app.TickLibrary();
    assert(app.plays == 1 && app.library_queue_index_ == 19);
    app.ended = true;
    app.TickLibrary();
    assert(app.library_busy_ && app.plays == 1);
    assert(relay.query.offset == 20 && relay.query.category == "经典粤语" && relay.query.artist == "歌手");
    LibraryResult second;
    second.ok = true;
    second.total = 22;
    second.items.resize(2);
    relay.cb(second);
    app.TickLibrary();
    assert(app.plays == 2 && app.library_queue_index_ == 0 && app.library_queue_query_.offset == 20);
    assert(app.library_query_.category == "另一类");
    app.StepLibrary(-1);
    assert(relay.query.offset == 0);
    app.active = false;  // user changed to a station before the queue page arrived
    relay.cb(second);
    app.TickLibrary();
    assert(app.plays == 2);
    app.active = true;
    app.library_queue_index_ = 1;
    app.ended = true;
    app.TickLibrary();
    assert(app.plays == 2 && !app.library_busy_ && app.note == "歌单已到末尾");
}
'''
        with tempfile.TemporaryDirectory() as folder:
            cpp, binary = Path(folder) / "test.cc", Path(folder) / "test"
            cpp.write_text(code)
            subprocess.run(["c++", "-std=c++17", str(cpp), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=10)
