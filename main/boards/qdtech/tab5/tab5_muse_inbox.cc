#include "tab5_muse_inbox.h"
#include "tab5_nabo_push.h"
#include "tab5_playback_buffer.h"
#include "nabo_song_favorites.h"
#include "tab5_net_gate.h"
#include "tab5_nas_prefetch.h"
#include "tab5_podcast_transcript.h"

#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_log.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <cJSON.h>

#include <algorithm>
#include <array>
#include <memory>
#include <type_traits>
#include <utility>

#include "application.h"
#include "board.h"
#include "settings.h"

#include <cstdlib>

namespace tab5_muse {
namespace {

const char* TAG = "Tab5Muse";
constexpr const char* kDefaultHost = "192.168.3.200:8787";
constexpr size_t kMaxJsonBytes = 32 * 1024;
constexpr size_t kMaxPodcastBytes = 192 * 1024;  // six bounded scripts and timed transcripts
constexpr int kPodcastLimit = 6;
constexpr int kTimeoutMs = 4000;
constexpr int kPollSeconds = 60;
constexpr int kMusicPollMs = 4000;
// LAN probe of the relay's /tab5 endpoints. Office and home are different networks;
// a miss must fall back to the tunnel instead of disabling WAN.
constexpr int kLanTimeoutMs = 1500;
constexpr int64_t kLanValidUs = 10LL * 60 * 1000000;
constexpr int64_t kLanRetryUs = 5LL * 60 * 1000000;
constexpr int kFirstPollDelayMs = 20000;  // let Wi-Fi and the XiaoZhi session settle first

// A second episode snapshot overlaps the response, cJSON tree and cached snapshot.
// Music's decoder/ring already consumes most of this space. Keep polling music
// commands, but defer the large inbox/podcast refresh until playback is idle.
bool CanRefreshPodcasts(size_t working_bytes = 384 * 1024,
                        size_t largest_bytes = 96 * 1024) {
    return !Application::GetInstance().IsExternalAudioActive() &&
           heap_caps_get_free_size(MALLOC_CAP_SPIRAM) >= working_bytes &&
           heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) >= largest_bytes;
}

std::string HttpGetDirect(const std::string& url, int* status_out, size_t max_bytes, int timeout_ms,
                          bool revalidate = false) {
    *status_out = 0;
    auto network = Board::GetInstance().GetNetwork();
    if (!network)
        return {};
    auto http = network->CreateHttp(0);
    if (!http)
        return {};
    http->SetTimeout(timeout_ms);
    http->SetHeader("Accept", "application/json");
    if (revalidate)
        http->SetHeader("Cache-Control", "no-cache");
    if (!http->Open("GET", url))
        return {};
    const auto status = http->GetStatusCode();
    *status_out = status ? *status : 0;
    std::string body;
    if (*status_out == 200) {
        const size_t length = http->GetBodyLength();  // zero for a chunked response
        if (length <= max_bytes) {
            char buffer[1024];
            for (;;) {
                auto read = http->Read(buffer, sizeof(buffer));
                if (!read || size_t(*read) > max_bytes - body.size()) {
                    body.clear();
                    break;
                }
                if (*read == 0) {
                    if (length && body.size() != length)
                        body.clear();
                    break;
                }
                body.append(buffer, *read);
            }
        }
    }
    http->Close();
    return body;
}

// Some access networks return an unrelated address for trycloudflare.com. Retry only
// the configured relay through an HTTPS DNS answer; keep the original name for TLS
// verification, SNI and HTTP routing. Never send the relay token to the DNS service.
struct RelayAddress {
    std::string ip;
    int ttl_seconds = 60;
};
struct RelayDnsCache {
    std::string host;
    std::array<RelayAddress, 2> addresses;
    size_t count = 0;
    int64_t expires_us = 0;
};
RelayDnsCache relay_dns_cache;  // accessed only under TransferGate
std::mutex relay_connection_mutex;
std::string verified_relay_host;
std::string verified_relay_ip;
int64_t verified_relay_until_us = 0;

std::string TunnelHost(const std::string& url) {
    if (url.rfind("https://", 0) != 0)
        return {};
    const size_t end = url.find('/', 8);
    const auto host = url.substr(8, end == std::string::npos ? end : end - 8);
    constexpr std::string_view suffix = ".trycloudflare.com";
    if (host.size() <= suffix.size() || host.size() > 120 ||
        host.compare(host.size() - suffix.size(), suffix.size(), suffix) != 0 ||
        !std::all_of(host.begin(), host.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.';
        }))
        return {};
    return host;
}

bool PublicIpv4(const char* value) {
    if (!value || !*value)
        return false;
    unsigned octets[4]{};
    const char* p = value;
    for (int i = 0; i < 4; ++i) {
        int digits = 0;
        while (*p >= '0' && *p <= '9') {
            if (++digits > 3 || (octets[i] = octets[i] * 10 + unsigned(*p++ - '0')) > 255)
                return false;
        }
        if (!digits || (i < 3 ? *p++ != '.' : *p != '\0'))
            return false;
    }
    return octets[0] != 0 && octets[0] != 10 && octets[0] != 127 && octets[0] < 224 &&
           !(octets[0] == 169 && octets[1] == 254) &&
           !(octets[0] == 172 && octets[1] >= 16 && octets[1] <= 31) &&
           !(octets[0] == 192 && octets[1] == 168) &&
           !(octets[0] == 100 && octets[1] >= 64 && octets[1] <= 127) &&
           !(octets[0] == 198 && (octets[1] == 18 || octets[1] == 19));
}

