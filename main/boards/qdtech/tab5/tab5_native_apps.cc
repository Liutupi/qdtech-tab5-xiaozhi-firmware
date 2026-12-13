#include "tab5_native_apps.h"
#include "tab5_song_favorites.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

#include "application.h"
#include "display/lvgl_display/lvgl_font.h"
#include "display/lvgl_display/lvgl_theme.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "usb_gamepad_host.h"
#include "tab5_nes_video.h"
#include "tab5_page_fade.h"
#include "tab5_ui_motion.h"
#include "misc/cache/instance/lv_image_cache.h"

LV_FONT_DECLARE(qd_font_lxgw_28);
LV_FONT_DECLARE(qd_font_lxgw_36);
LV_FONT_DECLARE(qd_font_cjk_28);

namespace {
std::shared_ptr<LvglFont> MusicTextFontOwner() {
    auto* theme = LvglThemeManager::GetInstance().GetTheme("dark");
    if (theme) {
        auto font = theme->GetTextFont();
        if (font && font->font())
            return font;
    }
    return nullptr;
}

const lv_font_t* MusicTextFont() {
    auto owner = MusicTextFontOwner();
    return owner ? owner->font() : &qd_font_cjk_28;
}
}  // namespace

lv_obj_t* Tab5NativeApps::Card(lv_obj_t* parent, int x, int y, int width, int height, uint32_t fill,
                               uint32_t border, int radius) {
    auto* object = lv_obj_create(parent);
    lv_obj_set_pos(object, x, y);
    lv_obj_set_size(object, width, height);
    lv_obj_set_style_radius(object, radius, 0);
    lv_obj_set_style_bg_color(object, lv_color_hex(fill), 0);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(object, lv_color_hex(border), 0);
    lv_obj_set_style_border_width(object, 1, 0);
    lv_obj_set_style_pad_all(object, 0, 0);
    lv_obj_clear_flag(object, LV_OBJ_FLAG_SCROLLABLE);
    return object;
}

lv_obj_t* Tab5NativeApps::Label(lv_obj_t* parent, const char* text, const lv_font_t* font,
                                uint32_t color, int x, int y, int width) {
    auto* label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_pos(label, x, y);
    lv_obj_set_width(label, width);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    return label;
}

lv_obj_t* Tab5NativeApps::Button(lv_obj_t* parent, const char* text, int x, int y,
                                 int width, int height, void (*callback)(lv_event_t*),
                                 void* user_data) {
    auto* button = lv_button_create(parent);
    lv_obj_set_pos(button, x, y);
    lv_obj_set_size(button, width, height);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x254c66), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x39718b), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(button, lv_color_hex(0x3f7590), 0);
    lv_obj_set_style_border_width(button, 1, 0);
    lv_obj_set_style_radius(button, 18, 0);
    lv_obj_set_style_shadow_width(button, 0, 0);
    tab5_ui::AddPressFeel(button);
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, user_data);
    auto* label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, &qd_font_lxgw_28, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(0xf1f8fc), 0);
    lv_obj_center(label);
    return button;
}

void Tab5NativeApps::SetLabelTextIfChanged(lv_obj_t* label, const char* text) {
    if (!label)
        return;
    const char* next = text ? text : "";
    const char* current = lv_label_get_text(label);
    if (!current || std::strcmp(current, next) != 0)
        lv_label_set_text(label, next);
}

void Tab5NativeApps::Schedule(std::function<void()> action) {
    if (action) Application::GetInstance().Schedule(std::move(action));
}

