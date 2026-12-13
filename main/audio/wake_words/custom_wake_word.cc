#include "custom_wake_word.h"
#include "assets.h"
#include "audio_service.h"
#include "system_info.h"

#include <esp_log.h>
#include <esp_mn_iface.h>
#include <esp_mn_models.h>
#include <esp_mn_speech_commands.h>
#include <cJSON.h>

#include <algorithm>
#include <string>
#include <vector>

#define TAG "CustomWakeWord"

CustomWakeWord::CustomWakeWord() : wake_word_opus_() {}

CustomWakeWord::~CustomWakeWord() {
    if (multinet_model_data_ != nullptr && multinet_ != nullptr) {
        multinet_->destroy(multinet_model_data_);
        multinet_model_data_ = nullptr;
    }

    if (wake_word_encode_task_stack_ != nullptr) {
        heap_caps_free(wake_word_encode_task_stack_);
    }

    if (wake_word_encode_task_buffer_ != nullptr) {
        heap_caps_free(wake_word_encode_task_buffer_);
    }

    if (owns_models_ && models_ != nullptr) {
        esp_srmodel_deinit(models_);
    }
}

void CustomWakeWord::ParseWakenetModelConfig() {
    // Read index.json
    auto& assets = Assets::GetInstance();
    void* ptr = nullptr;
    size_t size = 0;
    if (!assets.GetAssetData("index.json", ptr, size)) {
        ESP_LOGE(TAG, "Failed to read index.json");
        return;
    }
    cJSON* root = cJSON_ParseWithLength(static_cast<char*>(ptr), size);
    if (root == nullptr) {
        ESP_LOGE(TAG, "Failed to parse index.json");
        return;
    }
    cJSON* multinet_model = cJSON_GetObjectItem(root, "multinet_model");
    if (cJSON_IsObject(multinet_model)) {
        cJSON* language = cJSON_GetObjectItem(multinet_model, "language");
        cJSON* duration = cJSON_GetObjectItem(multinet_model, "duration");
        cJSON* threshold = cJSON_GetObjectItem(multinet_model, "threshold");
        cJSON* commands = cJSON_GetObjectItem(multinet_model, "commands");
        if (cJSON_IsString(language)) {
            language_ = language->valuestring;
        }
        if (cJSON_IsNumber(duration)) {
            duration_ = duration->valueint;
        }
        if (cJSON_IsNumber(threshold)) {
            threshold_ = threshold->valuedouble;
        }
        if (cJSON_IsArray(commands)) {
            for (int i = 0; i < cJSON_GetArraySize(commands); i++) {
                cJSON* command = cJSON_GetArrayItem(commands, i);
                if (cJSON_IsObject(command)) {
                    cJSON* command_name = cJSON_GetObjectItem(command, "command");
                    cJSON* text = cJSON_GetObjectItem(command, "text");
                    cJSON* action = cJSON_GetObjectItem(command, "action");
                    if (cJSON_IsString(command_name) && cJSON_IsString(text) &&
                        cJSON_IsString(action)) {
                        commands_.push_back(
                            {command_name->valuestring, text->valuestring, action->valuestring});
                        ESP_LOGI(TAG, "Command: %s, Text: %s, Action: %s",
                                 command_name->valuestring, text->valuestring, action->valuestring);
                    }
                }
            }
        }
    }
    cJSON_Delete(root);
}