RelayDnsCache ParseRelayDns(const std::string& host, const std::string& body, int64_t now_us) {
    RelayDnsCache cache;
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(
        cJSON_ParseWithLength(body.data(), body.size()), cJSON_Delete);
    const auto* status = cJSON_GetObjectItem(root.get(), "Status");
    if (!cJSON_IsNumber(status) || status->valuedouble != 0)
        return cache;
    auto* questions = cJSON_GetObjectItem(root.get(), "Question");
    // AliDNS uses an object; the other common JSON DNS format uses an array.
    auto* question = cJSON_IsArray(questions) ? cJSON_GetArrayItem(questions, 0) : questions;
    const auto* name = cJSON_GetObjectItem(question, "name");
    const auto* type = cJSON_GetObjectItem(question, "type");
    if (!cJSON_IsString(name) || !name->valuestring ||
        (host != name->valuestring && host + "." != name->valuestring) || !cJSON_IsNumber(type) ||
        type->valueint != 1)
        return cache;
    int ttl_seconds = 300;
    auto* answers = cJSON_GetObjectItem(root.get(), "Answer");
    cJSON* answer = nullptr;
    cJSON_ArrayForEach (answer, answers) {
        const auto* answer_type = cJSON_GetObjectItem(answer, "type");
        const auto* data = cJSON_GetObjectItem(answer, "data");
        if (!cJSON_IsNumber(answer_type) || answer_type->valueint != 1 || !cJSON_IsString(data) ||
            !PublicIpv4(data->valuestring))
            continue;
        const auto* ttl = cJSON_GetObjectItem(answer, "TTL");
        // A one-second DNS TTL would add two TLS handshakes to every four-second
        // music poll. Keep a short retry lease; a failed connection drops it early.
        const int bounded_ttl = cJSON_IsNumber(ttl) ? std::clamp(ttl->valueint, 30, 300) : 60;
        ttl_seconds = std::min(ttl_seconds, bounded_ttl);
        cache.addresses[cache.count++] = {data->valuestring, bounded_ttl};
        if (cache.count == cache.addresses.size())
            break;
    }
    if (!cache.count)
        return {};
    cache.host = host;
    cache.expires_us = now_us + int64_t(ttl_seconds) * 1000000;
    return cache;
}

std::string HttpGetSdk(const std::string& url, const std::string& host, const std::string& ip,
                       int* status_out, size_t max_bytes, int timeout_ms, bool revalidate) {
    *status_out = 0;
    const std::string endpoint = ip.empty() ? url : "https://" + ip + url.substr(8 + host.size());
    esp_http_client_config_t config = {};
    config.url = endpoint.c_str();
    if (!ip.empty())
        config.common_name = host.c_str();  // original certificate identity and TLS SNI
    config.crt_bundle_attach = esp_crt_bundle_attach;
    config.timeout_ms = timeout_ms;
    config.disable_auto_redirect = true;
    auto cleanup = [](esp_http_client_handle_t client) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
    };
    std::unique_ptr<std::remove_pointer_t<esp_http_client_handle_t>, decltype(cleanup)> client(
        esp_http_client_init(&config), cleanup);
    if (!client)
        return {};
    if (!ip.empty())
        esp_http_client_set_header(client.get(), "Host", host.c_str());
    esp_http_client_set_header(client.get(), "Accept", "application/json");
    if (revalidate)
        esp_http_client_set_header(client.get(), "Cache-Control", "no-cache");
    if (esp_http_client_open(client.get(), 0) != ESP_OK ||
        esp_http_client_fetch_headers(client.get()) < 0)
        return {};
    *status_out = esp_http_client_get_status_code(client.get());
    if (*status_out != 200 || esp_http_client_get_content_length(client.get()) > int64_t(max_bytes))
        return {};
    std::string body;
    char buffer[1024];
    for (;;) {
        const int count = esp_http_client_read(client.get(), buffer, sizeof(buffer));
        if (count < 0 || body.size() + size_t(count) > max_bytes)
            return {};
        if (!count)
            return esp_http_client_is_complete_data_received(client.get()) ? body : std::string();
        body.append(buffer, count);
    }
}

std::string HttpGet(const std::string& url, int* status_out, size_t max_bytes = kMaxJsonBytes,
                    int timeout_ms = kTimeoutMs, bool revalidate = false) {
    std::lock_guard<std::mutex> gate(tab5_net::TransferGate());
    *status_out = 0;
    const std::string host = TunnelHost(url);
    const int64_t now = esp_timer_get_time();
    auto try_addresses = [&]() -> std::string {
        for (size_t i = 0; i < relay_dns_cache.count; ++i) {
            auto body = HttpGetSdk(url, host, relay_dns_cache.addresses[i].ip, status_out,
                                   max_bytes, timeout_ms, revalidate);
            if (*status_out != 0) {
                if (*status_out == 200) {
                    std::lock_guard<std::mutex> lock(relay_connection_mutex);
                    verified_relay_host = host;
                    verified_relay_ip = relay_dns_cache.addresses[i].ip;
                    verified_relay_until_us = esp_timer_get_time() + 300LL * 1000000;
                }
                if (i)
                    std::swap(relay_dns_cache.addresses[0], relay_dns_cache.addresses[i]);
                return body;
            }
        }
        return {};
    };
    if (!host.empty() && relay_dns_cache.host == host && relay_dns_cache.expires_us > now) {
        auto body = try_addresses();
        if (*status_out != 0)
            return body;
        relay_dns_cache = {};
    }
    // Fresh relay JSON uses the SDK's complete-response reader on custom domains.
    // Retry a dropped connection once on the same URL with the board transport.
    if (revalidate && host.empty() && url.rfind("https://", 0) == 0) {
        auto body = HttpGetSdk(url, {}, {}, status_out, max_bytes, timeout_ms, true);
        if (*status_out != 0 && (*status_out != 200 || !body.empty()))
            return body;
    }
    auto body = HttpGetDirect(url, status_out, max_bytes, timeout_ms, revalidate);
    if (*status_out != 0 || host.empty())
        return body;
    int dns_status = 0;
    auto dns_body = HttpGetDirect("https://dns.alidns.com/resolve?name=" + host + "&type=A",
                                  &dns_status, 4096, kTimeoutMs);
    if (dns_status != 200)
        return {};
    relay_dns_cache = ParseRelayDns(host, dns_body, esp_timer_get_time());
    body = try_addresses();
    if (*status_out == 200)
        ESP_LOGI(TAG, "relay recovered through HTTPS DNS (%u bytes)", unsigned(body.size()));
    return body;
}