Tab5NativeApps::Tab5NativeApps(lv_obj_t* screen) {
    root_ = Card(screen, 0, 0, 1280, 720, 0x0d1b2b, 0x0d1b2b, 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    home_page_ = Card(root_, 0, 0, 1280, 720, 0x0d1b2b, 0x0d1b2b, 0);
    settings_page_ = Card(root_, 0, 0, 1280, 720, 0x0d1b2b, 0x0d1b2b, 0);
    radio_page_ = Card(root_, 0, 0, 1280, 720, 0x0d1b2b, 0x0d1b2b, 0);
    game_page_ = Card(root_, 0, 0, 1280, 720, 0x0d1b2b, 0x0d1b2b, 0);
    muse_page_ = Card(root_, 0, 0, 1280, 720, 0x0d1b2b, 0x0d1b2b, 0);
    for (auto* page : {home_page_, settings_page_, radio_page_, game_page_, muse_page_})
        lv_obj_set_style_border_width(page, 0, 0);
    BuildHome();
    BuildSettings();
    BuildRadio();
    BuildGame();
    BuildMuse();
    lv_obj_add_flag(muse_page_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(settings_page_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(radio_page_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(game_page_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_CLICKABLE);
}

void Tab5NativeApps::SetActions(Actions actions) {
    actions_ = std::move(actions);
}

void Tab5NativeApps::Show(lv_obj_t* page) {
    if (page != library_page_)
        library_version_picked_ = {};
    if (page && IsVisible() && !lv_obj_has_flag(page, LV_OBJ_FLAG_HIDDEN)) {
        game_page_visible_.store(page == game_page_, std::memory_order_release);
        return;
    }
    game_page_visible_.store(false, std::memory_order_release);
    for (auto* candidate : {home_page_, settings_page_, radio_page_, game_page_, muse_page_,
                            library_page_, icu_page_ ? icu_page_->object() : nullptr}) {
        if (!candidate) continue;
        lv_obj_add_flag(candidate, LV_OBJ_FLAG_HIDDEN);
    }
    if (ir_page_) ir_page_->Hide();
    if (mijia_page_) mijia_page_->Hide();
    if (podcast_page_) podcast_page_->Hide();
    if (library_page_ && page != library_page_)
        lv_obj_add_flag(library_page_, LV_OBJ_FLAG_HIDDEN);
    if (page) {
        lv_obj_remove_flag(page, LV_OBJ_FLAG_HIDDEN);
        // Keep the panel clickable so taps don't fall through to the
        // workbench chat button underneath (that caused flash + dead UI).
        lv_obj_add_flag(page, LV_OBJ_FLAG_CLICKABLE);
    }
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_CLICKABLE);
    game_page_visible_.store(page == game_page_, std::memory_order_release);
    AnimateEnter(page);
}

void Tab5NativeApps::AnimateEnter(lv_obj_t* page) {
    if (!page || page == current_page_)
        return;
    current_page_ = page;
    // The game page hands the panel to emulator video; keep it still.
    if (page != game_page_)
        tab5_ui::PageFade::Get().Start();
}

void Tab5NativeApps::OpenApps() { Show(home_page_); }

void Tab5NativeApps::OpenMuseBoard(int board) {
    nabo_page_->SelectBoard(Tab5NaboPushPage::Board(board));
    OpenMuse();
}

void Tab5NativeApps::OpenMuse() {
    Show(muse_page_);
    // Every label is rebuilt now, so the theme font may change underneath it here; the
    // previous owner stays alive until the old labels are gone.
    auto previous_font_owner = std::move(nabo_font_owner_);
    nabo_font_owner_ = MusicTextFontOwner();
    nabo_page_->SetData(tab5_nabo::Store::GetInstance().Get());
    nabo_page_->Show();
    UpdateNaboEntry();
}

void Tab5NativeApps::OpenSettings() {
    Show(settings_page_);
    RefreshSettings();
}

void Tab5NativeApps::OpenNes() {
    Show(game_page_);
    ShowGameSelect();
    Schedule(actions_.start_nes);
    Schedule(actions_.nes_status);
}

void Tab5NativeApps::OpenHomeHub() {
    game_page_visible_.store(false, std::memory_order_release);
    if (!mijia_page_)
        mijia_page_ = std::make_unique<Tab5HomePage>(root_, [this] { OpenApps(); }, [this] { OpenIr(); });
    for (auto* candidate : {home_page_, settings_page_, radio_page_, game_page_, muse_page_,
                           icu_page_ ? icu_page_->object() : nullptr}) {
        if (!candidate) continue;
        lv_obj_add_flag(candidate, LV_OBJ_FLAG_HIDDEN);
    }
    if (podcast_page_) podcast_page_->Hide();
    if (ir_page_) ir_page_->Hide();
    if (library_page_)
        lv_obj_add_flag(library_page_, LV_OBJ_FLAG_HIDDEN);
    mijia_page_->Show();
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_CLICKABLE);
    AnimateEnter(mijia_page_->object());
}

void Tab5NativeApps::SetHomeStatus(const tab5_home::Status& status) {
    if (mijia_page_ && mijia_page_->IsVisible())
        mijia_page_->SetStatus(status);
}

void Tab5NativeApps::OpenIr() {
    game_page_visible_.store(false, std::memory_order_release);
    if (!ir_page_)
        ir_page_ = std::make_unique<Tab5IrRemotePage>(root_, [this] { OpenHomeHub(); });
    for (auto* candidate : {home_page_, settings_page_, radio_page_, game_page_, muse_page_,
                           icu_page_ ? icu_page_->object() : nullptr}) {
        if (!candidate) continue;
        lv_obj_add_flag(candidate, LV_OBJ_FLAG_HIDDEN);
    }
    if (podcast_page_) podcast_page_->Hide();
    if (mijia_page_) mijia_page_->Hide();
    if (library_page_)
        lv_obj_add_flag(library_page_, LV_OBJ_FLAG_HIDDEN);
    ir_page_->Show();
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_CLICKABLE);
    AnimateEnter(ir_page_->object());
}

void Tab5NativeApps::OpenPodcast() {
    if (!podcast_page_) {
        Tab5PodcastPage::Callbacks callbacks;
        callbacks.back = [this] {
            if (LibraryTransportActive())
                OpenLibrary();
            else
                OpenApps();
        };
        callbacks.refresh = [] { return tab5_muse::Inbox::GetInstance().RequestPodcastRefresh(); };
        callbacks.refresh_progress = [] {
            return tab5_muse::Inbox::GetInstance().PodcastRefreshProgress();
        };
        callbacks.play_url = [this](const std::string& url, const std::string& title) {
            return actions_.podcast_play_url ? actions_.podcast_play_url(url, title) : false;
        };
        callbacks.play_track = [this](int episode, int index, int count) {
            return actions_.podcast_play ? actions_.podcast_play(episode, index, count) : false;
        };
        callbacks.play_favorite = [this](const std::string& title, const std::string& artist,
                                         const std::string& id) {
            return actions_.podcast_favorite_play &&
                   actions_.podcast_favorite_play(title, artist, id);
        };
        auto* favorites = Tab5SongFavorites::Get();
        callbacks.favorites = [favorites] {
            return favorites ? favorites->Current() : nabo_song_favorites::Snapshot{};
        };
        callbacks.toggle_favorite = [favorites](const nabo_song_favorites::Track& song) {
            return favorites ? favorites->Toggle(song) : nabo_song_favorites::Change::Unavailable;
        };
        callbacks.stop = [this] { Schedule(actions_.radio_stop); };
        callbacks.pause_resume = [this] { Schedule(actions_.radio_play_pause); };
        callbacks.step_nas = [this](int delta) { StepLibrary(delta); };
        callbacks.toggle_nas = [this] { ToggleLibraryPlayback(); };
        callbacks.playback_position = [this](std::string_view url) {
            return actions_.podcast_position ? actions_.podcast_position(url)
                                             : tab5_playback::Position{};
        };
        callbacks.text_font = [] { return MusicTextFontOwner(); };
        podcast_page_ = std::make_unique<Tab5PodcastPage>(root_, std::move(callbacks));
        podcast_page_->SetEpisodes(podcast_episodes_);
    }
    Show(nullptr);
    podcast_page_->SetNasTransport(LibraryTransportActive());
    podcast_page_->SetPlayback(radio_playing_, radio_station_name_.c_str(), radio_paused_,
                               actions_.radio_play_requested && actions_.radio_play_requested());
    podcast_page_->Show();
    podcast_page_->SetSongTrial(podcast_song_trial_);
    podcast_page_->SetNowPlaying(podcast_now_title_.c_str(), podcast_now_artist_.c_str(),
                                 podcast_now_line_.c_str());
    if (radio_stage_) {
        radio_stage_->Attach(podcast_page_->object(), 24, 68);
        radio_stage_->SetKnob(0);
        radio_stage_->Open(lv_tick_get());
    }
    AnimateEnter(podcast_page_->object());
    podcast_page_->Refresh(true);
}

void Tab5NativeApps::UpdatePodcastEntry() {
    if (!podcast_entry_detail_ || !podcast_entry_label_)
        return;
    if (!podcast_episodes_ || podcast_episodes_->empty()) {
        SetLabelTextIfChanged(podcast_entry_detail_, "每日音乐电台");
        SetLabelTextIfChanged(podcast_entry_label_, "等待今日节目");
        return;
    }
    const auto& latest = podcast_episodes_->front();
    const std::string title = tab5_podcast::DisplayText(latest.title);
    SetLabelTextIfChanged(podcast_entry_detail_, title.c_str());
    char text[64];
    std::snprintf(text, sizeof(text), "收听 · %u 首歌", unsigned(latest.tracks.size()));
    SetLabelTextIfChanged(podcast_entry_label_, text);
}

void Tab5NativeApps::Tick() {
    TickRadio();
    if (library_page_)
        TickLibrary();
    if (podcast_page_ && IsVisible()) {
        podcast_page_->SetNasTransport(LibraryTransportActive());
        podcast_page_->Tick();
    }
    if (IsRadioVisible() && music_font_ != MusicTextFont())
        SyncRadioTextFont();
    // If the emulator could not publish its first fallback frame while LVGL
    // was busy, the next UI tick still makes the failure visible.
    if (game_fallback_error_.load() && IsVisible() && game_page_ &&
        !lv_obj_has_flag(game_page_, LV_OBJ_FLAG_HIDDEN))
        SetLabelTextIfChanged(game_status_, "画面内存不足，游戏已停止");
    // Gamepad-only UI: poll the pad on the game page.
    if (IsVisible() && game_page_ && !lv_obj_has_flag(game_page_, LV_OBJ_FLAG_HIDDEN)) {
        static uint8_t last_pad = 0;
        const uint8_t pad = UsbGamepadNesMask();
        if (game_pad_resync_) {
            // Back from a game (LVGL was paused): buttons still held from the
            // exit combo must not count as fresh presses (Start would restart
            // the ROM, Select would leave the page).
            game_pad_resync_ = false;
            last_pad = pad;
        }
        const uint8_t pressed = static_cast<uint8_t>(pad & ~last_pad);
        last_pad = pad;
        const bool playing = game_playing_ui_.load();
        if (!playing) {
            // ROM list mode — D-pad selects, A starts, Left/Right switch FC / MD.
            if (pressed & (kNesBtnLeft | kNesBtnRight))
                SetGameMode(!game_md_mode_);
            if (game_md_mode_) {
                const int count = GameListCount();
                if ((pressed & kNesBtnUp) && count > 0)
                    md_selected_ = (md_selected_ + count - 1) % count;
                if ((pressed & kNesBtnDown) && count > 0)
                    md_selected_ = (md_selected_ + 1) % count;
                if (pressed & (kNesBtnA | kNesBtnStart))
                    LaunchMdGame();
            } else {
                if (pressed & kNesBtnUp) Schedule(actions_.nes_previous);
                if (pressed & kNesBtnDown) Schedule(actions_.nes_next);
                if (pressed & (kNesBtnA | kNesBtnStart)) {
                    Schedule(actions_.nes_play_pause);
                    ShowGamePlay();
                }
            }
            // The list changes only when the scanner or selection changes.
            if (GameListCount() != game_list_count_ || GameListIndex() != game_list_index_)
                RefreshGameRoms();
        }
        constexpr uint8_t kExitCombo = kNesBtnSelect | kNesBtnStart;
        const bool exit_pressed = playing ? ((pad & kExitCombo) == kExitCombo && (pressed & kExitCombo))
                                          : (pressed & kNesBtnSelect) != 0;
        if (exit_pressed)
            ExitGame(playing);
    }
}

void Tab5NativeApps::OpenIcu(int mode, const std::string& external_result, bool result_ok) {
    if (!icu_page_) {
        icu_page_ = std::make_unique<Tab5IcuPage>(root_, [this] { OpenApps(); });
        // Start hidden like every other page: Show() skips pages that already look visible,
        // and a visible new page left the app home shown underneath, so 返回应用 did nothing.
        lv_obj_add_flag(icu_page_->object(), LV_OBJ_FLAG_HIDDEN);
    }
    Show(icu_page_->object());
    icu_page_->Open(mode, external_result, result_ok);
}

void Tab5NativeApps::Close() {
    game_page_visible_.store(false, std::memory_order_release);
    if (IsVisible() && current_page_ != game_page_)
        tab5_ui::PageFade::Get().Start();
    current_page_ = nullptr;
    if (mijia_page_) mijia_page_->Hide();  // stops the fast device poll
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
}

bool Tab5NativeApps::IsVisible() const {
    return root_ && !lv_obj_has_flag(root_, LV_OBJ_FLAG_HIDDEN);
}

bool Tab5NativeApps::IsRadioVisible() const {
    return IsVisible() && !lv_obj_has_flag(radio_page_, LV_OBJ_FLAG_HIDDEN);
}

bool Tab5NativeApps::IsPodcastVisible() const {
    return IsVisible() && podcast_page_ && podcast_page_->IsVisible();
}

void Tab5NativeApps::SetPodcastSongTrial(bool trial) {
    podcast_song_trial_ = trial;
    if (podcast_page_)
        podcast_page_->SetSongTrial(trial);
}

void Tab5NativeApps::SetPodcastNowPlaying(const char* title, const char* artist,
                                          const char* line) {
    podcast_now_title_ = title ? title : "";
    podcast_now_artist_ = artist ? artist : "";
    podcast_now_line_ = line ? line : "";
    if (podcast_page_)
        podcast_page_->SetNowPlaying(podcast_now_title_.c_str(), podcast_now_artist_.c_str(),
                                     podcast_now_line_.c_str());
}

bool Tab5NativeApps::IsSettingsVisible() const {
    return IsVisible() && !lv_obj_has_flag(settings_page_, LV_OBJ_FLAG_HIDDEN);
}

void Tab5NativeApps::BuildHome() {
    Label(home_page_, "土皮助手", &qd_font_lxgw_36, 0xf5f9fd, 52, 27, 450);
    Label(home_page_, "应用与设置", &qd_font_lxgw_28, 0x9bb7ca, 54, 76, 500);
    Button(
        home_page_, "返回 Nabo", 1016, 34, 216, 60,
        [](lv_event_t* event) {
            static_cast<Tab5NativeApps*>(lv_event_get_user_data(event))->Close();
        },
        this);

    Button(
        home_page_, "NAS 歌曲库", 612, 34, 220, 60,
        [](lv_event_t* event) {
            static_cast<Tab5NativeApps*>(lv_event_get_user_data(event))->OpenLibrary();
        },
        this);

    // The six destinations share one large touch target. Keep every label inside
    // the card and let taps on text bubble to the card's click handler.
    auto entry = [this](int x, int y, uint32_t accent, const char* title, const char* detail,
                        const char* action, lv_event_cb_t callback,
                        lv_obj_t** detail_out = nullptr) -> lv_obj_t* {
        auto* card = Card(home_page_, x, y, 554, 174, 0x142d43, 0x35627d, 26);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(card, lv_color_hex(0x234761), LV_STATE_PRESSED);
        lv_obj_set_style_border_color(card, lv_color_hex(accent), LV_STATE_PRESSED);
        tab5_ui::AddPressFeel(card);
        auto* accent_bar = Card(card, 24, 21, 7, 44, accent, accent, 3);
        lv_obj_remove_flag(accent_bar, LV_OBJ_FLAG_CLICKABLE);
        auto* heading = Label(card, title, &qd_font_lxgw_36, 0xf5f9fd, 51, 15, 470);
        auto* description = Label(card, detail, &qd_font_lxgw_28, 0xa8c4d3, 52, 69, 470);
        auto* affordance = Label(card, action, &qd_font_lxgw_28, accent, 52, 122, 470);
        for (auto* label : {heading, description, affordance}) {
            lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
            lv_obj_set_width(label, 470);
            lv_obj_set_height(label, 42);
            lv_obj_add_flag(label, LV_OBJ_FLAG_EVENT_BUBBLE);
        }
        lv_obj_add_event_cb(card, callback, LV_EVENT_CLICKED, this);
        if (detail_out)
            *detail_out = description;
        return affordance;
    };

    // Settings stay one tap away from the Nabo home ("设置" button); this slot now
    // holds the NABO 电台 (Muse daily music radio).
    podcast_entry_label_ = entry(
        54, 140, 0xf59ab5, "NABO 电台", "每日音乐电台", "等待今日节目",
        [](lv_event_t* event) {
            static_cast<Tab5NativeApps*>(lv_event_get_user_data(event))->OpenPodcast();
        },
        &podcast_entry_detail_);
    // Episode titles are arbitrary Chinese: use the full CJK font for the detail line.
    lv_obj_set_style_text_font(podcast_entry_detail_, &qd_font_cjk_28, 0);
    UpdatePodcastEntry();
    entry(672, 140, 0xf7c84d, "网络电台", "选台 · 播放 · 切换", "打开电台", [](lv_event_t* event) {
        static_cast<Tab5NativeApps*>(lv_event_get_user_data(event))->OpenRadio();
    });
    entry(54, 326, 0x89c8a7, "ICU 数值工具", "肾功能 · 氧合 · 血气 · 静脉泵", "打开计算",
          [](lv_event_t* event) {
              static_cast<Tab5NativeApps*>(lv_event_get_user_data(event))->OpenIcu();
          });
    entry(672, 326, 0xe87c64, "NES", "红白机 · USB 控制 · SD 卡 ROM", "进入游戏",
          [](lv_event_t* event) {
              static_cast<Tab5NativeApps*>(lv_event_get_user_data(event))->OpenNes();
          });
    entry(54, 512, 0x86a8e8, "米家中控", "场景 · 灯 · 空调 · 红外遥控", "打开中控", [](lv_event_t* event) {
        static_cast<Tab5NativeApps*>(lv_event_get_user_data(event))->OpenHomeHub();
    });
    muse_entry_label_ =
        entry(672, 512, 0xa99bff, "NABO 每日推送", "运势 · 学习 · 待办 · 回顾", "打开推送", [](lv_event_t* event) {
            static_cast<Tab5NativeApps*>(lv_event_get_user_data(event))->OpenMuse();
        });
}

void Tab5NativeApps::BuildMuse() {
    lv_obj_set_style_bg_color(muse_page_, lv_color_hex(0x0E1117), 0);
    Tab5NaboPushPage::Callbacks callbacks;
    callbacks.back = [this] { OpenApps(); };
    callbacks.refresh = [this] { Schedule(actions_.muse_refresh); };
    callbacks.text_font = [this]() -> const lv_font_t* {
        return nabo_font_owner_ ? nabo_font_owner_->font() : nullptr;
    };
    nabo_page_ = std::make_unique<Tab5NaboPushPage>(muse_page_, std::move(callbacks));
}

void Tab5NativeApps::UpdateNaboEntry() {
    if (!muse_entry_label_)
        return;
    const auto data = tab5_nabo::Store::GetInstance().Get();
    const int unread = data ? data->Unread(tab5_nabo::Today()) : 0;
    char text[64] = "打开推送";
    if (unread > 0)
        std::snprintf(text, sizeof(text), "打开推送 · %d 条新内容", unread);
    SetLabelTextIfChanged(muse_entry_label_, text);
}

void Tab5NativeApps::SetMuseInbox(const tab5_muse::Snapshot& snapshot) {
    podcast_episodes_ = snapshot.episodes;
    UpdatePodcastEntry();
    if (podcast_page_)
        podcast_page_->SetEpisodes(podcast_episodes_);
    // The inbox task has just synced the NABO pushes too; hidden pages defer their rebuild.
    UpdateNaboEntry();
    if (nabo_page_)
        nabo_page_->SetData(tab5_nabo::Store::GetInstance().Get());
}

void Tab5NativeApps::BuildSettings() {
    Label(settings_page_, "设置", &qd_font_lxgw_36, 0xf5f9fd, 52, 27, 440);
    Label(settings_page_, "网络、屏幕与声音", &qd_font_lxgw_28,
          0x9bb7ca, 54, 76, 550);
    Button(settings_page_, "返回应用", 1016, 34, 216, 60, [](lv_event_t* event) {
        static_cast<Tab5NativeApps*>(lv_event_get_user_data(event))->OpenApps();
    }, this);

    auto* network = Card(settings_page_, 54, 139, 1172, 170, 0x142d43, 0x35627d, 27);
    Label(network, "当前网络", &qd_font_lxgw_36, 0xf5f9fd, 34, 24, 560);
    wifi_label_ = Label(network, "正在读取网络状态", &qd_font_lxgw_28,
                        0xa8c4d3, 35, 83, 820);
    lv_obj_set_height(wifi_label_, 75);
    Button(network, "重新配网", 900, 54, 232, 67, [](lv_event_t* event) {
        auto* self = static_cast<Tab5NativeApps*>(lv_event_get_user_data(event));
        lv_label_set_text(self->wifi_label_, "正在切换到配网模式…");
        Schedule(self->actions_.reconfigure_wifi);
    }, this);

    auto* brightness = Card(settings_page_, 54, 332, 562, 256, 0x142d43, 0x35627d, 27);
    Label(brightness, "屏幕亮度", &qd_font_lxgw_36, 0xf5f9fd, 34, 28, 450);
    brightness_value_ = Label(brightness, "70%", &qd_font_lxgw_28,
                              0x83d6e8, 430, 39, 100);
    brightness_slider_ = lv_slider_create(brightness);
    lv_obj_set_pos(brightness_slider_, 42, 124);
    lv_obj_set_size(brightness_slider_, 468, 48);
    lv_slider_set_range(brightness_slider_, 5, 100);
    lv_obj_set_style_bg_color(brightness_slider_, lv_color_hex(0x31546c), LV_PART_MAIN);
    lv_obj_set_style_bg_color(brightness_slider_, lv_color_hex(0x70d0e8), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(brightness_slider_, lv_color_hex(0xf4fbff), LV_PART_KNOB);
    lv_obj_add_event_cb(brightness_slider_, [](lv_event_t* event) {
        const auto code = lv_event_get_code(event);
        if (code != LV_EVENT_VALUE_CHANGED && code != LV_EVENT_RELEASED) return;
        auto* self = static_cast<Tab5NativeApps*>(lv_event_get_user_data(event));
        const int value = lv_slider_get_value(self->brightness_slider_);
        char text[12];
        std::snprintf(text, sizeof(text), "%d%%", value);
        lv_label_set_text(self->brightness_value_, text);
        if (code == LV_EVENT_RELEASED && self->actions_.set_brightness)
            Schedule([action = self->actions_.set_brightness, value] { action(value); });
    }, LV_EVENT_ALL, this);
    Label(brightness, "轻触滑动，松手后保存。", &qd_font_lxgw_28,
          0x98b5c5, 42, 213, 480);

    auto* volume = Card(settings_page_, 638, 332, 588, 256, 0x142d43, 0x35627d, 27);
    Label(volume, "播放音量", &qd_font_lxgw_36, 0xf5f9fd, 34, 28, 450);
    volume_value_ = Label(volume, "70%", &qd_font_lxgw_28,
                          0x83d6e8, 460, 39, 100);
    volume_slider_ = lv_slider_create(volume);
    lv_obj_set_pos(volume_slider_, 42, 124);
    lv_obj_set_size(volume_slider_, 494, 48);
    lv_slider_set_range(volume_slider_, 0, 100);
    lv_obj_set_style_bg_color(volume_slider_, lv_color_hex(0x31546c), LV_PART_MAIN);
    lv_obj_set_style_bg_color(volume_slider_, lv_color_hex(0xf7c84d), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(volume_slider_, lv_color_hex(0xf4fbff), LV_PART_KNOB);
    lv_obj_add_event_cb(volume_slider_, [](lv_event_t* event) {
        const auto code = lv_event_get_code(event);
        if (code != LV_EVENT_VALUE_CHANGED && code != LV_EVENT_RELEASED) return;
        auto* self = static_cast<Tab5NativeApps*>(lv_event_get_user_data(event));
        const int value = lv_slider_get_value(self->volume_slider_);
        char text[12];
        std::snprintf(text, sizeof(text), "%d%%", value);
        lv_label_set_text(self->volume_value_, text);
        if (code == LV_EVENT_RELEASED && self->actions_.set_volume)
            Schedule([action = self->actions_.set_volume, value] { action(value); });
    }, LV_EVENT_ALL, this);
    Label(volume, "广播和对话共用此音量。", &qd_font_lxgw_28,
          0x98b5c5, 42, 213, 490);

    // Firmware upgrade: check GitHub releases, stage the image on the SD card, reboot into
    // the updater. Status text and progress are pushed by Tab5Ota via SetFirmwareStatus().
    auto* firmware = Card(settings_page_, 54, 604, 1172, 100, 0x142d43, 0x35627d, 27);
    Label(firmware, "固件升级", &qd_font_cjk_28, 0xf5f9fd, 34, 12, 170);
    fw_status_ = Label(firmware, "当前版本", &qd_font_cjk_28, 0xa8c4d3, 210, 12, 660);
    lv_obj_set_height(fw_status_, 72);
    fw_bar_ = lv_bar_create(firmware);
    lv_obj_set_pos(fw_bar_, 34, 86);
    lv_obj_set_size(fw_bar_, 836, 8);
    lv_bar_set_range(fw_bar_, 0, 100);
    lv_obj_set_style_bg_color(fw_bar_, lv_color_hex(0x31546c), LV_PART_MAIN);
    lv_obj_set_style_bg_color(fw_bar_, lv_color_hex(0x70d0e8), LV_PART_INDICATOR);
    lv_obj_add_flag(fw_bar_, LV_OBJ_FLAG_HIDDEN);
    fw_button_ = Button(firmware, "检查更新", 900, 16, 232, 67, [](lv_event_t* event) {
        auto* self = static_cast<Tab5NativeApps*>(lv_event_get_user_data(event));
        if (self->fw_busy_) return;
        Schedule(self->actions_.firmware_action);
    }, this);
    fw_button_label_ = lv_obj_get_child(fw_button_, 0);
}

void Tab5NativeApps::SetFirmwareStatus(const char* text, const char* button, int progress, bool busy) {
    if (!fw_status_) return;
    lv_label_set_text(fw_status_, text ? text : "");
    if (fw_button_label_) lv_label_set_text(fw_button_label_, button ? button : "");
    fw_busy_ = busy;
    if (fw_button_) lv_obj_set_style_opa(fw_button_, busy ? LV_OPA_50 : LV_OPA_COVER, 0);
    if (fw_bar_) {
        if (progress < 0) {
            lv_obj_add_flag(fw_bar_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(fw_bar_, LV_OBJ_FLAG_HIDDEN);
            lv_bar_set_value(fw_bar_, std::clamp(progress, 0, 100), LV_ANIM_OFF);
        }
    }
}

void Tab5NativeApps::BuildGame() {
    // NES 256×240 → 960×720 (4:3 CRT aspect, 3× vertical integer). Centered
    // on 1280×720 with 160px bars. Integer-ish scale keeps pixels sharp;
    // full 16:9 stretch and PPA bilinear both looked much worse.
    auto* stage = Card(game_page_, 0, 0, 1280, 720, 0x000000, 0x000000, 0);
    lv_obj_set_style_pad_all(stage, 0, 0);
    lv_obj_clear_flag(stage, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(stage, LV_OBJ_FLAG_CLICKABLE);

    constexpr int kW = 960, kH = 720;
    // Create only the small LVGL object at boot. A normal Tab5 uses the two
    // panel framebuffers directly and never needs the 4 MiB fallback frames.
    game_canvas_ = lv_image_create(stage);
    if (game_canvas_) {
        lv_obj_set_pos(game_canvas_, (1280 - kW) / 2, 0);
        lv_obj_set_size(game_canvas_, kW, kH);
        lv_obj_add_flag(game_canvas_, LV_OBJ_FLAG_HIDDEN);
    }

    game_status_ = Label(stage, "手柄：上下选游戏 · A 开始 · 左右切换 FC/MD · Select 返回 · 也可直接点游戏",
                         &qd_font_cjk_28, 0x7f9aad, 24, 16, 1090);
    // ROM titles are arbitrary Chinese: the full CJK font, not the UI subsets.
    game_rom_label_ = Label(stage, "", &qd_font_cjk_28, 0xf5f9fd, 24, 70, 1080);
    lv_label_set_long_mode(game_rom_label_, LV_LABEL_LONG_DOT);
    // Touch exit in the right bar: the emulator only writes the centre 960 px, so it stays
    // visible while a game runs.
    auto* exit = Button(stage, "返回应用", 1128, 16, 136, 64, [](lv_event_t* event) {
        auto* self = static_cast<Tab5NativeApps*>(lv_event_get_user_data(event));
        self->ExitGame(self->game_playing_ui_.load());
    }, this);
    game_exit_label_ = lv_obj_get_child(exit, 0);

    // ROM list (gamepad navigates). Dark card, 8 rows.
    game_select_panel_ = Card(stage, 24, 120, 720, 560, 0x0d1b2b, 0x35627d, 24);
    lv_obj_set_style_bg_opa(game_select_panel_, LV_OPA_80, 0);
    for (int i = 0; i < 8; ++i) {
        auto* row = Card(game_select_panel_, 16, 16 + i * 66, 688, 58, 0x142d43, 0x2a4a62, 12);
        game_rom_rows_[i] = row;
        // Tap a game to start it (gamepad: up/down + A still works).
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(row, reinterpret_cast<void*>(static_cast<intptr_t>(i)));
        lv_obj_add_event_cb(row, [](lv_event_t* event) {
            auto* self = static_cast<Tab5NativeApps*>(lv_event_get_user_data(event));
            auto* target = static_cast<lv_obj_t*>(lv_event_get_current_target(event));
            const int slot = static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(target)));
            self->SelectGame(self->game_list_start_ + slot, true);
        }, LV_EVENT_CLICKED, this);
        game_rom_names_[i] = Label(row, "", &qd_font_cjk_28, 0xf5f9fd, 16, 10, 640);
        lv_label_set_long_mode(game_rom_names_[i], LV_LABEL_LONG_DOT);
        lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
    }
    game_mode_btns_[0] = Button(stage, "FC 红白机", 772, 136, 240, 72, [](lv_event_t* event) {
        static_cast<Tab5NativeApps*>(lv_event_get_user_data(event))->SetGameMode(false);
    }, this);
    game_mode_btns_[1] = Button(stage, "MD 世嘉", 772, 224, 240, 72, [](lv_event_t* event) {
        static_cast<Tab5NativeApps*>(lv_event_get_user_data(event))->SetGameMode(true);
    }, this);
    for (auto* button : game_mode_btns_)
        lv_obj_set_style_text_font(lv_obj_get_child(button, 0), &qd_font_cjk_28, 0);
    SetGameMode(false);
}

void Tab5NativeApps::SetGameMode(bool md) {
    game_md_mode_ = md;
    if (md && !md_catalog_)
        md_catalog_ = tab5_md::LoadCatalog();
    for (int i = 0; i < 2; ++i)
        if (game_mode_btns_[i])
            lv_obj_set_style_bg_color(game_mode_btns_[i], lv_color_hex(i == (md ? 1 : 0) ? 0x1d8493 : 0x254c66), 0);
    if (game_status_)
        SetLabelTextIfChanged(game_status_, md ? "MD：上下选游戏 · A 开始(切换到 MD 模式) · 左右切换 FC/MD · 也可直接点游戏"
                                               : "手柄：上下选游戏 · A 开始 · 左右切换 FC/MD · Select 返回 · 也可直接点游戏");
    game_list_count_ = -1;  // force a redraw
    RefreshGameRoms();
}

int Tab5NativeApps::GameListCount() const {
    if (game_md_mode_)
        return md_catalog_ ? int(md_catalog_->size()) : 0;
    return actions_.nes_rom_count ? actions_.nes_rom_count() : 0;
}

int Tab5NativeApps::GameListIndex() const {
    if (game_md_mode_)
        return md_selected_;
    return actions_.nes_rom_index ? actions_.nes_rom_index() : 0;
}

std::string Tab5NativeApps::GameListName(int index) const {
    if (game_md_mode_) {
        if (!md_catalog_ || index < 0 || index >= int(md_catalog_->size()))
            return {};
        const auto& game = (*md_catalog_)[index];
        std::string name(game.title.data(), game.title.size());
        if (!game.category.empty())
            name += "  · " + std::string(game.category.data(), game.category.size());
        return name;
    }
    return actions_.nes_rom_name ? actions_.nes_rom_name(index) : std::string();
}

void Tab5NativeApps::SelectGame(int index, bool start) {
    if (index < 0 || index >= GameListCount() || game_playing_ui_.load())
        return;
    if (game_md_mode_) {
        md_selected_ = index;
        RefreshGameRoms();
        if (start)
            LaunchMdGame();
        return;
    }
    if (actions_.nes_select) {
        auto select = actions_.nes_select;
        Schedule([select, index] { select(index); });
    }
    if (start) {
        Schedule(actions_.nes_play_pause);
        ShowGamePlay();
    }
}

// MD runs in the ota_0 app: write the launch request and reboot (main task, SD + NVS).
void Tab5NativeApps::LaunchMdGame() {
    if (!md_catalog_ || md_selected_ < 0 || md_selected_ >= int(md_catalog_->size()))
        return;
    const tab5_md::Game game = (*md_catalog_)[md_selected_];
    SetLabelTextIfChanged(game_status_, "正在切换到 MD 模式…");
    Schedule([this, game] {
        const std::string error = tab5_md::Launch(game);  // reboots on success
        if (error.empty() || !lvgl_port_lock(1000))
            return;
        SetLabelTextIfChanged(game_status_, error.c_str());
        lvgl_port_unlock();
    });
}

bool Tab5NativeApps::EnsureGameFallbackBuffers() {
    if (game_scaled_[0] && game_scaled_[1] && game_scaled_[2])
        return true;
    if (!game_canvas_)
        return false;

    constexpr int kW = 960, kH = 720;
    constexpr size_t kFrameBytes = size_t(kW) * kH * sizeof(uint16_t);
    uint16_t* allocated[3] = {};
    for (auto& frame : allocated) {
        frame = static_cast<uint16_t*>(
            heap_caps_malloc(kFrameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!frame) {
            for (auto* previous : allocated)
                if (previous)
                    heap_caps_free(previous);
            return false;
        }
    }
    for (int i = 0; i < 3; ++i)
        game_scaled_[i] = allocated[i];
    game_write_idx_ = 0;
    game_img_.header.magic = LV_IMAGE_HEADER_MAGIC;
    game_img_.header.cf = LV_COLOR_FORMAT_RGB565;
    game_img_.header.w = kW;
    game_img_.header.h = kH;
    game_img_.header.stride = kW * sizeof(uint16_t);
    game_img_.data_size = kFrameBytes;
    ESP_LOGI("Tab5NativeApps", "NES LVGL fallback allocated %u bytes",
             unsigned(3 * kFrameBytes));
    return true;
}

void Tab5NativeApps::FailGameFallback() {
    if (game_fallback_error_.exchange(true))
        return;
    game_playing_ui_.store(false);
    ESP_LOGE("Tab5NativeApps", "NES LVGL fallback unavailable: PSRAM free=%u largest=%u",
             unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
             unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)));
    if (lvgl_port_lock(100)) {
        ShowGameSelect();
        lvgl_port_unlock();
    }
    Schedule(actions_.stop_nes);
}

// Select (gamepad) or the on-screen button: a running game goes back to the ROM list,
// the ROM list goes back to the app home.
void Tab5NativeApps::ExitGame(bool playing) {
    if (playing) {
        // Drop further emu frames first so the list is not painted
        // under a still-running scaler, then ask the emu to stop.
        game_playing_ui_.store(false);
        game_stop_ui_pending_.store(true);
        Schedule(actions_.stop_nes);
        ShowGameSelect();
        game_stop_ui_pending_.store(false);
        return;
    }
    Schedule(actions_.stop_nes);
    Schedule([] {
        // Leave game mode entirely when exiting to the app home.
        Application::GetInstance().SetExternalAudioActive(false);
    });
    OpenApps();
}

void Tab5NativeApps::ShowGameSelect() {
    game_playing_ui_.store(false);
    if (game_exit_label_)
        lv_label_set_text(game_exit_label_, "返回应用");
    if (game_status_) {
        lv_obj_set_pos(game_status_, 24, 16);
        lv_obj_set_width(game_status_, 900);
    }
    if (game_rom_label_) {
        lv_obj_remove_flag(game_rom_label_, LV_OBJ_FLAG_HIDDEN);
    }
    if (game_select_panel_) {
        lv_obj_remove_flag(game_select_panel_, LV_OBJ_FLAG_HIDDEN);
    }
    for (auto* button : game_mode_btns_)
        if (button)
            lv_obj_remove_flag(button, LV_OBJ_FLAG_HIDDEN);
    if (game_status_) {
        lv_label_set_text(game_status_, game_md_mode_ ? "MD：上下选游戏 · A 开始(切换到 MD 模式) · 左右切换 FC/MD · 也可直接点游戏"
                                                      : "手柄：上下选游戏 · A 开始 · 左右切换 FC/MD · Select 返回 · 也可直接点游戏");
    }
    if (game_canvas_) {
        lv_obj_add_flag(game_canvas_, LV_OBJ_FLAG_HIDDEN);
    }
    RefreshGameRoms();
    if (game_fallback_error_.load())
        SetLabelTextIfChanged(game_status_, "画面内存不足，游戏已停止");
}

void Tab5NativeApps::ShowGamePlay() {
    game_playing_ui_.store(true);
    if (game_exit_label_)
        lv_label_set_text(game_exit_label_, "退出游戏");
    if (game_rom_label_) {
        lv_obj_add_flag(game_rom_label_, LV_OBJ_FLAG_HIDDEN);
    }
    if (game_select_panel_) {
        lv_obj_add_flag(game_select_panel_, LV_OBJ_FLAG_HIDDEN);
    }
    for (auto* button : game_mode_btns_)
        if (button)
            lv_obj_add_flag(button, LV_OBJ_FLAG_HIDDEN);
    if (tab5_nes_video::Available()) {
        // The emulator writes the centre of the panel directly; keep LVGL's
        // image hidden and park a short hint in the left bar (x < 160 stays
        // visible in both the 3x and the 4:3 layout).
        if (game_canvas_) {
            lv_obj_add_flag(game_canvas_, LV_OBJ_FLAG_HIDDEN);
        }
        if (game_status_) {
            lv_obj_set_pos(game_status_, 10, 200);
            lv_obj_set_width(game_status_, 144);
            lv_label_set_text(game_status_, "Select\n+Start\n返回列表\n\nSelect\n+左/右\n切换画面");
        }
    } else if (game_status_) {
        lv_label_set_text(game_status_, "游戏中 · Select+Start 返回");
    }
}

void Tab5NativeApps::RefreshGameRoms() {
    if (!game_select_panel_) return;
    const int count = GameListCount();
    const int sel = GameListIndex();
    game_list_count_ = count;
    game_list_index_ = sel;
    if (count <= 0) {
        SetLabelTextIfChanged(game_rom_label_, "");
        for (auto* row : game_rom_rows_)
            if (row)
                lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
        if (game_status_) {
            SetLabelTextIfChanged(game_status_, game_md_mode_ ? "SD 卡 /roms/md 未找到 MD 游戏 (catalog.tsv)"
                                                              : "SD /nes 未找到 ROM");
        }
        return;
    }
    if (game_rom_label_)
        SetLabelTextIfChanged(game_rom_label_, GameListName(std::clamp(sel, 0, count - 1)).c_str());
    // Window of 8 rows centered on selection.
    const int rows = 8;
    int start = sel - rows / 2;
    if (start < 0) start = 0;
    if (start + rows > count) start = count > rows ? count - rows : 0;
    game_list_start_ = start;
    for (int i = 0; i < rows; ++i) {
        if (!game_rom_rows_[i]) continue;
        const int idx = start + i;
        if (idx >= count) {
            lv_obj_add_flag(game_rom_rows_[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(game_rom_rows_[i], LV_OBJ_FLAG_HIDDEN);
        // The highlight colour marks the selection (the CJK font has no arrow glyph).
        if (game_rom_names_[i])
            SetLabelTextIfChanged(game_rom_names_[i], GameListName(idx).c_str());
        lv_obj_set_style_bg_color(
            game_rom_rows_[i],
            lv_color_hex(idx == sel ? 0x1d8493 : 0x142d43), 0);
        lv_obj_set_style_border_color(
            game_rom_rows_[i],
            lv_color_hex(idx == sel ? 0x64cfe8 : 0x2a4a62), 0);
    }
}

void Tab5NativeApps::DrawNes(lv_event_t* event) { (void)event; }

void Tab5NativeApps::SetNesFrame(const uint16_t* pixels, uint16_t width, uint16_t height) {
    if (!pixels || tab5_nes_video::Active()) return;
    if (width != 256 || height != 240) return;
    if (!game_page_visible_.load(std::memory_order_acquire) ||
        !game_playing_ui_.load() || game_fallback_error_.load()) return;
    // The direct panel path never reaches this callback. Allocate only after
    // its indexed-frame presenter has actually fallen back to RGB565 frames.
    if (!EnsureGameFallbackBuffers()) {
        FailGameFallback();
        return;
    }
    if (!game_page_visible_.load(std::memory_order_acquire) || !game_playing_ui_.load()) return;

    // Scale into the free write slot (never the one LVGL is drawing).
    auto* dst = game_scaled_[game_write_idx_];
    // 256×240 → 960×720. Vertical is exact 3×; horizontal 3.75× keeps CRT 4:3
    // without the mushy 5×3 / PPA stretch. Nearest neighbor, sharp pixels.
    constexpr int kDw = 960;
    for (int y = 0; y < 240; ++y) {
        const uint16_t* srow = pixels + size_t(y) * 256;
        uint16_t* r0 = dst + size_t(y * 3) * kDw;
        for (int x = 0; x < 256; ++x) {
            const uint16_t c = srow[x];
            const int x0 = (x * kDw) / 256;
            const int x1 = ((x + 1) * kDw) / 256;
            for (int dx = x0; dx < x1; ++dx) r0[dx] = c;
        }
        memcpy(r0 + kDw, r0, size_t(kDw) * sizeof(uint16_t));
        memcpy(r0 + 2 * kDw, r0, size_t(kDw) * sizeof(uint16_t));
    }

    // Publish only after taking the LVGL lock. A missed lock drops this frame
    // without recycling the buffer LVGL is still displaying.
    const int ready = game_write_idx_;
    if (lvgl_port_lock(2)) {
        if (game_playing_ui_.load() && IsVisible() &&
            !lv_obj_has_flag(game_page_, LV_OBJ_FLAG_HIDDEN)) {
            game_img_.data = reinterpret_cast<const uint8_t*>(game_scaled_[ready]);
            lv_image_set_src(game_canvas_, &game_img_);
            if (lv_obj_has_flag(game_canvas_, LV_OBJ_FLAG_HIDDEN)) {
                lv_obj_remove_flag(game_canvas_, LV_OBJ_FLAG_HIDDEN);
                if (game_status_) {
                    lv_obj_set_pos(game_status_, 24, 16);
                    lv_obj_set_width(game_status_, 900);
                    SetLabelTextIfChanged(game_status_, "游戏中 · Select+Start 返回");
                }
            }
            lv_obj_invalidate(game_canvas_);
            game_write_idx_ = (ready + 1) % 3;
        }
        lvgl_port_unlock();
    }
}

void Tab5NativeApps::SetNesStatus(const char* status) {
    if (!game_status_) return;
    if (game_fallback_error_.load()) return;
    // Keep the in-game hint; "Loading/Playing" states arrive right after it.
    if (game_playing_ui_.load() && tab5_nes_video::Available()) return;
    SetLabelTextIfChanged(game_status_, status && *status ? status : "—");
}

void Tab5NativeApps::SetNesPlaying(bool playing) {
    if (playing) {
        game_fallback_error_.store(false);
        ShowGamePlay();
    } else {
        // Emulator idle/failed/stopped — restore the ROM list.
        game_playing_ui_.store(false);
        game_pad_resync_ = true;
        ShowGameSelect();
    }
}

void Tab5NativeApps::RefreshWifi() {
    if (actions_.wifi_summary)
        SetLabelTextIfChanged(wifi_label_, actions_.wifi_summary().c_str());
}

void Tab5NativeApps::RefreshSettings() {
    RefreshWifi();
    if (actions_.get_brightness) {
        const int value = std::clamp(actions_.get_brightness(), 5, 100);
        lv_slider_set_value(brightness_slider_, value, LV_ANIM_OFF);
        char text[12];
        std::snprintf(text, sizeof(text), "%d%%", value);
        lv_label_set_text(brightness_value_, text);
    }
    if (actions_.get_volume) {
        const int value = std::clamp(actions_.get_volume(), 0, 100);
        lv_slider_set_value(volume_slider_, value, LV_ANIM_OFF);
        char text[12];
        std::snprintf(text, sizeof(text), "%d%%", value);
        lv_label_set_text(volume_value_, text);
    }
}

bool Tab5NativeApps::IsLibraryVisible() const {
    return IsVisible() && library_page_ && !lv_obj_has_flag(library_page_, LV_OBJ_FLAG_HIDDEN);
}

bool Tab5NativeApps::SetPodcastSongRequestStatus(const char* message) {
    if (!IsPodcastVisible())
        return false;
    podcast_page_->SetSongRequestStatus(message);
    return true;
}

void Tab5NativeApps::OpenLibraryVersions(const std::string& title, const std::string& artist,
                                         VersionPicked pick) {
    if (!library_page_)
        BuildLibrary();
    Show(library_page_);
    lv_textarea_set_text(library_input_, title.c_str());
    ShowLibraryKeys(false);
    tab5_muse::LibraryQuery q{tab5_muse::LibraryOp::Search};
    q.title = title;
    q.artist = artist;
    LoadLibrary(std::move(q));
    library_version_picked_ = std::move(pick);
}

void Tab5NativeApps::OpenLibrary() {
    library_version_picked_ = {};
    if (!library_page_)
        BuildLibrary();
    Show(library_page_);
    if (!library_busy_ && library_items_.empty())
        LoadLibrary({tab5_muse::LibraryOp::Categories});
}

void Tab5NativeApps::BuildLibrary() {
    using Op = tab5_muse::LibraryOp;
    library_page_ = Card(root_, 0, 0, 1280, 720, 0x0d1b2b, 0x0d1b2b, 0);
    lv_obj_add_flag(library_page_, LV_OBJ_FLAG_HIDDEN);
    Card(library_page_, 24, 22, 6, 35, 0xecc07a, 0xecc07a, 3);
    library_title_ = Label(library_page_, "NAS 歌曲库", &qd_font_lxgw_36, 0xf5f7fa, 43, 15, 610);
    lv_obj_set_height(library_title_, 50);
    lv_label_set_long_mode(library_title_, LV_LABEL_LONG_DOT);
    Label(library_page_, "NAS MUSIC", &qd_font_cjk_28, 0x9cb3c1, 665, 23, 230);
    auto button = [this](const char* name, int x, int y, int w, lv_event_cb_t cb) {
        auto* control = Button(library_page_, name, x, y, w, 52, cb, this);
        lv_obj_set_style_bg_color(control, lv_color_hex(0x192c3c), 0);
        lv_obj_set_style_border_color(control, lv_color_hex(0x2d4557), 0);
        lv_obj_set_style_radius(control, 14, 0);
        return control;
    };
    button("NABO 电台", 936, 12, 175, [](lv_event_t* e) {
        static_cast<Tab5NativeApps*>(lv_event_get_user_data(e))->OpenPodcast();
    });
    button("返回", 1130, 12, 125, [](lv_event_t* e) {
        static_cast<Tab5NativeApps*>(lv_event_get_user_data(e))->LibraryBack();
    });
    library_input_ = lv_textarea_create(library_page_);
    lv_obj_set_pos(library_input_, 24, 76);
    lv_obj_set_size(library_input_, 520, 56);
    lv_obj_set_style_text_font(library_input_, &qd_font_cjk_28, 0);
    lv_obj_set_style_bg_color(library_input_, lv_color_hex(0x142536), 0);
    lv_obj_set_style_text_color(library_input_, lv_color_hex(0xf5f7fa), 0);
    lv_obj_set_style_border_color(library_input_, lv_color_hex(0x335163), 0);
    lv_obj_set_style_radius(library_input_, 14, 0);
    lv_textarea_set_one_line(library_input_, true);
    lv_textarea_set_max_length(library_input_, 100);
    lv_textarea_set_placeholder_text(library_input_, "输入完整歌名");
    lv_obj_add_event_cb(
        library_input_,
        [](lv_event_t* e) {
            auto* self = static_cast<Tab5NativeApps*>(lv_event_get_user_data(e));
            self->ShowLibraryKeys(true);
        },
        LV_EVENT_CLICKED, this);
    button("搜歌", 558, 76, 105, [](lv_event_t* e) {
        auto* self = static_cast<Tab5NativeApps*>(lv_event_get_user_data(e));
        const std::string title = lv_textarea_get_text(self->library_input_);
        if (title.empty() || self->library_busy_)
            return;
        self->ShowLibraryKeys(false);
        tab5_muse::LibraryQuery q{Op::Search};
        q.title = title;
        self->LoadLibrary(std::move(q));
    });
    button("分类", 681, 76, 115, [](lv_event_t* e) {
        auto* self = static_cast<Tab5NativeApps*>(lv_event_get_user_data(e));
        if (self->library_busy_)
            return;
        self->ShowLibraryKeys(false);
        self->LoadLibrary({Op::Categories});
    });
    library_status_ = Label(library_page_, "", &qd_font_cjk_28, 0xa8c4d3, 24, 143, 780);
    library_list_ = Card(library_page_, 24, 183, 776, 505, 0x112131, 0x2d4557, 20);
    lv_obj_set_flex_flow(library_list_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(library_list_, 6, 0);
    lv_obj_set_style_pad_all(library_list_, 8, 0);
    lv_obj_add_flag(library_list_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(library_list_, LV_DIR_VER);
    lv_obj_add_event_cb(
        library_list_,
        [](lv_event_t* e) {
            auto* self = static_cast<Tab5NativeApps*>(lv_event_get_user_data(e));
            if (lv_event_get_target(e) != self->library_list_ || self->library_busy_ ||
                self->library_end_ || self->library_query_.op != Op::Browse ||
                self->library_items_.empty() || lv_obj_get_scroll_bottom(self->library_list_) > 60)
                return;
            auto q = self->library_query_;
            q.offset += 20;
            self->LoadLibrary(std::move(q));
        },
        LV_EVENT_SCROLL_END, this);

    button("筛歌手", 821, 76, 125, [](lv_event_t* e) {
        static_cast<Tab5NativeApps*>(lv_event_get_user_data(e))->FilterLibrary(false);
    });
    button("筛专辑", 951, 76, 125, [](lv_event_t* e) {
        static_cast<Tab5NativeApps*>(lv_event_get_user_data(e))->FilterLibrary(true);
    });
    button("清筛选", 1081, 76, 165, [](lv_event_t* e) {
        auto* self = static_cast<Tab5NativeApps*>(lv_event_get_user_data(e));
        if (self->library_busy_ || self->library_query_.op != Op::Browse)
            return;
        auto q = self->library_query_;
        q.offset = 0;
        q.artist.clear();
        q.album.clear();
        self->LoadLibrary(std::move(q));
    });
    Card(library_page_, 816, 183, 438, 505, 0x142637, 0x375366, 20);
    Label(library_page_, "正在播放", &qd_font_cjk_28, 0xecc07a, 842, 207, 120);
    library_transport_status_ =
        Label(library_page_, "等待选歌", &qd_font_cjk_28, 0xa6bdc9, 985, 207, 241);
    lv_obj_set_style_text_align(library_transport_status_, LV_TEXT_ALIGN_RIGHT, 0);
    library_now_ = Label(library_page_, "选择一首歌", &qd_font_cjk_28, 0xf6f8f9, 842, 271, 380);
    lv_obj_set_height(library_now_, 52);
    lv_label_set_long_mode(library_now_, LV_LABEL_LONG_DOT);
    library_artist_ = Label(library_page_, "", &qd_font_cjk_28, 0x9eafbe, 842, 326, 380);
    lv_obj_set_height(library_artist_, 42);
    lv_label_set_long_mode(library_artist_, LV_LABEL_LONG_DOT);
    Card(library_page_, 842, 384, 384, 1, 0x375366, 0x375366, 0);
    Label(library_page_, "同步歌词", &qd_font_cjk_28, 0x9cb3c1, 842, 403, 380);
    library_lyric_ = Label(library_page_, "暂无歌词", &qd_font_cjk_28, 0xecc07a, 842, 451, 380);
    lv_obj_set_height(library_lyric_, 104);
    lv_label_set_long_mode(library_lyric_, LV_LABEL_LONG_DOT);
    button("上一首", 832, 605, 122, [](lv_event_t* e) {
        auto* self = static_cast<Tab5NativeApps*>(lv_event_get_user_data(e));
        self->StepLibrary(-1);
    });
    library_play_button_ = button("播放", 964, 605, 142, [](lv_event_t* e) {
        auto* self = static_cast<Tab5NativeApps*>(lv_event_get_user_data(e));
        self->ToggleLibraryPlayback();
    });
    lv_obj_set_style_bg_color(library_play_button_, lv_color_hex(0xecc07a), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(library_play_button_, -1), lv_color_hex(0x162433),
                                0);
    button("下一首", 1116, 605, 122, [](lv_event_t* e) {
        auto* self = static_cast<Tab5NativeApps*>(lv_event_get_user_data(e));
        self->StepLibrary(1);
    });
#if LV_USE_KEYBOARD && LV_USE_IME_PINYIN
    library_keys_ = lv_keyboard_create(library_page_);
    lv_obj_set_pos(library_keys_, 24, 390);
    lv_obj_set_size(library_keys_, 776, 298);
    lv_keyboard_set_textarea(library_keys_, library_input_);
    auto* ime = lv_ime_pinyin_create(library_page_);
    lv_ime_pinyin_set_keyboard(ime, library_keys_);
    library_candidates_ = lv_ime_pinyin_get_cand_panel(ime);
    lv_obj_set_style_text_font(library_candidates_, &qd_font_cjk_28, LV_PART_ITEMS);
    lv_obj_set_pos(library_candidates_, 24, 330);
    lv_obj_set_size(library_candidates_, 776, 56);
    lv_obj_add_event_cb(
        library_keys_,
        [](lv_event_t* e) {
            static_cast<Tab5NativeApps*>(lv_event_get_user_data(e))->ShowLibraryKeys(false);
        },
        LV_EVENT_READY, this);
    lv_obj_add_event_cb(
        library_keys_,
        [](lv_event_t* e) {
            static_cast<Tab5NativeApps*>(lv_event_get_user_data(e))->ShowLibraryKeys(false);
        },
        LV_EVENT_CANCEL, this);
    ShowLibraryKeys(false);
#else
    // A small keyboard works on builds with LVGL's optional keyboard disabled.
    library_keys_ = lv_buttonmatrix_create(library_page_);
    static const char* keys[] = {"1",  "2",  "3",      "4",    "5",    "6",    "7", "8", "9", "0",
                                 "\n", "q",  "w",      "e",    "r",    "t",    "y", "u", "i", "o",
                                 "p",  "\n", "a",      "s",    "d",    "f",    "g", "h", "j", "k",
                                 "l",  "\n", "z",      "x",    "c",    "v",    "b", "n", "m", "'",
                                 "-",  "\n", "大小写", "空格", "删除", "收起", ""};
    lv_buttonmatrix_set_map(library_keys_, keys);
    lv_obj_set_style_text_font(library_keys_, &qd_font_cjk_28, LV_PART_ITEMS);
    lv_obj_set_pos(library_keys_, 24, 340);
    lv_obj_set_size(library_keys_, 776, 350);
    lv_obj_add_flag(library_keys_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(
        library_keys_,
        [](lv_event_t* e) {
            auto* self = static_cast<Tab5NativeApps*>(lv_event_get_user_data(e));
            auto* matrix = self->library_keys_;
            const char* key = lv_buttonmatrix_get_button_text(
                matrix, lv_buttonmatrix_get_selected_button(matrix));
            if (!key)
                return;
            if (!std::strcmp(key, "收起"))
                lv_obj_add_flag(matrix, LV_OBJ_FLAG_HIDDEN);
            else if (!std::strcmp(key, "大小写")) {
                const bool upper = lv_obj_has_state(matrix, LV_STATE_USER_1);
                if (upper)
                    lv_obj_remove_state(matrix, LV_STATE_USER_1);
                else
                    lv_obj_add_state(matrix, LV_STATE_USER_1);
            } else if (!std::strcmp(key, "删除"))
                lv_textarea_delete_char(self->library_input_);
            else if (!std::strcmp(key, "空格"))
                lv_textarea_add_char(self->library_input_, ' ');
            else
                lv_textarea_add_char(
                    self->library_input_,
                    lv_obj_has_state(matrix, LV_STATE_USER_1) && key[0] >= 'a' && key[0] <= 'z'
                        ? key[0] - 'a' + 'A'
                        : key[0]);
        },
        LV_EVENT_VALUE_CHANGED, this);
#endif
}

void Tab5NativeApps::ShowLibraryKeys(bool visible) {
    if (visible) {
        lv_obj_clear_flag(library_keys_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(library_keys_, LV_OBJ_FLAG_HIDDEN);
        if (library_candidates_)
            lv_obj_add_flag(library_candidates_, LV_OBJ_FLAG_HIDDEN);
    }
}

void Tab5NativeApps::FilterLibrary(bool by_album) {
    if (library_busy_ || library_query_.op != tab5_muse::LibraryOp::Browse)
        return;
    auto q = library_query_;
    auto value = std::string(lv_textarea_get_text(library_input_));
    if (value.empty() && library_index_ >= 0)
        value = by_album ? library_selected_.album : library_selected_.artist;
    if (value.empty()) {
        SetLabelTextIfChanged(library_status_, by_album ? "请输入专辑名，或先选一首歌"
                                                        : "请输入歌手名，或先选一首歌");
        return;
    }
    (by_album ? q.album : q.artist) = std::move(value);
    q.offset = 0;
    ShowLibraryKeys(false);
    LoadLibrary(std::move(q));
}

void Tab5NativeApps::ToggleLibraryPlayback() {
    if (library_busy_ || !LibraryTransportActive())
        return;
    if (actions_.radio_play_requested && actions_.radio_play_requested())
        Schedule(actions_.radio_play_pause);
    else
        PlayQueuedLibraryItem(library_queue_index_);
}

bool Tab5NativeApps::LibraryTransportActive() const {
    return library_queue_index_ >= 0 &&
           ((actions_.nas_music && actions_.nas_music()) ||
            (library_busy_ && library_request_ == LibraryRequest::Play));
}

void Tab5NativeApps::StepLibrary(int delta) {
    using Op = tab5_muse::LibraryOp;
    if (library_busy_ || !LibraryTransportActive())
        return;
    const int target = library_queue_index_ + delta;
    if (target >= 0 && target < int(library_queue_.size())) {
        PlayQueuedLibraryItem(target);
        return;
    }
    if (library_queue_query_.op != Op::Browse || (target < 0 && library_queue_query_.offset == 0) ||
        (target >= 0 && library_queue_query_.offset + 20 >= library_queue_total_)) {
        if (delta > 0)
            SetLabelTextIfChanged(library_status_, "歌单已到末尾");
        return;
    }
    auto q = library_queue_query_;
    q.offset += delta * 20;
    library_next_offset_ = q.offset;
    library_next_index_ = delta < 0 ? 19 : 0;
    library_request_ = LibraryRequest::QueuePage;
    library_busy_ = true;
    uint32_t generation;
    {
        std::lock_guard<std::mutex> lock(library_mutex_);
        generation = ++library_generation_;
        library_pending_.reset();
    }
    SetLabelTextIfChanged(library_status_, "正在读取下一页歌曲…");
    tab5_muse::Inbox::GetInstance().RequestLibrary(std::move(q), [this, generation](auto result) {
        PublishLibrary(generation, std::move(result));
    });
}

void Tab5NativeApps::PublishLibrary(uint32_t generation, tab5_muse::LibraryResult result) {
    std::lock_guard<std::mutex> lock(library_mutex_);
    if (library_generation_ == generation)
        library_pending_ = std::make_unique<tab5_muse::LibraryResult>(std::move(result));
}

void Tab5NativeApps::LoadLibrary(tab5_muse::LibraryQuery query) {
    library_version_picked_ = {};
    uint32_t generation;
    {
        std::lock_guard<std::mutex> lock(library_mutex_);
        generation = ++library_generation_;
        library_pending_.reset();
    }
    library_query_ = query;
    library_request_ = LibraryRequest::Browse;
    library_busy_ = true;
    library_end_ = true;
    library_index_ = -1;
    SetLabelTextIfChanged(library_status_, "正在读取…");
    tab5_muse::Inbox::GetInstance().RequestLibrary(
        std::move(query),
        [this, generation](auto result) { PublishLibrary(generation, std::move(result)); });
}

void Tab5NativeApps::PlayLibraryItem(int index) {
    if (library_busy_ || library_query_.op == tab5_muse::LibraryOp::Categories || index < 0 ||
        index >= int(library_items_.size()) || !actions_.library_play)
        return;
    library_index_ = index;
    library_selected_ = library_items_[index];
    library_queue_query_ = library_query_;
    library_queue_ = library_items_;
    library_queue_total_ = library_total_;
    PlayQueuedLibraryItem(index);
}

void Tab5NativeApps::PlayQueuedLibraryItem(int index) {
    if (index < 0 || index >= int(library_queue_.size()) || !actions_.library_play)
        return;
    uint32_t generation;
    {
        std::lock_guard<std::mutex> lock(library_mutex_);
        generation = ++library_generation_;
        library_pending_.reset();
    }
    if (actions_.library_ended)
        actions_.library_ended();  // a manual selection supersedes a pending end
    library_queue_index_ = index;
    library_request_ = LibraryRequest::Play;
    library_busy_ = true;
    SetLabelTextIfChanged(library_status_, "正在连接音源…");
    Schedule([this, generation, play = actions_.library_play, item = library_queue_[index]] {
        play(item,
             [this, generation](auto result) { PublishLibrary(generation, std::move(result)); });
    });
}

void Tab5NativeApps::TickLibrary() {
    using Op = tab5_muse::LibraryOp;
    const bool active = LibraryTransportActive();
    const bool paused = active && actions_.radio_is_paused && actions_.radio_is_paused();
    const bool requested =
        active && actions_.radio_play_requested && actions_.radio_play_requested();
    if (IsLibraryVisible()) {
        SetLabelTextIfChanged(lv_obj_get_child(library_play_button_, -1),
                              requested ? (paused ? "继续" : "暂停") : "播放");
        const char* state = !active                            ? "等待选歌"
                            : library_busy_                    ? "正在连接"
                            : paused                           ? "已暂停"
                            : radio_link_state_ == "Buffering" ? "缓冲中"
                            : radio_link_state_ == "Playing"   ? "播放中"
                            : requested                        ? "正在连接"
                                                               : "已停止";
        SetLabelTextIfChanged(library_transport_status_, state);
    }
    std::unique_ptr<tab5_muse::LibraryResult> result;
    {
        std::lock_guard<std::mutex> lock(library_mutex_);
        result = std::move(library_pending_);
    }
    if (!result) {
        if (!library_busy_ && actions_.library_ended && actions_.library_ended())
            StepLibrary(1);
        return;
    }
    library_busy_ = false;
    if (library_request_ == LibraryRequest::QueuePage) {
        // A station or another source may have replaced the song during the request.
        if (!LibraryTransportActive())
            return;
        if (!result->ok || result->items.empty()) {
            SetLabelTextIfChanged(library_status_, "没能读取下一页，可再试一次");
            return;
        }
        library_queue_query_.offset = library_next_offset_;
        library_queue_total_ = result->total;
        library_queue_ = std::move(result->items);
        PlayQueuedLibraryItem(std::min(library_next_index_, int(library_queue_.size()) - 1));
        return;
    }
    if (library_request_ == LibraryRequest::Play) {
        if (result->status == 409 && result->code == "local_ambiguous") {
            const auto& item = library_queue_[library_queue_index_];
            tab5_muse::LibraryQuery q{Op::Search};
            q.title = item.title;
            q.artist = item.artist;
            LoadLibrary(std::move(q));
        } else if (result->ok) {
            library_current_id_ = result->id;
            RefreshLibraryRows();
            SetLabelTextIfChanged(library_status_, "已加入当前播放队列");
        } else {
            SetLabelTextIfChanged(
                library_status_, result->status == 404 ? "这首歌暂不可播" : "未能开始播放，可重试");
        }
        return;
    }
    if (!result->ok) {
        library_items_.clear();
        RenderLibrary();
        SetLabelTextIfChanged(library_status_, result->status == 404
                                                   ? "分类服务暂未上线，仍可用完整歌名搜索"
                                                   : "曲库读取失败，请重试");
        return;
    }
    library_items_ = std::move(result->items);
    library_total_ = result->total;
    library_end_ = library_query_.op != Op::Browse || library_items_.empty() ||
                   library_query_.offset + 20 >= library_total_;
    RenderLibrary();
}

void Tab5NativeApps::RefreshLibraryRows() {
    for (size_t i = 0; i < library_items_.size(); ++i) {
        const auto& id = library_items_[i].id;
        const bool current = !id.empty() && id == library_current_id_ && LibraryTransportActive();
        auto* row = lv_obj_get_child(library_list_, int32_t(i));
        if (!row)
            continue;
        lv_obj_set_style_bg_color(row, lv_color_hex(current ? 0x304454 : 0x182b3c), 0);
        lv_obj_set_style_border_color(row, lv_color_hex(current ? 0xecc07a : 0x263d4f), 0);
    }
}

void Tab5NativeApps::RenderLibrary() {
    using Op = tab5_muse::LibraryOp;
    const bool old_busy = library_busy_;
    library_busy_ = true;
    lv_obj_clean(library_list_);
    const auto op = library_query_.op;
    SetLabelTextIfChanged(library_title_, op == Op::Browse   ? library_query_.category.c_str()
                                          : op == Op::Search ? "搜索结果 · 请选择歌曲版本"
                                                             : "NAS 歌曲库");
    auto add = [&](const std::string& name, const std::string& detail, const char* icon,
                   lv_event_cb_t cb) {
        auto* row =
            Button(library_list_, name.c_str(), 0, 0, 742, detail.empty() ? 57 : 78, cb, this);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_set_style_radius(row, 12, 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x182b3c), 0);
        lv_obj_set_style_border_color(row, lv_color_hex(0x263d4f), 0);
        auto* label = lv_obj_get_child(row, -1);
        lv_obj_set_align(label, LV_ALIGN_TOP_LEFT);
        lv_obj_set_pos(label, 16, detail.empty() ? 10 : 6);
        lv_obj_set_width(label, 638);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(label, &qd_font_cjk_28, 0);
        if (!detail.empty()) {
            auto* meta = Label(row, detail.c_str(), &qd_font_cjk_28, 0xa4b7c4, 17, 38, 638);
            lv_obj_set_height(meta, 39);
            lv_label_set_long_mode(meta, LV_LABEL_LONG_DOT);
        }
        Label(row, icon, &lv_font_montserrat_20, 0xecc07a, 685, detail.empty() ? 17 : 27, 32);
    };
    for (const auto& item : library_items_) {
        std::string detail;
        if (op == Op::Categories)
            detail = std::to_string(item.count) + " 首歌曲";
        else {
            for (const auto* part : {&item.artist, &item.album, &item.version}) {
                if (!part->empty()) {
                    if (!detail.empty())
                        detail += " · ";
                    detail += *part;
                }
            }
        }
        add(item.title, detail, op == Op::Categories ? LV_SYMBOL_RIGHT : LV_SYMBOL_PLAY,
            [](lv_event_t* e) {
                auto* self = static_cast<Tab5NativeApps*>(lv_event_get_user_data(e));
                const int i =
                    lv_obj_get_index(static_cast<lv_obj_t*>(lv_event_get_current_target(e)));
                if (self->library_busy_ || i < 0 || i >= int(self->library_items_.size()))
                    return;
                if (self->library_query_.op == Op::Categories) {
                    tab5_muse::LibraryQuery q{Op::Browse};
                    q.category = self->library_items_[i].title;
                    self->LoadLibrary(std::move(q));
                } else if (self->library_version_picked_) {
                    auto pick = std::exchange(self->library_version_picked_, {});
                    auto item = self->library_items_[i];
                    self->OpenPodcast();
                    self->Schedule(
                        [pick = std::move(pick), item = std::move(item)] { pick(item); });
                } else {
                    self->PlayLibraryItem(i);
                }
            });
    }
    if (op == Op::Browse && library_query_.offset > 0)
        add("上一页", "", LV_SYMBOL_LEFT, [](lv_event_t* e) {
            auto* self = static_cast<Tab5NativeApps*>(lv_event_get_user_data(e));
            if (self->library_busy_)
                return;
            auto q = self->library_query_;
            q.offset = std::max(0, q.offset - 20);
            self->LoadLibrary(std::move(q));
        });
    if (op == Op::Browse && !library_end_)
        add("下一页", "", LV_SYMBOL_RIGHT, [](lv_event_t* e) {
            auto* self = static_cast<Tab5NativeApps*>(lv_event_get_user_data(e));
            if (self->library_busy_)
                return;
            auto q = self->library_query_;
            q.offset += 20;
            self->LoadLibrary(std::move(q));
        });
    RefreshLibraryRows();
    lv_obj_scroll_to_y(library_list_, 0, LV_ANIM_OFF);
    const auto hint = op == Op::Browse && !library_items_.empty()
                          ? std::to_string(library_query_.offset + 1) + " – " +
                                std::to_string(library_query_.offset + int(library_items_.size())) +
                                " / " + std::to_string(library_total_)
                          : "";
    SetLabelTextIfChanged(library_status_, library_items_.empty() ? "没有找到歌曲" : hint.c_str());
    library_busy_ = old_busy;
}

void Tab5NativeApps::LibraryBack() {
    using Op = tab5_muse::LibraryOp;
    if (!lv_obj_has_flag(library_keys_, LV_OBJ_FLAG_HIDDEN)) {
        ShowLibraryKeys(false);
    } else if (library_busy_) {
        OpenApps();
    } else if (library_query_.op != Op::Categories) {
        LoadLibrary({Op::Categories});
    } else {
        OpenApps();
    }
}
