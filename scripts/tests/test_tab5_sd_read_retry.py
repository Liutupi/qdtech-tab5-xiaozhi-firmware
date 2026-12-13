"""Exercise the real Tab5 command callback with driver and card failures."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


class SdCommandRecoveryTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("c++"), "C++ host compiler required")
    def test_only_reads_retry_and_failed_multiblock_reads_are_stopped(self):
        board = Path(__file__).resolve().parents[2] / "main/boards/qdtech/tab5"
        source = (board / "tab5_sd.cc").read_text()
        callback = source[source.index("static esp_err_t SdCardTransaction("):
                          source.index("static sdmmc_card_t* s_card")]
        harness = r'''
#include <cassert>
#include <mutex>
#include <vector>
using esp_err_t = int;
enum { ESP_OK, ESP_ERR_TIMEOUT, ESP_ERR_INVALID_CRC, OTHER };
enum { MMC_READ_BLOCK_SINGLE=17, MMC_READ_BLOCK_MULTIPLE=18, MMC_STOP_TRANSMISSION=12 };
enum { SCF_CMD_AC=1, SCF_RSP_R1B=2, SCF_WAIT_BUSY=4 };
#define ESP_LOGW(...) ((void)0)
struct sdmmc_command_t { int opcode, flags, timeout_ms, error, arg; void* data; };
struct Response { int op, host, card; };
std::vector<Response> replies;
int buffer, index_;
int sdmmc_host_do_transaction(int slot, sdmmc_command_t* cmd) {
    assert(slot==0 && size_t(index_) < replies.size());
    const auto r = replies[index_++];
    assert(cmd->opcode == r.op && cmd->error == 0);
    if (cmd->opcode == 12) {
        assert(cmd->timeout_ms == 100 && (cmd->flags & SCF_WAIT_BUSY));
    } else {
        assert(cmd->arg == 91 && cmd->data == &buffer);
        cmd->arg = 0; // A repeated request must restore the original descriptor.
    }
    cmd->error = r.card;
    return r.host;
}
''' + callback + r'''
void check(std::vector<Response> seq, int host, int card) {
    replies = seq; index_ = 0;
    sdmmc_command_t cmd{seq[0].op,0,100,0,91,&buffer};
    assert(SdCardTransaction(0,&cmd) == host && cmd.error == card);
    assert(size_t(index_) == seq.size());
}
int main() {
    for (int fault : {ESP_ERR_TIMEOUT, ESP_ERR_INVALID_CRC}) {
        for (bool on_host : {true,false}) {
            const int h = on_host ? fault : ESP_OK, c = on_host ? ESP_OK : fault;
            check({{17,h,c},{17,0,0}},0,0);
            check({{17,h,c},{17,h,c}},h,c);
            check({{18,h,c},{12,0,0},{18,0,0}},0,0);
            check({{18,h,c},{12,0,0},{18,h,c},{12,0,0}},h,c);
            check({{18,h,c},{12,0,OTHER}},h,c);
            check({{18,h,c},{12,OTHER,0}},h,c);
            for (int op : {24,25,13}) check({{op,h,c}},h,c);
        }
    }
    for (int op : {17,18,24,25,13}) {
        check({{op,0,0}},0,0);
        check({{op,OTHER,0}},OTHER,0);
        check({{op,0,OTHER}},0,OTHER);
    }
}
'''
        with tempfile.TemporaryDirectory() as directory:
            cpp = Path(directory) / "commands.cc"
            binary = cpp.with_suffix("")
            cpp.write_text(harness)
            subprocess.run(["c++", "-std=c++17", "-Wall", "-Werror", str(cpp), "-o",
                            str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=10)