// A periodic command poll can wait until the next tick. The SDK applies its
// timeout to TCP connect as well as reads, including the optional plain LAN probe.
std::string GetMusicCommandJson(const std::string& url, int* status, int timeout_ms) {
    if (!TunnelHost(url).empty())
        return HttpGet(url, status, kMaxJsonBytes, timeout_ms, true);
    std::lock_guard<std::mutex> gate(tab5_net::TransferGate());
    *status = 0;
    return HttpGetSdk(url, {}, {}, status, kMaxJsonBytes, timeout_ms, true);
}

std::string JsonString(cJSON* object, const char* key) {
    auto* item = cJSON_GetObjectItem(object, key);
    return cJSON_IsString(item) && item->valuestring ? item->valuestring : "";
}

// The poll task runs on a PSRAM stack, and NVS writes touch flash (cache disabled), which
// asserts on such a stack. Persist through the main task instead.
void SaveLater(const char* key, const std::string& value) {
    Application::GetInstance().Schedule([key = std::string(key), value] {
        Settings settings("museinbox", true);
        if (key == "seen")
            settings.SetInt(key, std::atoi(value.c_str()));
        else
            settings.SetString(key, value);
    });
}

}  // namespace

RelayConnection CachedRelayConnection(const std::string& url) {
    const auto host = TunnelHost(url);
    std::string ip;
    {
        std::lock_guard<std::mutex> lock(relay_connection_mutex);
        if (host.empty() || host != verified_relay_host ||
            esp_timer_get_time() >= verified_relay_until_us)
            return {url, {}};
        ip = verified_relay_ip;
    }
    return {"https://" + ip + url.substr(8 + host.size()), host};
}

Inbox& Inbox::GetInstance() {
    static Inbox instance;
    return instance;
}

void Inbox::Start(Listener listener, MusicListener music_listener) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (task_)
            return;
        listener_ = std::move(listener);
        music_listener_ = std::move(music_listener);
        Settings settings("museinbox", false);
        snapshot_.host = settings.GetString("host", kDefaultHost);
        snapshot_.url = settings.GetString("url", "");
        topic_ = settings.GetString("topic", "");
        snapshot_.seen_id = settings.GetInt("seen", 0);
        last_music_id_ = settings.GetString("music_id", "");
    }
    // HTTP + cJSON parsing need a roomy stack; keep it out of internal SRAM.
    if (xTaskCreatePinnedToCoreWithCaps(TaskEntry, "muse_inbox", 8192, this, 2, &task_, 0,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        task_ = nullptr;
        ESP_LOGE(TAG, "task create failed");
    }
}

void Inbox::RequestRefresh() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        refresh_requested_ = true;
    }
    if (task_)
        xTaskNotifyGive(task_);
}

uint32_t Inbox::RequestPodcastRefresh() {
    uint32_t id;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!task_)
            return 0;
        if (++podcast_request_id_ == 0)
            ++podcast_request_id_;
        id = podcast_request_id_;
        podcast_refresh_state_ = tab5_podcast::RefreshState::Queued;
        podcast_refresh_requested_ = true;
    }
    xTaskNotifyGive(task_);
    return id;
}

tab5_podcast::RefreshProgress Inbox::PodcastRefreshProgress() {
    std::lock_guard<std::mutex> lock(mutex_);
    return {podcast_request_id_, podcast_refresh_state_, snapshot_.episodes};
}

void Inbox::SetPodcastRefreshState(uint32_t request_id, tab5_podcast::RefreshState state) {
    if (!request_id)
        return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (request_id == podcast_request_id_)
        podcast_refresh_state_ = state;
}

void Inbox::ResolveTrack(int episode, int index, TrackCallback done) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        track_pending_ = true;
        track_title_.clear();
        track_artist_.clear();
        track_song_id_.clear();
        if (snapshot_.episodes && index >= 0) {
            for (const auto& entry : *snapshot_.episodes) {
                if (entry.id == episode && size_t(index) < entry.tracks.size()) {
                    const auto& song = entry.tracks[index];
                    track_title_.assign(song.title.data(), song.title.size());
                    track_artist_.assign(song.artist.data(), song.artist.size());
                    break;
                }
            }
        }
        track_episode_ = episode;
        track_index_ = index;
        track_done_ = std::move(done);
    }
    if (task_)
        xTaskNotifyGive(task_);
}

void Inbox::ResolveSong(const std::string& title, const std::string& artist,
                        const std::string& song_id, TrackCallback done) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        track_pending_ = true;
        track_episode_ = 0;
        track_index_ = 0;
        track_title_ = title;
        track_artist_ = artist;
        track_song_id_ = song_id;
        track_done_ = std::move(done);
    }
    if (task_)
        xTaskNotifyGive(task_);
}

namespace {
std::string SongQueryEscape(const std::string& text) {
    constexpr const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : text) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~')
            out += char(c);
        else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}
}  // namespace

void Inbox::RequestLibrary(LibraryQuery query, LibraryCallback done) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (query.op == LibraryOp::Lyrics) {
            library_lyrics_query_ = std::move(query);
            library_lyrics_callback_ = std::move(done);
        } else {
            if (query.op == LibraryOp::Resolve)
                library_lyrics_callback_ = {};
            library_query_ = std::move(query);
            library_callback_ = std::move(done);
        }
    }
    if (task_)
        xTaskNotifyGive(task_);
}

void Inbox::ServeLibraryRequest() {
    LibraryQuery q{LibraryOp::Categories};
    LibraryCallback done;
    std::string endpoint, host;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (library_callback_) {
            done = std::exchange(library_callback_, {});
            q = std::move(library_query_);
        } else if (library_lyrics_callback_) {
            done = std::exchange(library_lyrics_callback_, {});
            q = std::move(library_lyrics_query_);
        } else {
            return;
        }
        endpoint = snapshot_.url;
        host = snapshot_.host;
    }
    done(FetchLibrary(q, std::move(endpoint), host));
}