bool CustomWakeWord::Initialize(AudioCodec* codec, srmodel_list_t* models_list) {
    codec_ = codec;
    commands_.clear();

    if (models_list == nullptr) {
        language_ = "cn";
        models_ = esp_srmodel_init("model");
        owns_models_ = models_ != nullptr;
#ifdef CONFIG_CUSTOM_WAKE_WORD
        threshold_ = CONFIG_CUSTOM_WAKE_WORD_THRESHOLD / 100.0f;
        {
            // Several wake phrases may be separated by ';' (display texts likewise).
            auto split = [](const std::string& text) {
                std::vector<std::string> parts;
                size_t start = 0;
                while (start <= text.size()) {
                    size_t end = text.find(';', start);
                    if (end == std::string::npos)
                        end = text.size();
                    if (end > start)
                        parts.push_back(text.substr(start, end - start));
                    start = end + 1;
                }
                return parts;
            };
            const auto words = split(CONFIG_CUSTOM_WAKE_WORD);
            const auto texts = split(CONFIG_CUSTOM_WAKE_WORD_DISPLAY);
            for (size_t i = 0; i < words.size(); ++i) {
                const std::string text =
                    texts.empty() ? words[i] : texts[std::min(i, texts.size() - 1)];
                commands_.push_back({words[i], text, "wake"});
            }
        }
#endif
    } else {
        models_ = models_list;
        ParseWakenetModelConfig();
    }

    if (models_ == nullptr || models_->num == -1) {
        ESP_LOGE(TAG, "Failed to initialize wakenet model");
        return false;
    }

    // 初始化 multinet (命令词识别)
    mn_name_ = esp_srmodel_filter(models_, ESP_MN_PREFIX, language_.c_str());
    if (mn_name_ == nullptr) {
        ESP_LOGW(TAG, "Language '%s' multinet not found, falling back to any multinet model",
                 language_.c_str());
        mn_name_ = esp_srmodel_filter(models_, ESP_MN_PREFIX, NULL);
    }
    if (mn_name_ == nullptr) {
        ESP_LOGE(TAG, "Failed to initialize multinet, mn_name is nullptr");
        ESP_LOGI(TAG,
                 "Please refer to https://pcn7cs20v8cr.feishu.cn/wiki/CpQjwQsCJiQSWSkYEvrcxcbVnwh "
                 "to add custom wake word");
        return false;
    }

    multinet_ = esp_mn_handle_from_name(mn_name_);
    if (multinet_ == nullptr || commands_.empty()) {
        ESP_LOGE(TAG, "No usable MultiNet model or commands");
        return false;
    }
    multinet_model_data_ = multinet_->create(mn_name_, duration_);
    if (multinet_model_data_ == nullptr) {
        ESP_LOGE(TAG, "Failed to create MultiNet detector");
        return false;
    }
    const int chunk_samples = multinet_->get_samp_chunksize(multinet_model_data_);
    if (chunk_samples <= 0 || chunk_samples > kSampleRate ||
        !recognition_history_.Initialize(kHistorySamples)) {
        ESP_LOGE(TAG, "Failed to initialize bounded MultiNet audio history");
        return false;
    }
    chunk_samples_ = static_cast<size_t>(chunk_samples);
    multinet_->set_det_threshold(multinet_model_data_, threshold_);
    input_buffer_.reserve(chunk_samples_);
    history_chunk_.resize(chunk_samples_);
    esp_mn_commands_clear();
    for (int i = 0; i < commands_.size(); i++) {
        esp_mn_commands_add(i + 1, commands_[i].command.c_str());
    }
    esp_mn_commands_update();

    multinet_->print_active_speech_commands(multinet_model_data_);
#if CONFIG_SEND_WAKE_WORD_DATA
    if (!wake_word_audio_cache_.Initialize(16000 * 2)) {
        ESP_LOGW(TAG, "Wake-word audio upload disabled: PSRAM cache allocation failed");
    }
#endif
    return true;
}

void CustomWakeWord::OnWakeWordDetected(
    std::function<void(const std::string& wake_word)> callback) {
    wake_word_detected_callback_ = callback;
}

void CustomWakeWord::Start() { running_ = true; }

void CustomWakeWord::Stop() {
    running_ = false;

    std::lock_guard<std::mutex> lock(input_buffer_mutex_);
    input_buffer_.clear();
    reset_pending_ = true;
}

void CustomWakeWord::Feed(const std::vector<int16_t>& data) {
    FeedSamples(data.data(), data.size(), false, true);
}

void CustomWakeWord::FeedMono(const int16_t* data, size_t samples, bool speech) {
    FeedSamples(data, samples, true, speech);
}

void CustomWakeWord::ResetDetection() {
    // Only the feed owner touches the model. Do not clean an already
    // empty decoder again at the next VAD edge or following a timeout.
    if (session_samples_ != 0)
        multinet_->clean(multinet_model_data_);
    input_buffer_.clear();
    session_active_ = false;
    session_samples_ = 0;
    silence_samples_ = 0;
}

bool CustomWakeWord::BeginDetection() {
    const bool continuing = session_active_;
    const auto trailing_silence = silence_samples_;
    ResetDetection();
    if (continuing)
        silence_samples_ = trailing_silence;
    session_active_ = true;
    ++windows_total_;
    // Replay the preceding audio so VAD latency and a window boundary cannot
    // discard the beginning of "ni hao Nabo". The history is fixed-size PSRAM.
    const size_t history_samples = recognition_history_.Size();
    // Keep overlap under half a window. An unbounded replay burst
    // starves AFE fetch and can itself span another command timeout.
    const size_t overlap = continuing ? kSampleRate : kVadHistorySamples;
    const size_t replay_samples = std::min({history_samples, overlap, WindowSamples() / 2});
    for (size_t offset = history_samples - replay_samples; offset < history_samples && running_;) {
        const size_t count =
            recognition_history_.Read(offset, history_chunk_.data(), chunk_samples_);
        if (count == 0) {
            break;
        }
        offset += count;
        input_buffer_.insert(input_buffer_.end(), history_chunk_.begin(),
                             history_chunk_.begin() + count);
        if (input_buffer_.size() == chunk_samples_ && DetectBufferedChunk()) {
            return true;
        }
    }
    return false;
}

