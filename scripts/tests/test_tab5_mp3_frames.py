"""Test real Layer III header layouts, split reads and loss of sync."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

BOARD = Path(__file__).resolve().parents[2] / "main/boards/qdtech/tab5"


@unittest.skipUnless(shutil.which("c++"), "C++ compiler required")
class Tab5Frames(unittest.TestCase):
    def test_frame_bounds(self):
        source = r'''
#include <cassert>
#include <vector>
#include "tab5_mp3_frames.h"
using namespace tab5_mp3;
int main() {
    uint8_t live[] = {0xff, 0xfb, 0x54, 0x00};
    uint8_t nas[] = {0xff, 0xfb, 0x70, 0x00};
    uint8_t crc[] = {0xff, 0xfa, 0x72, 0xc0};
    assert(Header(live).bytes == 192 && Header(live).rate == 48000);
    assert(Header(nas).bytes == 313 && Header(nas).bitrate == 96000);
    assert(Header(crc).bytes == 314 && Header(crc).channels == 1);
    for (auto invalid : {0x00, 0xf0, 0x7c}) {
        uint8_t header[] = {0xff, 0xfb, uint8_t(invalid), 0x00};
        assert(!Header(header).bytes);
    }
    // Includes a false sync, a fragment and a split second header.
    std::vector<uint8_t> chunk(411, 0);
    auto base = chunk.data();
    memcpy(base, live, 4);
    memcpy(base + 27, live, 4);
    memcpy(base + 219, live, 4);
    auto ptr = base;
    Framer reader;
    int left = 222;
    assert(!reader.Find(ptr, left, false).bytes && ptr == base + 27);
    Compact(base, ptr, left);
    assert(ptr == base && left == 195);
    base[left++] = 0;
    assert(reader.Find(ptr, left, false).bytes == 192);
    ptr += 192;
    left -= 192;
    assert(!reader.Find(ptr, left, false).bytes);
    left = 192;
    assert(reader.Find(ptr, left, true).bytes == 192);
    ptr += 192;
    Compact(base, ptr, 0);
    assert(ptr == base);
    left = 191;
    assert(!reader.Find(ptr, left, true).bytes);
    Framer bad;
    std::vector<uint8_t> junk(131100, 0xff);
    ptr = junk.data();
    left = int(junk.size());
    assert(!bad.Find(ptr, left, false).bytes && bad.Lost() && left == 3);
    bad.Decoded();
    assert(!bad.Lost());
}
'''
        with tempfile.TemporaryDirectory() as directory:
            exe = Path(directory) / 'frames'
            subprocess.run(['c++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-I', str(BOARD),
                            '-x', 'c++', '-', '-o', str(exe)], input=source, text=True, check=True)
            subprocess.run([str(exe)], timeout=10, check=True)
