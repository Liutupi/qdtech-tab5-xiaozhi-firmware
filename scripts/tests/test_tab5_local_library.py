"""Exercise the firmware's NAS query and response handling against contract fixtures."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
BOARD = ROOT / "main/boards/qdtech/tab5"
CJSON = ROOT / "managed_components/espressif__cjson/cJSON"


@unittest.skipUnless(shutil.which("c++") and shutil.which("cc") and CJSON.exists(),
                     "Host compilers and cJSON required")
class LocalLibraryTest(unittest.TestCase):
    def test_transport_contract(self):
        header = (BOARD / "tab5_muse_inbox.h").read_text()
        model = header[header.index("enum class LibraryOp"):header.index("struct RelayConnection")]
        source = (BOARD / "tab5_muse_inbox.cc").read_text()
        escape = source[source.index("std::string SongQueryEscape("):
                        source.index("}  // namespace", source.index("std::string SongQueryEscape("))]
        worker = source[source.index("void Inbox::ServeLibraryRequest()"):
                        source.index("void Inbox::ServeTrackRequest()")]
        harness = r'''
#include <algorithm>
#include <cassert>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>
#include "cJSON.h"
''' + model + escape + r'''
struct Inbox {
    struct { std::string host = "relay.test:8787"; std::string url; } snapshot_;
    std::mutex mutex_;
    LibraryQuery library_query_{LibraryOp::Categories};
    LibraryQuery library_lyrics_query_{LibraryOp::Lyrics};
    std::function<void(LibraryResult)> library_callback_, library_lyrics_callback_;
    using LibraryCallback = std::function<void(LibraryResult)>;
    void ServeLibraryRequest();
    LibraryResult FetchLibrary(const LibraryQuery&, std::string, const std::string&);
};
static std::string request, response;
static int status;
std::string HttpGet(const std::string& url, int* result, size_t max, int timeout, bool fresh) {
    request = url;
    *result = status;
    assert(max == 32 * 1024 && timeout == 5000 && fresh);
    return response;
}
std::string JsonString(const cJSON* data, const char* key) {
    const auto* value = cJSON_GetObjectItem(data, key);
    return cJSON_IsString(value) ? value->valuestring : "";
}
''' + worker + r'''
int main() {
    Inbox inbox;
    auto run = [&](const LibraryQuery& q, int http, std::string body) {
        inbox.library_query_ = q;
        status = http;
        response = std::move(body);
        bool called = false;
        LibraryResult result;
        inbox.library_callback_ = [&](LibraryResult r) { called = true; result = std::move(r); };
        inbox.ServeLibraryRequest();
        assert(called);
        return result;
    };
    auto categories = run({LibraryOp::Categories}, 200,
        R"({"ok":true,"categories":[{"name":"经典","count":3}]})");
    assert(categories.ok && categories.items[0].count == 3);
    assert(request == "http://relay.test:8787/tab5/local/categories");
    inbox.snapshot_.url = "https://relay.test/inbox/test-token";
    LibraryQuery browse{LibraryOp::Browse};
    browse.category = "粤语 & 流行";
    browse.artist = "A+B";
    browse.album = "X/Y";
    browse.offset = 20;
    auto page = run(browse, 200,
      R"({"ok":true,"offset":20,"total":25,"items":[{"local_id":"id-a","title":"歌","version":"Live"}]})");
    assert(page.ok && page.items.size() == 1 && page.total == 25 && page.items[0].version == "Live");
    assert(request == "https://relay.test/local/test-token/browse?offset=20&limit=20"
                      "&category=%E7%B2%A4%E8%AF%AD%20%26%20%E6%B5%81%E8%A1%8C"
                      "&artist=A%2BB&album=X%2FY");
    assert(!run(browse, 200, R"({"ok":true,"offset":0,"items":[]})").ok);
    LibraryQuery search{LibraryOp::Search};
    search.title = "晴天";
    auto matches = run(search, 200, R"({"ok":true,"count":2,"items":[
        {"local_id":"a","title":"晴天","version":"Live"},
        {"local_id":"b","title":"晴天","version":"录音室"}]})");
    assert(matches.ok && matches.items.size() == 2 && matches.items[0].id != matches.items[1].id);
    assert(request.find("/search?title=%E6%99%B4%E5%A4%A9") != std::string::npos);
    LibraryQuery resolve{LibraryOp::Resolve};
    resolve.id = "a";
    auto ambiguous = run(resolve, 409, R"({"code":"local_ambiguous","count":2})");
    assert(!ambiguous.ok && ambiguous.status == 409 && ambiguous.code == "local_ambiguous");
    assert(run(resolve, 409, "").code == "local_ambiguous");
    assert(request.find("/resolve?local_id=a") != std::string::npos);
    assert(!run(resolve, 200, R"({"ok":true,"local_id":"b","title":"晴天","url":"https://host/a"})").ok);
    assert(!run(resolve, 200, R"({"ok":true,"local_id":"a","title":"晴天","url":"file:///a"})").ok);
    assert(run(resolve, 200, R"({"ok":true,"local_id":"a","title":"晴天","url":"https://host/a"})").ok);
    LibraryQuery lyrics{LibraryOp::Lyrics};
    lyrics.id = "a";
    auto missing = run(lyrics, 200, R"({"ok":true,"local_id":"a","has_lyrics":false,"lrc":""})");
    assert(missing.ok && missing.lrc.empty());
    auto present = run(lyrics, 200,
        R"({"ok":true,"local_id":"a","has_lyrics":true,"lrc":"[00:01.25]第一句\n[00:08]第二句"})");
    assert(present.ok && present.lrc == "[00:01.25]第一句\n[00:08]第二句");
    assert(!run(lyrics, 200, R"({"ok":true,"local_id":"b","has_lyrics":true,"lrc":"x"})").ok);
}
'''
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            cpp, obj, binary = root / "library.cc", root / "cjson.o", root / "library"
            cpp.write_text(harness)
            subprocess.run(["cc", "-c", str(CJSON / "cJSON.c"), "-o", str(obj)], check=True)
            subprocess.run(["c++", "-std=c++17", "-I", str(CJSON), str(cpp), str(obj),
                            "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=10)