bool CustomWakeWord::DetectBufferedChunk() {
    const esp_mn_state_t state = multinet_->detect(multinet_model_data_, input_buffer_.data());
    session_samples_ += chunk_samples_;
    decoded_samples_total_ += chunk_samples_;
    input_buffer_.clear();
    bool detected = false;
    if (state == ESP_MN_STATE_DETECTED) {
        const auto* result = multinet_->get_results(multinet_model_data_);
        if (result != nullptr) {
            const int count = std::clamp(result->num, 0, ESP_MN_RESULT_MAX_NUM);
            for (int i = 0; i < count && running_; ++i) {
                const int id = result->command_id[i];
                if (id <= 0 || static_cast<size_t>(id) > commands_.size()) {
                    ESP_LOGW(TAG, "Ignoring invalid MultiNet command ID: %d", id);
                    continue;
                }
                const auto& command = commands_[id - 1];
                if (command.action == "wake") {
                    ESP_LOGI(TAG, "Custom wake word detected: command_id=%d, text=%s, prob=%f", id,
                             command.text.c_str(), result->prob[i]);
                    last_detected_wake_word_ = command.text;
                    running_ = false;
                    reset_pending_ = true;
                    detected = true;
                }
            }
        }
    }
    if (state == ESP_MN_STATE_DETECTED || state == ESP_MN_STATE_TIMEOUT) {
        multinet_->clean(multinet_model_data_);
        session_samples_ = 0;
    }
    return detected;
}