LibraryResult Inbox::FetchLibrary(const LibraryQuery& q, std::string endpoint,
                                  const std::string& host) {
    LibraryResult result;
    if (endpoint.empty()) {
        endpoint = "http://" + host + "/tab5/local";
    } else {
        const auto path = endpoint.find("/inbox/");
        if (path == std::string::npos) {
            return result;
        }
        endpoint.replace(path, 7, "/local/");
    }
    switch (q.op) {
        case LibraryOp::Categories:
            endpoint += "/categories";
            break;
        case LibraryOp::Browse:
            endpoint += "/browse?offset=" + std::to_string(q.offset) + "&limit=20";
            break;
        case LibraryOp::Search:
            endpoint += "/search";
            break;
        case LibraryOp::Resolve:
            endpoint += "/resolve";
            break;
        case LibraryOp::Lyrics:
            endpoint += "/lyrics";
            break;
    }
    bool has_query = q.op == LibraryOp::Browse;
    auto append = [&](const char* key, const std::string& value) {
        if (value.empty())
            return;
        endpoint += has_query ? '&' : '?';
        has_query = true;
        endpoint += std::string(key) + "=" + SongQueryEscape(value);
    };
    append("category", q.category);
    append("title", q.title);
    append("artist", q.artist);
    append("album", q.album);
    append("version", q.version);
    append("local_id", q.id);
    const auto body = HttpGet(endpoint, &result.status, 32 * 1024, 5000, true);
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(
        body.empty() ? nullptr : cJSON_ParseWithLength(body.data(), body.size()), cJSON_Delete);
    auto* data = root.get();
    // The shared HTTP reader retains the status but drops non-200 bodies.
    if (q.op == LibraryOp::Resolve && result.status == 409)
        result.code = "local_ambiguous";
    auto bounded = [](cJSON* obj, const char* key, size_t size) {
        auto value = JsonString(obj, key);
        return value.size() <= size ? value : std::string();
    };
    auto number = [](cJSON* obj, const char* key) {
        auto* value = cJSON_GetObjectItemCaseSensitive(obj, key);
        return cJSON_IsNumber(value) ? std::max(0, value->valueint) : 0;
    };
    auto read_item = [&](cJSON* value) {
        return LibraryItem{bounded(value, "local_id", 160), bounded(value, "title", 256),
                           bounded(value, "artist", 192),   bounded(value, "album", 256),
                           bounded(value, "version", 160),  0};
    };
    if (cJSON_IsObject(data)) {
        if (result.code.empty())
            result.code = bounded(data, "code", 64);
        result.ok = result.status == 200 && cJSON_IsTrue(cJSON_GetObjectItem(data, "ok"));
        result.total = number(data, "total");
        result.offset = number(data, "offset");
        if (result.ok && q.op == LibraryOp::Resolve) {
            const auto item = read_item(data);
            result.url = bounded(data, "url", 2048);
            result.id = item.id;
            result.ok =
                !item.id.empty() && !item.title.empty() && (q.id.empty() || item.id == q.id) &&
                (result.url.rfind("https://", 0) == 0 || result.url.rfind("http://", 0) == 0);
            result.items.push_back(item);
        } else if (result.ok && q.op == LibraryOp::Lyrics) {
            result.id = bounded(data, "local_id", 160);
            result.ok = !q.id.empty() && result.id == q.id;
            if (result.ok && cJSON_IsTrue(cJSON_GetObjectItem(data, "has_lyrics")))
                result.lrc = bounded(data, "lrc", 16 * 1024);
        } else if (result.ok) {
            const bool categories = q.op == LibraryOp::Categories;
            auto* list = cJSON_GetObjectItem(data, categories ? "categories" : "items");
            result.ok =
                cJSON_IsArray(list) && (q.op != LibraryOp::Browse || result.offset == q.offset);
            const cJSON* row = nullptr;
            cJSON_ArrayForEach (row, list) {
                if (!result.ok || result.items.size() >= (q.op == LibraryOp::Browse ? 20 : 50))
                    break;
                auto* obj = const_cast<cJSON*>(row);
                if (categories) {
                    auto name = bounded(obj, "name", 192);
                    if (!name.empty())
                        result.items.push_back(
                            {{}, std::move(name), {}, {}, {}, number(obj, "count")});
                } else {
                    auto item = read_item(obj);
                    if (!item.title.empty() && !item.id.empty())
                        result.items.push_back(std::move(item));
                }
            }
        }
    }
    return result;
}

