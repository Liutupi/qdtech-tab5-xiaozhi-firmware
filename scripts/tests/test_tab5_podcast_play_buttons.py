"""Exercise the real Muse page handlers and delayed episode-audio updates."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

BOARD = Path(__file__).resolve().parents[2] / "main/boards/qdtech/tab5"


def method(source, name):
    start = source.index("void Tab5PodcastPage::" + name + "(")
    opening = source.index("{", start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


@unittest.skipUnless(shutil.which("c++"), "C++ compiler required")
class PodcastPlayButtonsTests(unittest.TestCase):
    def test_nas_transport_preserves_studio_lyrics_and_restores_program_buttons(self):
        source = (BOARD / "tab5_podcast_page.cc").read_text()
        app = (BOARD / "tab5_native_apps.cc").read_text()
        shortcut = app[app.index('button("NABO 电台"'):app.index('button("返回", 1130')]
        self.assertIn("OpenPodcast()", shortcut)
        self.assertNotIn("OpenRadio", shortcut)
        harness = r'''
#include <array>
#include <cassert>
#include <string>
struct lv_obj_t { bool hidden = false; std::string text; };
constexpr int LV_OBJ_FLAG_HIDDEN=1, LV_ANIM_OFF=0;
constexpr unsigned kAmber=1, kText=2;
unsigned lv_color_hex(unsigned c) { return c; }
void lv_obj_set_style_text_color(lv_obj_t*, unsigned, int) {}
void lv_obj_scroll_to_y(lv_obj_t*, int, int) {}
void lv_obj_add_flag(lv_obj_t* obj,int) { obj->hidden = true; }
void lv_obj_remove_flag(lv_obj_t* obj,int) { obj->hidden = false; }
void lv_label_set_text(lv_obj_t* obj,const char* text) { obj->text = text; }
const char* lv_label_get_text(lv_obj_t* obj) { return obj->text.c_str(); }
struct Tab5PodcastPage {
    lv_obj_t back, play, songs, prev, pause, next, title, meta, hero;
    lv_obj_t* back_label_ = &back;
    lv_obj_t *play_button_ = &play, *songs_button_ = &songs;
    lv_obj_t *title_ = &title, *meta_ = &meta, *hero_ = &hero;
    std::array<lv_obj_t*, 3> nas_buttons_{&prev, &pause, &next};
    bool nas_transport_ = false, song_trial_ = true;
    int transport_mode_ = 7, hero_mode_ = -1;
    enum class PlaybackKind { Podcast };
    PlaybackKind playback_kind_ = PlaybackKind::Podcast;
    std::string now_title_ = "晴天", now_artist_ = "周杰伦", now_line_ = "当前歌词";
    std::string episode_title_ = "本期节目", episode_detail_ = "节目说明";
    int updates = 0;
    void UpdateTransport() { ++updates; }
    void UpdateHero();
    void SetNasTransport(bool);
};
''' + method(source, "SetNasTransport") + method(source, "UpdateHero") + r'''
int main() {
    Tab5PodcastPage page;
    page.SetNasTransport(true);
    assert(page.play.hidden && page.songs.hidden);
    assert(!page.prev.hidden && !page.pause.hidden && !page.next.hidden);
    assert(page.title.text == "当前歌词" && page.meta.text == "NAS 歌曲库 · 晴天 · 周杰伦");
    assert(page.back.text == "返回歌库" && page.updates == 1);
    page.SetNasTransport(true);
    assert(page.updates == 1);
    page.SetNasTransport(false);
    assert(!page.play.hidden && !page.songs.hidden);
    assert(page.prev.hidden && page.pause.hidden && page.next.hidden);
    assert(page.title.text == "本期节目" && page.back.text == "返回应用");
}
'''
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            cpp, binary = root / "test.cc", root / "test"
            cpp.write_text(harness)
            subprocess.run(["c++", "-std=c++17", str(cpp), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=10)

    def test_buttons_keep_narration_and_recommended_tracks_separate(self):
        source = (BOARD / "tab5_podcast_page.cc").read_text()
        handlers = "\n".join(method(source, name) for name in
                             ["PlaySelected", "PlaySongs", "PlayTrack", "UpdatePlayLabels", "Refresh", "UpdateRefresh"])
        harness = r'''
#include <algorithm>
#include <cassert>
#include <functional>
#include <string>
#include "tab5_podcast_model.h"
struct lv_obj_t { std::string text; };
void lv_label_set_text(lv_obj_t* obj, const char* text) { obj->text = text; }
constexpr unsigned kMuted=1, kError=2, kAmber=3;
unsigned lv_tick_get() { return 100; }
struct Tab5PodcastPage {
  struct Callbacks {
    std::function<bool(const std::string&,const std::string&)> play_url;
    std::function<bool(int,int,int)> play_track;
    std::function<void()> stop;
    std::function<void()> pause_resume;
    std::function<uint32_t()> refresh;
    std::function<tab5_podcast::RefreshProgress()> refresh_progress;
  } callbacks_;
  enum class PlaybackKind {None, Podcast, Songs, Favorites};
  PlaybackKind playback_kind_=PlaybackKind::None;
  int playback_episode_id_=0, selected_id_=3, pane_=0;
  bool playing_=false, paused_=false, requested_=false;
  tab5_podcast::SharedEpisodes episodes_;
  lv_obj_t podcast_label, songs_label;
  lv_obj_t *play_label_=&podcast_label, *songs_label_=&songs_label;
  lv_obj_t refresh_label;
  lv_obj_t* refresh_label_=&refresh_label;
  unsigned refresh_request_id_=0,refresh_started_=0;
  tab5_podcast::RefreshState refresh_state_=tab5_podcast::RefreshState::Complete;
  void SetEpisodes(tab5_podcast::SharedEpisodes eps) {episodes_=eps;}
  std::string status, now_title_, now_artist_, now_line_;
  void UpdateTransport() {}
  void UpdateHero() {}
  void PlayFavorite(size_t) {}
  const tab5_podcast::EpisodeList& List() const {return *episodes_;}
  void SetStatus(const char* text,unsigned) {status=text;}
  void Refresh(bool entering=false); void UpdateRefresh();
  void PlaySelected(); void PlaySongs(); void PlayTrack(size_t); void UpdatePlayLabels();
};
'''
        harness += handlers + r'''
int main() {
  auto list=tab5_podcast::MakeEpisodes();
  tab5_podcast::Episode episode; episode.id=3;episode.title="本期节目";
  episode.script="完整节目稿\n没有音频时不能把歌曲当播客";
  episode.tracks={{"曲一","歌手一"},{"曲二","歌手二"}};
  list->push_back(episode);
  Tab5PodcastPage page;page.episodes_=list;
  int urls=0,tracks=0,stops=0,index=-1;
  page.callbacks_.play_url=[&](const auto& url,const auto& title){
    assert(url=="https://relay.example/episode.mp3" && title=="本期节目");++urls;return true;};
  page.callbacks_.play_track=[&](int id,int i,int count){
    assert(id==3 && count==2);++tracks;index=i;return true;};
  page.callbacks_.pause_resume=[&]{++stops;};
  int refreshes=0;
  using State=tab5_podcast::RefreshState;
  tab5_podcast::RefreshProgress state{0,State::Queued,list};
  page.callbacks_.refresh=[&]{state.state=State::Queued;return state.request_id=++refreshes;};
  page.callbacks_.refresh_progress=[&]{return state;};
  page.Refresh(); page.Refresh();
  assert(refreshes==1 && page.refresh_label.text=="等待刷新");
  state.state=State::Fetching;page.UpdateRefresh();
  assert(page.refresh_label.text=="刷新中…");
  state.state=State::Retrying;page.UpdateRefresh();
  assert(page.refresh_request_id_==1 && page.refresh_label.text=="自动重试中");
  state.state=State::Complete;page.UpdateRefresh();
  assert(page.refresh_request_id_==0 && page.refresh_label.text=="刷新完成");
  page.Refresh();page.Refresh(true);
  assert(refreshes==3 && page.refresh_request_id_==3);
  state.request_id=2;state.state=State::Complete;page.UpdateRefresh();
  assert(page.refresh_request_id_==3 && page.refresh_label.text=="等待刷新");
  state.request_id=3;state.state=State::WaitingForMemory;page.UpdateRefresh();
  assert(page.refresh_label.text=="等待可用内存");
  page.playing_=true;page.status="播放中";
  state.state=State::WaitingForPlayback;page.UpdateRefresh();
  assert(page.refresh_label.text=="播放后刷新" && page.status=="播放中");
  state.state=State::Complete;page.UpdateRefresh();
  assert(page.status=="播放中" && page.refresh_request_id_==0);page.playing_=false;

  page.PlaySelected();
  assert(urls==0 && tracks==0 && page.status.find("尚未上传")!=std::string::npos);
  page.PlaySongs(); assert(tracks==1 && index==0 && urls==0);
  auto updated=tab5_podcast::MakeEpisodes();*updated=*list;
  assert(tab5_podcast::SameEpisodes(*list,*updated));
  (*updated)[0].audio_url="https://relay.example/episode.mp3";
  assert(!tab5_podcast::SameEpisodes(*list,*updated));
  assert((*list)[0].audio_url.empty() && (*updated)[0].tracks.size()==2);
  page.episodes_=updated;
  page.PlaySelected();assert(urls==1 && tracks==1);
  page.playing_=true;page.UpdatePlayLabels();
  assert(page.podcast_label.text=="暂停播客" && page.songs_label.text=="播放推荐歌曲");
  page.PlaySelected();assert(stops==1 && urls==1);
  page.playing_=false;page.requested_=true;page.paused_=true;page.UpdatePlayLabels();
  assert(page.podcast_label.text=="继续播客");
  page.PlaySelected();assert(stops==2 && urls==1);
  page.paused_=false;page.UpdatePlayLabels();
  // A second tap while a Range reconnect is still buffering toggles pause;
  // it must not submit a new play_url that would start at the beginning.
  page.PlaySelected();assert(stops==3 && urls==1);
  stops=1;page.playing_=true;page.requested_=false;
  page.PlaySongs();assert(stops==1 && tracks==2 && index==0);
  assert(page.podcast_label.text=="播放播客" && page.songs_label.text=="暂停推荐歌曲");
  page.PlaySongs();assert(stops==2 && tracks==2);
  page.PlaySelected();assert(urls==2 && tracks==2 && stops==2);
  page.PlayTrack(1);assert(tracks==3 && index==1);
  page.PlayTrack(2);assert(tracks==3);
  page.playing_=false;page.UpdatePlayLabels();
  assert(page.podcast_label.text=="播放播客" && page.songs_label.text=="播放推荐歌曲");
  updated=tab5_podcast::MakeEpisodes();*updated=*list;
  (*updated)[0].tracks[1].artist="更正歌手";
  assert(!tab5_podcast::SameEpisodes(*list,*updated));
}
'''
        with tempfile.TemporaryDirectory() as directory:
            cpp = Path(directory) / "buttons.cc"
            executable = Path(directory) / "buttons"
            cpp.write_text(harness)
            subprocess.run(["c++", "-std=c++17", "-I", str(BOARD), str(cpp),
                            "-o", str(executable)], check=True, capture_output=True, text=True)
            subprocess.run([str(executable)], check=True, capture_output=True, text=True)