void CustomWakeWord::FeedSamples(const int16_t* data, size_t samples, bool mono, bool speech) {
    if (multinet_model_data_ == nullptr || data == nullptr || samples == 0 || chunk_samples_ == 0) {
        return;
    }

    std::unique_lock<std::mutex> lock(input_buffer_mutex_);
    // Check running state inside lock to avoid TOCTOU race with Stop()
    if (!running_) {
        return;
    }
    if (reset_pending_) {
        ResetDetection();
        recognition_history_.Clear();
#if CONFIG_SEND_WAKE_WORD_DATA
        wake_word_audio_cache_.Clear();
#endif
        reset_pending_ = false;
    }

    // MultiNet is a command decoder, not a continuously running WakeNet.
    // Keep silence out of it and bound speech-like background noise as well.
    bool detected = false;
    const size_t channels = mono ? 1 : std::max(1, codec_->input_channels());
    input_samples_total_ += (samples + channels - 1) / channels;
    for (size_t offset = 0; offset < samples && running_;) {
        if (input_buffer_.empty() && ((!session_active_ && speech) ||
                                      (session_active_ && session_samples_ >= WindowSamples()))) {
            if (BeginDetection()) {
                detected = true;
                break;
            }
        }
        const size_t count = std::min(chunk_samples_ - input_buffer_.size(),
                                      (samples - offset + channels - 1) / channels);
        const size_t previous_size = input_buffer_.size();
        for (size_t i = 0; i < count; ++i) {
            input_buffer_.push_back(data[offset + i * channels]);
        }
        offset += std::min(samples - offset, count * channels);
        const int16_t* appended = input_buffer_.data() + previous_size;
        recognition_history_.Store(appended, count);
#if CONFIG_SEND_WAKE_WORD_DATA
        wake_word_audio_cache_.Store(appended, count);
#endif
        if (!session_active_) {
            input_buffer_.clear();
            continue;
        }
        silence_samples_ = speech ? 0 : silence_samples_ + count;
        if (input_buffer_.size() == chunk_samples_ && DetectBufferedChunk()) {
            detected = true;
            break;
        }
        if (!speech && silence_samples_ >= kSilenceSamples) {
            ResetDetection();
        }
    }
    // Application callbacks may stop/restart detection. Never invoke them while
    // holding the input/decoder lock.
    const int64_t now = esp_timer_get_time();
    if (now - diagnostics_at_us_ >= 60000000) {
        diagnostics_at_us_ = now;
        ESP_LOGI(
            TAG,
            "MultiNet activity: input=%lus decoded=%lus windows=%lu internal_free=%u stack_free=%u",
            static_cast<unsigned long>(input_samples_total_ / kSampleRate),
            static_cast<unsigned long>(decoded_samples_total_ / kSampleRate),
            static_cast<unsigned long>(windows_total_),
            heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
            static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
    }
    const std::string wake_word = detected ? last_detected_wake_word_ : std::string();
    lock.unlock();
    if (detected && wake_word_detected_callback_) {
        wake_word_detected_callback_(wake_word);
    }
}

size_t CustomWakeWord::GetFeedSize() {
    if (multinet_model_data_ == nullptr) {
        return 0;
    }
    return multinet_->get_samp_chunksize(multinet_model_data_);
}

void CustomWakeWord::EncodeWakeWordData() {
    const size_t stack_size = 4096 * 7;
    wake_word_opus_.clear();
    if (wake_word_encode_task_stack_ == nullptr) {
        wake_word_encode_task_stack_ =
            (StackType_t*)heap_caps_malloc(stack_size, MALLOC_CAP_SPIRAM);
        assert(wake_word_encode_task_stack_ != nullptr);
    }
    if (wake_word_encode_task_buffer_ == nullptr) {
        wake_word_encode_task_buffer_ =
            (StaticTask_t*)heap_caps_malloc(sizeof(StaticTask_t), MALLOC_CAP_INTERNAL);
        assert(wake_word_encode_task_buffer_ != nullptr);
    }

    wake_word_encode_task_ = xTaskCreateStatic(
        [](void* arg) {
            auto this_ = (CustomWakeWord*)arg;
            {
                auto start_time = esp_timer_get_time();
                // Create encoder
                esp_opus_enc_config_t opus_enc_cfg = AS_OPUS_ENC_CONFIG();
                void* encoder_handle = nullptr;
                auto ret = esp_opus_enc_open(&opus_enc_cfg, sizeof(esp_opus_enc_config_t),
                                             &encoder_handle);
                if (encoder_handle == nullptr) {
                    ESP_LOGE(TAG, "Failed to create audio encoder, error code: %d", ret);
                    this_->wake_word_audio_cache_.Clear();
                    std::lock_guard<std::mutex> lock(this_->wake_word_mutex_);
                    this_->wake_word_opus_.push_back(std::vector<uint8_t>());
                    this_->wake_word_cv_.notify_all();
                    vTaskDelete(nullptr);
                    return;
                }
                // Get frame size
                int frame_size = 0;
                int outbuf_size = 0;
                esp_opus_enc_get_frame_size(encoder_handle, &frame_size, &outbuf_size);
                frame_size = frame_size / sizeof(int16_t);
                // Encode all PCM data
                int packets = 0;
                std::vector<int16_t> in_buffer(frame_size);
                esp_audio_enc_in_frame_t in = {};
                esp_audio_enc_out_frame_t out = {};
                const size_t cached_samples = this_->wake_word_audio_cache_.Size();
                for (size_t offset = 0; offset + static_cast<size_t>(frame_size) <= cached_samples;
                     offset += frame_size) {
                    if (this_->wake_word_audio_cache_.Read(offset, in_buffer.data(), frame_size) !=
                        static_cast<size_t>(frame_size)) {
                        break;
                    }
                    std::vector<uint8_t> opus_buf(outbuf_size);
                    in.buffer = reinterpret_cast<uint8_t*>(in_buffer.data());
                    in.len = frame_size * sizeof(int16_t);
                    out.buffer = opus_buf.data();
                    out.len = outbuf_size;
                    out.encoded_bytes = 0;
                    ret = esp_opus_enc_process(encoder_handle, &in, &out);
                    if (ret == ESP_AUDIO_ERR_OK) {
                        std::lock_guard<std::mutex> lock(this_->wake_word_mutex_);
                        this_->wake_word_opus_.emplace_back(opus_buf.data(),
                                                            opus_buf.data() + out.encoded_bytes);
                        this_->wake_word_cv_.notify_all();
                        packets++;
                    } else {
                        ESP_LOGE(TAG, "Failed to encode audio, error code: %d", ret);
                    }
                }
                this_->wake_word_audio_cache_.Clear();
                // Close encoder
                esp_opus_enc_close(encoder_handle);
                auto end_time = esp_timer_get_time();
                ESP_LOGI(TAG, "Encode wake word opus %d packets in %ld ms", packets,
                         (long)((end_time - start_time) / 1000));

                std::lock_guard<std::mutex> lock(this_->wake_word_mutex_);
                this_->wake_word_opus_.push_back(std::vector<uint8_t>());
                this_->wake_word_cv_.notify_all();
            }
            vTaskDelete(NULL);
        },
        "encode_wake_word", stack_size, this, 2, wake_word_encode_task_stack_,
        wake_word_encode_task_buffer_);
}

bool CustomWakeWord::GetWakeWordOpus(std::vector<uint8_t>& opus) {
    std::unique_lock<std::mutex> lock(wake_word_mutex_);
    wake_word_cv_.wait(lock, [this]() { return !wake_word_opus_.empty(); });
    opus.swap(wake_word_opus_.front());
    wake_word_opus_.pop_front();
    return !opus.empty();
}