// Inbox task: try an exact library match before asking the online resolver.
void Inbox::ServeTrackRequest() {
    int episode = 0, index = 0;
    std::string url, host, title, artist, song_id;
    TrackCallback done;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!track_pending_)
            return;
        track_pending_ = false;
        episode = track_episode_;
        index = track_index_;
        title = track_title_;
        artist = track_artist_;
        song_id = track_song_id_;
        done = std::move(track_done_);
        url = snapshot_.url;
        host = snapshot_.host;
    }
    ResolvedTrack track;
    track.episode = episode;
    track.index = index;
    track.title = title;
    track.artist = artist;
    if (!title.empty()) {
        LibraryQuery query{};
        query.op = LibraryOp::Resolve;
        query.title = title;
        query.artist = artist;
        auto local = FetchLibrary(query, url, host);
        if (local.ok && !local.items.empty()) {
            track.ok = true;
            track.http_status = local.status;
            track.local_id = std::move(local.id);
            track.title = std::move(local.items.front().title);
            track.artist = std::move(local.items.front().artist);
            track.url = std::move(local.url);
        } else if (local.status == 409 || local.status == 401 || local.status == 403 ||
                   local.status == 429) {
            track.http_status = local.status;
            track.error_code = std::move(local.code);
        }
        if (track.http_status != 0) {
            ESP_LOGI(TAG, "song lookup source=NAS http=%d episode=%d index=%d", local.status,
                     episode, index);
            if (done)
                done(track);
            return;
        }
        track.local_missing = local.status == 404;
    }
    const bool episode_track = episode > 0;
    const char* route = episode_track ? "/track" : "/song";
    std::string endpoint;
    if (url.empty()) {
        endpoint = "http://" + host + "/tab5/podcast" + route;
    } else {
        const auto path = url.find("/inbox/");
        if (path == std::string::npos) {
            if (done)
                done(track);
            return;
        }
        endpoint = url;
        endpoint.replace(path, 7, "/podcast/");
        endpoint += route;
    }
    int status = 0;
    const std::string query =
        episode_track ? "?episode=" + std::to_string(episode) + "&index=" + std::to_string(index)
                      : "?title=" + SongQueryEscape(title) + "&artist=" + SongQueryEscape(artist) +
                            (song_id.empty() ? "" : "&id=" + SongQueryEscape(song_id));
    const std::string body = HttpGet(endpoint + query, &status, 8 * 1024, 20000, true);
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(
        body.empty() ? nullptr : cJSON_ParseWithLength(body.data(), body.size()), cJSON_Delete);
    track.http_status = status;
    if (cJSON_IsObject(root.get())) {
        auto* count = cJSON_GetObjectItem(root.get(), "count");
        track.count = cJSON_IsNumber(count) ? count->valueint : 0;
        const auto resolved_title = JsonString(root.get(), "title");
        if (!resolved_title.empty())
            track.title = resolved_title;
        track.artist = JsonString(root.get(), "artist");
        track.url = JsonString(root.get(), "url");
        track.song_id = JsonString(root.get(), "song_id");
        track.error_code = JsonString(root.get(), "code");
        track.is_trial = cJSON_IsTrue(cJSON_GetObjectItem(root.get(), "is_trial"));
        track.ok = status == 200 && cJSON_IsTrue(cJSON_GetObjectItem(root.get(), "ok")) &&
                   (track.url.rfind("https://", 0) == 0 || track.url.rfind("http://", 0) == 0) &&
                   track.url.size() <= 1200 &&
                   nabo_song_favorites::TextValid(resolved_title, 256, false) &&
                   nabo_song_favorites::TextValid(track.artist, 192, true) &&
                   nabo_song_favorites::IdValid(track.song_id) &&
                   (song_id.empty() || song_id == track.song_id);
    }
    ESP_LOGI(TAG, "%s track %d/%d %s (http %d) title=%s", episode_track ? "podcast" : "named",
             episode, index, track.ok ? "ok" : "unavailable", status, title.c_str());
    if (done)
        done(track);
}

void Inbox::MarkAllSeen() {
    Snapshot copy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (snapshot_.seen_id == snapshot_.latest_id)
            return;
        snapshot_.seen_id = snapshot_.latest_id;
        Settings settings("museinbox", true);
        settings.SetInt("seen", snapshot_.seen_id);
        copy = snapshot_;
    }
    if (listener_)
        listener_(copy);
}

Snapshot Inbox::Current() {
    std::lock_guard<std::mutex> lock(mutex_);
    return snapshot_;
}

void Inbox::SetHost(const std::string& host) {
    std::string next_host = host.empty() ? kDefaultHost : host;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (snapshot_.url.empty() && snapshot_.host != next_host)
            minimum_podcast_id_ = 0;
        snapshot_.host = std::move(next_host);
        Settings settings("museinbox", true);
        settings.SetString("host", snapshot_.host);
    }
    RequestRefresh();
}

bool Inbox::SetUrl(const std::string& value) {
    std::string url = value;
    while (!url.empty() && (url.back() == '/' || url.back() == ' ' || url.back() == '\n'))
        url.pop_back();
    const auto mcp = url.find("/mcp/");
    if (mcp != std::string::npos)
        url.replace(mcp, 5, "/inbox/");
    if (url.rfind("https://", 0) != 0 || url.find("/inbox/") == std::string::npos)
        return false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (snapshot_.url != url)
            minimum_podcast_id_ = 0;
        snapshot_.url = url;
        failures_ = 0;
        Settings settings("museinbox", true);
        settings.SetString("url", url);
    }
    ESP_LOGI(TAG, "inbox url set (%u chars)", unsigned(url.size()));
    RequestRefresh();
    return true;
}

// The relay publishes its current quick-tunnel hostname to an ntfy.sh topic it told us
// about earlier. Look it up and, when it changed, rewrite the stored URL.
bool Inbox::Discover() {
    std::string topic, url;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        topic = topic_;
        url = snapshot_.url;
    }
    const auto path = url.find("/inbox/");
    if (topic.empty() || path == std::string::npos)
        return false;
    int status = 0;
    const std::string body =
        HttpGet("https://ntfy.sh/" + topic + "/json?poll=1&since=latest", &status);
    // Newline-delimited JSON; the last "message" event holds the hostname.
    std::string host;
    size_t start = 0;
    while (start < body.size()) {
        size_t end = body.find('\n', start);
        if (end == std::string::npos)
            end = body.size();
        std::unique_ptr<cJSON, decltype(&cJSON_Delete)> line(
            cJSON_ParseWithLength(body.data() + start, end - start), cJSON_Delete);
        if (line && JsonString(line.get(), "event") == "message")
            host = JsonString(line.get(), "message");
        start = end + 1;
    }
    if (host.empty() || host.find('/') != std::string::npos || host.size() > 120) {
        ESP_LOGW(TAG, "discovery: no host (http %d)", status);
        return false;
    }
    const std::string fresh = "https://" + host + url.substr(path);
    if (fresh == url)
        return false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (snapshot_.url != url)
            return false;
        snapshot_.url = fresh;
        minimum_podcast_id_ = 0;
        SaveLater("url", fresh);
    }
    ESP_LOGI(TAG, "discovery: relay moved to %s", host.c_str());
    return true;
}

bool Inbox::LanRelayUsable() const {
    return esp_timer_get_time() < lan_ok_until_us_.load(std::memory_order_relaxed);
}

void Inbox::MarkLanOk() {
    const int64_t previous = lan_ok_until_us_.exchange(esp_timer_get_time() + kLanValidUs,
                                                       std::memory_order_relaxed);
    if (esp_timer_get_time() >= previous)
        ESP_LOGI(TAG, "LAN relay reachable; audio and music commands skip the tunnel");
}

void Inbox::ReportLanFailure() {
    const int64_t now = esp_timer_get_time();
    const int64_t previous = lan_ok_until_us_.exchange(0, std::memory_order_relaxed);
    lan_retry_us_.store(now + kLanRetryUs, std::memory_order_relaxed);
    if (now < previous)
        ESP_LOGW(TAG, "LAN relay failed; using the tunnel, retry in %d s",
                 int(kLanRetryUs / 1000000));
}

bool Inbox::HasPlaybackRequest() {
    std::lock_guard<std::mutex> lock(mutex_);
    return track_pending_ || library_callback_ || library_lyrics_callback_;
}

void Inbox::TaskEntry(void* arg) { static_cast<Inbox*>(arg)->Run(); }

void Inbox::Run() {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(kFirstPollDelayMs));
    int64_t inbox_due_us = 0;
    int64_t podcast_due_us = 0;
    while (true) {
        using tab5_podcast::RefreshState;
        bool refresh_inbox, refresh_podcast;
        uint32_t request_id;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            refresh_inbox = std::exchange(refresh_requested_, false);
            refresh_podcast = std::exchange(podcast_refresh_requested_, false);
            request_id = podcast_refresh_state_ == RefreshState::Complete ? 0 : podcast_request_id_;
        }
        ServeTrackRequest();
        ServeLibraryRequest();
        const int64_t now = esp_timer_get_time();
        if (refresh_inbox)
            inbox_due_us = now;
        if (refresh_podcast)
            podcast_due_us = now;
        if (now >= podcast_due_us) {
            if (CanRefreshPodcasts()) {
                SetPodcastRefreshState(request_id, RefreshState::Fetching);
                const bool ok = PollPodcasts();
                SetPodcastRefreshState(request_id,
                                       ok ? RefreshState::Complete : RefreshState::Retrying);
                podcast_due_us = esp_timer_get_time() + int64_t(ok ? kPollSeconds : 8) * 1000000;
            } else if (request_id) {
                const bool playing = Application::GetInstance().IsExternalAudioActive();
                SetPodcastRefreshState(request_id, playing ? RefreshState::WaitingForPlayback
                                                           : RefreshState::WaitingForMemory);
            }
        }
        if (HasPlaybackRequest())
            continue;
        if (now >= inbox_due_us && !Application::GetInstance().IsExternalAudioActive()) {
            Poll();
            inbox_due_us = esp_timer_get_time() + int64_t(kPollSeconds) * 1000000;
        }
        if (HasPlaybackRequest())
            continue;
        PollMusic();
        const bool audio_active = Application::GetInstance().IsExternalAudioActive();
        const int music_wait_ms =
            audio_active
                ? tab5_playback::BackgroundPollWaitMs(
                      tab5_playback::PublishedOutputStarted().load(std::memory_order_relaxed),
                      tab5_playback::PublishedBufferedBytes().load(std::memory_order_relaxed))
                : kMusicPollMs;
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(music_wait_ms));
    }
}

bool Inbox::PollMusic() {
    std::string host, url, last_id;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        host = snapshot_.host;
        url = snapshot_.url;
        last_id = last_music_id_;
    }
    if (!url.empty() && tab5_nas_prefetch::defer_tunnel_poll.load(std::memory_order_relaxed))
        return true;
    std::string endpoint;
    if (url.empty()) {
        endpoint = "http://" + host + "/tab5/music";
    } else {
        const auto path = url.find("/inbox/");
        if (path == std::string::npos)
            return false;
        endpoint = url;
        endpoint.replace(path, 7, "/music/");
    }
    const bool audio_active = Application::GetInstance().IsExternalAudioActive();
    const bool allow_poll = tab5_playback::AllowBackgroundTunnelPoll(
        audio_active, tab5_playback::PublishedOutputStarted().load(std::memory_order_relaxed) != 0,
        tab5_playback::PublishedBufferedBytes().load(std::memory_order_relaxed));
    const auto route = tab5_playback::ChooseMusicPoll(
        audio_active, allow_poll, LanRelayUsable(),
        esp_timer_get_time() >= lan_retry_us_.load(std::memory_order_relaxed), !url.empty(),
        !host.empty());
    if (route == tab5_playback::MusicPollRoute::Skip) {
        if (!music_poll_deferred_) {
            music_poll_deferred_ = true;
            ESP_LOGI(TAG, "music poll deferred during playback buffered=%u",
                     static_cast<unsigned>(tab5_playback::PublishedBufferedBytes().load(
                         std::memory_order_relaxed)));
        }
        return true;
    }
    if (music_poll_deferred_) {
        music_poll_deferred_ = false;
        ESP_LOGI(TAG, "music poll resumed");
    }
    int status = 0;
    std::string body;
    auto take_lan = [&]() {
        body = GetMusicCommandJson("http://" + host + "/tab5/music", &status, kLanTimeoutMs);
        const bool ok = status == 200 && !body.empty() && body.front() == '{';
        if (ok) {
            MarkLanOk();
        } else {
            ReportLanFailure();
            body.clear();
            status = 0;
        }
        return ok;
    };
    bool got = false;
    if (route == tab5_playback::MusicPollRoute::LanOnly ||
        route == tab5_playback::MusicPollRoute::ProbeLanThenTunnel)
        got = take_lan();
    // LAN-only misses stay off the tunnel so a playback poll cannot open a second TLS
    // session. Idle probes still fall back, and a tunnel-only route never disables WAN.
    if (!got && route == tab5_playback::MusicPollRoute::LanOnly)
        return false;
    if (!got) {
        body = GetMusicCommandJson(endpoint, &status, kTimeoutMs);
    }
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(
        body.empty() ? nullptr : cJSON_ParseWithLength(body.data(), body.size()), cJSON_Delete);
    if (status != 200 || !cJSON_IsObject(root.get())) {
        if (++music_failures_ == 2 && !url.empty())
            Discover();
        return false;
    }
    music_failures_ = 0;
    MusicCommand command;
    command.id = JsonString(root.get(), "id");
    if (command.id.empty() || command.id == last_id)
        return true;
    command.title = JsonString(root.get(), "title");
    command.artist = JsonString(root.get(), "artist");
    command.url = JsonString(root.get(), "url");
    command.song_id = JsonString(root.get(), "song_id");
    command.continuous = cJSON_IsTrue(cJSON_GetObjectItem(root.get(), "continuous"));
    if (command.id.size() > 64 || command.title.size() > 360 || command.artist.size() > 360 ||
        command.url.size() > 1200 ||
        (command.url.rfind("https://", 0) != 0 && command.url.rfind("http://", 0) != 0) ||
        command.song_id.size() > 20 ||
        !std::all_of(command.song_id.begin(), command.song_id.end(),
                     [](char c) { return c >= '0' && c <= '9'; })) {
        ESP_LOGW(TAG, "invalid music command ignored");
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        last_music_id_ = command.id;
    }
    SaveLater("music_id", command.id);
    ESP_LOGI(TAG, "music command id=%s title=%s", command.id.c_str(), command.title.c_str());
    if (music_listener_)
        music_listener_(command);
    return true;
}

// Same relay and token as the tunnel inbox: https://<host>/inbox/<token> becomes
// https://<host>/nabo/<token>/inbox. A LAN-only setup has no token, so it has no pushes.
void Inbox::PollNabo(const std::string& url) {
    auto& store = tab5_nabo::Store::GetInstance();
    store.Load();
    store.Prune(tab5_nabo::Today());
    const auto path = url.find("/inbox/");
    if (path == std::string::npos)
        return;
    const std::string endpoint =
        url.substr(0, path) + "/nabo/" + url.substr(path + 7) + "/inbox?limit=40&since=";
    bool more = true;
    for (int page = 0; more && page < 5; ++page) {
        int status = 0;
        const std::string body =
            HttpGet(endpoint + std::to_string(store.Since()), &status, 160 * 1024, 8000, true);
        const bool ok = status == 200 && !body.empty();
        store.SetOnline(ok);
        if (!ok) {
            ESP_LOGW(TAG, "nabo push poll failed (http %d)", status);
            return;
        }
        if (store.ApplyInbox(body, &more))
            ESP_LOGI(TAG, "nabo push synced to rev %d", store.Since());
    }
}

bool Inbox::FetchPodcasts(const std::string& endpoint, tab5_podcast::EpisodeList* out) {
    if (!CanRefreshPodcasts())
        return false;
    int status = 0;
    // Avoid the original feed URL, which can return an older list through the tunnel.
    const std::string request = endpoint + "?limit=" + std::to_string(kPodcastLimit) +
                                "&refresh=" + std::to_string(esp_random());
    std::string body = HttpGet(request, &status, kMaxPodcastBytes, 8000, /*revalidate=*/true);
    // Playback may have started while HTTP was in flight. Do not parse/copy the
    // large feed into the playback working set in that case.
    if (!CanRefreshPodcasts())
        return false;
    const size_t body_bytes = body.size();
    if (!CanRefreshPodcasts(2 * body_bytes + 256 * 1024, body_bytes + 1))
        return false;
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(
        body.empty() ? nullptr : cJSON_ParseWithLength(body.data(), body.size()), cJSON_Delete);
    auto* list = root ? cJSON_GetObjectItem(root.get(), "episodes") : nullptr;
    if (status != 200 || !cJSON_IsArray(list)) {
        ESP_LOGW(TAG, "podcast fetch failed (http %d, %u bytes)", status, unsigned(body.size()));
        return false;
    }
    // cJSON owns its strings. Release the response before allocating the new
    // model, and retain headroom for bounded vectors, strings and other tasks.
    std::string().swap(body);
    if (!CanRefreshPodcasts(2 * body_bytes + 256 * 1024, body_bytes + 1)) {
        ESP_LOGW(TAG, "podcast refresh deferred: playback or low PSRAM");
        return false;
    }
    const auto advertised = cJSON_GetObjectItem(root.get(), "latest_id");
    const int latest_id = cJSON_IsNumber(advertised) ? advertised->valueint : 0;
    const auto text = [](cJSON* object, const char* key) -> std::string_view {
        const auto* value = cJSON_GetObjectItem(object, key);
        return cJSON_IsString(value) && value->valuestring ? value->valuestring : "";
    };
    out->reserve(kPodcastLimit);
    cJSON* item = nullptr;
    cJSON_ArrayForEach (item, list) {
        // A command can arrive on another task even after the response was read.
        if (Application::GetInstance().IsExternalAudioActive())
            return false;
        auto* id = cJSON_GetObjectItem(item, "id");
        if (!cJSON_IsNumber(id) || id->valueint <= 0 || out->size() >= size_t(kPodcastLimit))
            continue;
        tab5_podcast::Episode e;
        e.id = id->valueint;
        e.title = tab5_podcast::ToStr(text(item, "title"));
        e.script = tab5_podcast::ToStr(text(item, "script"));
        e.from = tab5_podcast::ToStr(text(item, "from"));
        e.time = tab5_podcast::ToStr(text(item, "time"));
        e.audio_url = tab5_podcast::ToStr(text(item, "audio_url"));
        if (!e.audio_url.empty() && e.audio_url.rfind("https://", 0) != 0 &&
            e.audio_url.rfind("http://", 0) != 0)
            e.audio_url.clear();
        e.cues = tab5_podcast::ParseTranscript(item, e.audio_url);
        auto* tracks = cJSON_GetObjectItem(item, "tracks");
        if (cJSON_IsArray(tracks))
            e.tracks.reserve(
                std::min(size_t(cJSON_GetArraySize(tracks)), tab5_podcast::kMaxTracks));
        cJSON* t = nullptr;
        cJSON_ArrayForEach (t, tracks) {
            if (e.tracks.size() >= tab5_podcast::kMaxTracks)
                break;
            tab5_podcast::Track track{tab5_podcast::ToStr(text(t, "title")),
                                      tab5_podcast::ToStr(text(t, "artist"))};
            if (!track.title.empty())
                e.tracks.push_back(std::move(track));
        }
        out->push_back(std::move(e));
    }
    std::sort(out->begin(), out->end(), [](const auto& a, const auto& b) { return a.id > b.id; });
    const int parsed_latest = out->empty() ? 0 : out->front().id;
    if ((latest_id > 0 && parsed_latest != latest_id) ||
        (out->empty() && cJSON_GetArraySize(list) > 0)) {
        ESP_LOGW(TAG, "podcast list incomplete (latest %d, parsed %d)", latest_id, parsed_latest);
        return false;
    }
    return true;
}

bool Inbox::PollPodcasts() {
    std::string url, host;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        url = snapshot_.url;
        host = snapshot_.host;
    }
    std::string endpoint;
    if (url.empty() && !host.empty())
        endpoint = "http://" + host + "/tab5/podcast";
    else if (const auto path = url.find("/inbox/"); path != std::string::npos) {
        endpoint = url;
        endpoint.replace(path, 7, "/podcast/");
    }
    auto episodes = tab5_podcast::MakeEpisodes();
    bool ok = !endpoint.empty() && FetchPodcasts(endpoint, episodes.get());
    Snapshot copy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const int latest = episodes->empty() ? 0 : episodes->front().id;
        // Keep the last good list on partial or older responses.
        ok = ok && snapshot_.host == host && snapshot_.url == url &&
             latest >= std::max(snapshot_.podcast_latest_id, minimum_podcast_id_);
        if (ok) {
            snapshot_.podcast_latest_id = latest;
            if (!snapshot_.episodes || !tab5_podcast::SameEpisodes(*snapshot_.episodes, *episodes)) {
                snapshot_.episodes = std::move(episodes);
                ESP_LOGI(TAG, "podcast latest=%d episodes=%u", latest,
                         unsigned(snapshot_.episodes->size()));
            }
        }
        snapshot_.podcast_ok = ok;
        ++snapshot_.poll_count;
        copy = snapshot_;
    }
    if (listener_)
        listener_(copy);
    return ok;
}

bool Inbox::Poll() {
    std::string host, url;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        host = snapshot_.host;
        url = snapshot_.url;
    }
    const std::string endpoint = url.empty() ? "http://" + host + "/tab5/inbox" : url;
    int status = 0;
    const std::string body = HttpGet(endpoint + "?since=0&limit=12", &status);
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(
        body.empty() ? nullptr : cJSON_ParseWithLength(body.data(), body.size()), cJSON_Delete);
    auto* list = root ? cJSON_GetObjectItem(root.get(), "messages") : nullptr;
    const bool ok = cJSON_IsArray(list);

    auto* latest = ok ? cJSON_GetObjectItem(root.get(), "latest_id") : nullptr;
    const int latest_id = cJSON_IsNumber(latest) ? latest->valueint : 0;
    const auto* podcast_latest = ok ? cJSON_GetObjectItem(root.get(), "podcast_latest_id") : nullptr;
    const int podcast_latest_id = cJSON_IsNumber(podcast_latest) ? podcast_latest->valueint : 0;
    std::string mcp_url = ok ? JsonString(root.get(), "mcp_url") : "";
    const std::string topic = ok ? JsonString(root.get(), "discovery_topic") : "";
    std::vector<Message> messages;
    if (ok) {
        cJSON* item = nullptr;
        cJSON_ArrayForEach (item, list) {
            auto* id = cJSON_GetObjectItem(item, "id");
            if (!cJSON_IsNumber(id))
                continue;
            Message m;
            m.id = id->valueint;
            m.title = JsonString(item, "title");
            m.body = JsonString(item, "body");
            m.from = JsonString(item, "from");
            m.time = JsonString(item, "time");
            messages.push_back(std::move(m));
        }
    }
    // cJSON nodes and short strings consume internal RAM. Release the inbox
    // tree before creating the podcast HTTP client's locks and parsing its feed.
    // All values used below are owning copies, including messages and URLs.
    root.reset();

    PollNabo(url);

    Snapshot copy;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!ok) {
            changed = snapshot_.ok;
            snapshot_.ok = false;
            ++failures_;
            ESP_LOGW(TAG, "poll %s failed (http %d, %u bytes)",
                     url.empty() ? host.c_str() : "tunnel", status, unsigned(body.size()));
        } else {
            changed = changed || !snapshot_.ok || latest_id != snapshot_.latest_id ||
                      messages.size() != snapshot_.messages.size() || mcp_url != snapshot_.mcp_url;
            if (latest_id < snapshot_.seen_id) {
                // The relay was reset (fresh data folder): start counting unread again.
                snapshot_.seen_id = 0;
                SaveLater("seen", "0");
            }
            failures_ = 0;
            if (snapshot_.host == host && snapshot_.url == url &&
                podcast_latest_id > minimum_podcast_id_) {
                minimum_podcast_id_ = podcast_latest_id;
                if (snapshot_.podcast_latest_id < minimum_podcast_id_)
                    podcast_refresh_requested_ = true;
            }
            if (!topic.empty() && topic != topic_) {
                topic_ = topic;
                SaveLater("topic", topic_);
            }
            snapshot_.ok = true;
            snapshot_.ever_ok = true;
            snapshot_.latest_id = latest_id;
            snapshot_.mcp_url = std::move(mcp_url);
            snapshot_.messages = std::move(messages);
            if (changed)
                ESP_LOGI(TAG, "inbox latest=%d unread=%d", latest_id, snapshot_.Unread());
        }
        copy = snapshot_;
    }
    // Publish every completed poll so a manual refresh can report its result,
    // even when the episode contents have not changed. The UI defers unchanged lists.
    if (listener_)
        listener_(copy);
    // Two failures in a row through the tunnel: the relay may have a new hostname.
    if (!ok && !url.empty() && failures_ >= 2 && Discover())
        return Poll();
    return ok;
}

}  // namespace tab5_muse
