#include "virtual_sprite/chat_window.h"
#include "virtual_sprite/panels/panel_helpers.h"
#include "virtual_sprite/layout_config.h"
#include "prosophor_core/public/config.h"
#include "media_engine/media_engine.h"
#include "common/file_utils.h"
#include "common/i18n.h"
#include "common/time_wrapper.h"
#include "platform/platform.h"
#include "providers/asr_tts_provider_factory.h"
#include "providers/tts/lvdou_tts_provider.h"
#include "virtual_sprite/voice_engine.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace prosophor {

namespace {

// 「下载 WAV」导出：后台线程用当前默认后端合成测试文本，存到
// <BaseDir>/tts_output/tts-YYYYMMDD-HHMMSS.wav 并用系统默认播放器打开。
class TtsExporter {
public:
    static TtsExporter& Instance() {
        static TtsExporter instance;
        return instance;
    }

    ~TtsExporter() {
        for (auto& t : threads_) {
            if (t.joinable()) t.join();
        }
    }

    void Start(const std::string& text) {
        if (text.empty()) return;
        auto& config = ProsophorConfig::GetInstance();
        const std::string backend_id = config.tts.default_backend_id;
        const auto it = config.tts.tts_providers.find(backend_id);
        if (it == config.tts.tts_providers.end()) {
            SetStatus("导出失败：默认后端 " + backend_id + " 未配置");
            return;
        }
        const TtsProviderConfig provider_cfg = it->second;
        SetStatus("正在合成 WAV ...");
        threads_.emplace_back([this, text, backend_id, provider_cfg]() {
            Run(text, backend_id, provider_cfg);
        });
    }

    std::string Status() {
        std::lock_guard<std::mutex> lock(mutex_);
        return status_;
    }

private:
    TtsExporter() = default;

    void SetStatus(const std::string& status) {
        std::lock_guard<std::mutex> lock(mutex_);
        status_ = status;
    }

    void Run(const std::string& text, const std::string& backend_id,
             const TtsProviderConfig& provider_cfg) {
        auto provider = TtsProviderFactory::CreateProvider(backend_id, provider_cfg);
        if (!provider) {
            SetStatus("导出失败：不支持的默认后端 " + backend_id);
            return;
        }
        TtsRequest request;
        request.text = text;
        request.voice = provider_cfg.default_voice;
        const TtsResponse response = provider->Synthesize(request);
        if (!response.success || response.pcm.empty()) {
            SetStatus("导出失败：" + (response.error_msg.empty() ? std::string("空音频")
                                                                 : response.error_msg));
            return;
        }
        const std::filesystem::path dir = ProsophorConfig::BaseDir() / "tts_output";
        EnsureDirectory(dir.string());
        const std::string stamp = SystemClock::FormatCurrentTime("%Y%m%d-%H%M%S");
        const std::filesystem::path path = dir / ("tts-" + stamp + ".wav");
        if (!WriteWav(path.string(), response.pcm, response.sample_rate)) {
            SetStatus("导出失败：写入 " + path.string());
            return;
        }
        SetStatus("已保存: " + path.string());
        Platform::OpenWithDefault(path.string());
    }

    std::mutex mutex_;
    std::string status_;
    std::vector<std::thread> threads_;   // 仅 UI 线程 emplace；析构时 join
};

// 后端下拉：候选项来自工厂（本地离线优先），选中项显示规范化后的实际后端。
// 返回 -1 = 本帧未改变选择（避免回退值在未操作时写回配置）。
int DrawBackendCombo(const char* id, const std::vector<std::string>& backends,
                     const std::string& effective) {
    std::vector<const char*> items;
    items.reserve(backends.size());
    for (const auto& b : backends) items.push_back(b.c_str());

    int selected = 0;
    for (int i = 0; i < static_cast<int>(backends.size()); ++i) {
        if (backends[static_cast<size_t>(i)] == effective) {
            selected = i;
            break;
        }
    }
    if (items.empty()) return -1;
    const bool changed = media_engine::ImGuiWidget::Combo(
        id, &selected, items.data(), static_cast<int>(items.size()));
    return changed ? selected : -1;
}

}  // namespace

void ChatWindow::RenderTtsView(int cont_x, int cont_y, int cont_w, int cont_h) {
    auto& L = I18n::Instance();
    PanelContainer f(cont_x, cont_y, cont_w, cont_h, L.Get("view_tts").c_str(), 30.0f);

    auto Lc = LayoutConfig{};
    auto& config = ProsophorConfig::GetInstance();
    float s = Spacing();
    float iy;
    {
        auto _child = PanelContainer::BeginScroll(f.a, f.btn_h);
        // 本面板用屏幕坐标布局（Card/Field 内部 SetCursorScreenPos），而 ImGui 的 Scroll
        // 只作用于流式光标 → 手动把滚动量从基准 Y 里减掉，滚动条才能带动内容
        const float scroll_y = media_engine::Scroll::GetY();
        const float base_y = f.a.y - scroll_y;
        float cx = f.a.x, cw = f.a.w - Lc.section_card_right_margin;

        // ── TTS ──
        {
            Card tts(cx, base_y + 8.0f, cw, L.Get("tab_tts").c_str(), s);
            iy = tts.Field(L.Get("tts_enabled").c_str(),
                [&](){ media_engine::ImGuiWidget::Checkbox("##tts_en", &config.tts.enabled); });

            // 默认 backend_id：role 未指定 tts.backend_id 时使用（role 自己选 provider）
            // settings 侧键名为 tts.default_backend_id
            const std::vector<std::string> provider_names =
                OrderedTtsProviders(config.tts.tts_providers);
            iy = tts.Field(L.Get("tts_default_backend").c_str(), [&](){
                float cw_half = ((cx + cw) - tts.WidgetX()) * 0.5f;
                auto _w = media_engine::ScopedItemWidth(cw_half);
                std::vector<const char*> items;
                for (const auto& name : provider_names) items.push_back(name.c_str());
                int selected = 0;
                for (int i = 0; i < (int)provider_names.size(); ++i) {
                    if (provider_names[i] == config.tts.default_backend_id) { selected = i; break; }
                }
                if (!items.empty() &&
                    media_engine::ImGuiWidget::Combo("##tts_default_backend", &selected,
                                                     items.data(), (int)items.size()))
                    config.tts.default_backend_id = provider_names[selected];
            });

            // 试听：紧跟默认后端——默认后端选谁就用谁合成（voice 用该 provider 的默认值）
            media_engine::Layout::SetCursorScreenPos(tts.WidgetX(), iy);
            static char test_text[256] = "";
            { float input_w = std::max(60.0f, ((cx + cw) - tts.WidgetX()) * 0.42f);
              auto _w = media_engine::ScopedItemWidth(input_w);
              media_engine::ImGuiWidget::InputText("##tts_test", test_text, sizeof(test_text)); }
            media_engine::Layout::SameLine();
            if (media_engine::ImGuiWidget::Button("Speak", 0, 0))
                VoiceEngine::GetInstance().Speak(test_text);   // default_backend_id + 其默认 voice
            media_engine::Layout::SameLine();
            if (media_engine::ImGuiWidget::Button(L.Get("tts_download_wav").c_str(), 0, 0))
                TtsExporter::Instance().Start(test_text);      // 合成并保存 WAV
            media_engine::Layout::SameLine();
            if (media_engine::ImGuiWidget::Button(L.Get("tts_sing").c_str(), 0, 0))
                VoiceEngine::GetInstance().Speak(test_text, "lvdou", "", "sing");
            media_engine::Layout::SameLine();
            if (media_engine::ImGuiWidget::Button(L.Get("tts_rap").c_str(), 0, 0))
                VoiceEngine::GetInstance().Speak(test_text, "lvdou", "", "rap");
            tts.Advance(30.0f * s);
            iy = tts.Y();
            // 导出 WAV 的状态（正在合成 / 已保存路径 / 失败原因）
            const std::string export_status = TtsExporter::Instance().Status();
            if (!export_status.empty()) {
                media_engine::Layout::SetCursorScreenPos(tts.ContentX() + Lc.label_row_pad, iy);
                media_engine::Text::Colored(media_engine::Colors::Gray55, export_status.c_str());
                tts.Advance(20.0f * s);
                iy = tts.Y();
            }

            // 每个 provider 自己的参数（settings.json 的 tts.tts_providers 池）
            for (const auto& name : provider_names) {
                auto& provider = config.tts.tts_providers[name];
                auto widget_id = [&](const char* suffix) {
                    return "##tts_" + name + "_" + suffix;
                };
                tts.Advance(10.0f * s);
                // 与 Field 标签同一起点（Card 背景在 cx+section_card_pad 内缩，直接画在 ContentX 会出框）
                media_engine::Layout::SetCursorScreenPos(tts.ContentX() + Lc.label_row_pad, tts.Y());
                media_engine::Text::Colored(media_engine::Colors::OrangeDeep, name.c_str());
                tts.Advance(20.0f * s);

                if (name == "edge-tts") {
                    iy = tts.Field("voice 音色", [&](){
                        float cw_half = ((cx + cw) - tts.WidgetX()) * 0.5f;
                        auto _w = media_engine::ScopedItemWidth(cw_half);
                        auto& vl = provider.voice_list;
                        std::vector<const char*> vc; for (auto& v : vl) vc.push_back(v.c_str());
                        int vi = 0; for (int i = 0; i < (int)vl.size(); ++i) { if (provider.default_voice == vl[i]) { vi = i; break; } }
                        const std::string combo_id = widget_id("voice");
                        if (!vc.empty() && media_engine::ImGuiWidget::Combo(combo_id.c_str(), &vi, vc.data(), (int)vc.size()))
                            if (vi >= 0 && vi < (int)vl.size()) provider.default_voice = vl[vi];
                    });
                } else {
                    iy = tts.Field(L.Get("tts_model_dir").c_str(), [&](){
                        float cw_half = ((cx + cw) - tts.WidgetX()) * 0.5f;
                        auto _w = media_engine::ScopedItemWidth(cw_half);
                        char buf[512];
                        std::strncpy(buf, provider.model_dir.c_str(), sizeof(buf) - 1);
                        buf[sizeof(buf) - 1] = 0;
                        const std::string input_id = widget_id("model_dir");
                        if (media_engine::ImGuiWidget::InputText(input_id.c_str(), buf, sizeof(buf)))
                            provider.model_dir = buf;
                    });
                    iy = tts.Field(L.Get("tts_speed").c_str(), [&](){
                        float cw_half = ((cx + cw) - tts.WidgetX()) * 0.5f;
                        auto _w = media_engine::ScopedItemWidth(cw_half);
                        double speed = provider.speed;
                        const std::string slider_id = widget_id("speed");
                        if (media_engine::ImGuiWidget::SliderFloat(slider_id.c_str(), &speed, 0.5f, 2.0f, "%.2f")) {
                            provider.speed = static_cast<float>(speed);
                            if (name == "lvdou") provider.preset.clear();   // 手动微调 = 自定义
                        }
                    });

                    // 绿豆 TTS：预设模板 + 变声旋钮（对应 web/js/engine.js 的 VOICES/PLAIN）
                    if (name == "lvdou") {
                        iy = tts.Field("preset 预设", [&](){
                            float cw_half = ((cx + cw) - tts.WidgetX()) * 0.5f;
                            auto _w = media_engine::ScopedItemWidth(cw_half);
                            static const char* kPresetIds[] = {
                                "", "lvdou", "whisper", "robot", "child", "uncle",
                                "giant", "elf", "drama", "sleepy", "cold", "crowd"};
                            static const char* kPresetLabels[] = {
                                "自定义", "绿豆（原声）", "悄悄话", "机器人", "小朋友",
                                "大叔", "巨人", "小精灵", "戏精", "没睡醒", "冻僵了", "一群绿豆"};
                            const int preset_count =
                                static_cast<int>(sizeof(kPresetIds) / sizeof(kPresetIds[0]));
                            int selected = 0;
                            for (int i = 1; i < preset_count; ++i) {
                                if (provider.preset == kPresetIds[i]) { selected = i; break; }
                            }
                            // 模板值写进旋钮：滑条所见即所得
                            auto write_knobs = [&provider](const LvdouVoiceParams& voice) {
                                provider.speed = voice.speed;
                                provider.pitch = voice.pitch;
                                provider.range = voice.range;
                                provider.tract = voice.tract;
                                provider.cord = voice.cord;
                                provider.air = voice.air;
                                provider.shake = voice.shake;
                                provider.crowd = voice.crowd;
                            };
                            const std::string combo_id = widget_id("preset");
                            if (media_engine::ImGuiWidget::Combo(combo_id.c_str(), &selected,
                                                                 kPresetLabels, preset_count)) {
                                provider.preset = kPresetIds[selected];
                                LvdouVoiceParams voice;
                                if (ApplyLvdouVoicePreset(provider.preset, voice)) {
                                    write_knobs(voice);
                                }
                            }
                            // 随机声音：独立按键（不在预设列表里）：掷一组随机旋钮，滑条可见
                            media_engine::Layout::SameLine();
                            const std::string random_label = "🎲 随机" + widget_id("random");
                            if (media_engine::ImGuiWidget::Button(random_label.c_str(), 0, 0)) {
                                provider.preset.clear();   // 旋钮即当前声音 = 自定义
                                LvdouVoiceParams voice;
                                RandomizeLvdouVoice(voice);
                                write_knobs(voice);
                            }
                        });
                        auto add_knob = [&](const char* field, const char* label,
                                            float lo, float hi, const char* fmt,
                                            float TtsProviderConfig::* member) {
                            iy = tts.Field(label, [&](){
                                float cw_half = ((cx + cw) - tts.WidgetX()) * 0.5f;
                                auto _w = media_engine::ScopedItemWidth(cw_half);
                                double value = provider.*member;
                                const std::string slider_id = widget_id(field);
                                if (media_engine::ImGuiWidget::SliderFloat(slider_id.c_str(), &value,
                                                                           lo, hi, fmt)) {
                                    provider.*member = static_cast<float>(value);
                                    provider.preset.clear();   // 手动微调 = 自定义
                                }
                            });
                        };
                        add_knob("pitch", "pitch 音高(半音)", -24.0f, 24.0f, "%.1f",
                                 &TtsProviderConfig::pitch);
                        add_knob("range", "range 语调起伏", 0.0f, 2.5f, "%.2f",
                                 &TtsProviderConfig::range);
                        add_knob("tract", "tract 声道", 0.5f, 1.8f, "%.2f",
                                 &TtsProviderConfig::tract);
                        add_knob("cord", "cord 声带", 0.0f, 2.0f, "%.2f",
                                 &TtsProviderConfig::cord);
                        add_knob("air", "air 气流", 0.0f, 3.0f, "%.2f",
                                 &TtsProviderConfig::air);
                        add_knob("shake", "shake 颤抖", 0.0f, 3.0f, "%.2f",
                                 &TtsProviderConfig::shake);
                        iy = tts.Field("crowd 人数", [&](){
                            float cw_half = ((cx + cw) - tts.WidgetX()) * 0.5f;
                            auto _w = media_engine::ScopedItemWidth(cw_half);
                            int crowd = provider.crowd;
                            const std::string input_id = widget_id("crowd");
                            if (media_engine::ImGuiWidget::InputInt(input_id.c_str(), &crowd)) {
                                provider.crowd = crowd < 1 ? 1 : (crowd > 64 ? 64 : crowd);
                                provider.preset.clear();
                            }
                        });
                    }
                }
            }
            iy = tts.Y();
        }

        // ── ASR ──
        iy += 30.0f * s;
        {
            Card asr(cx, iy, cw, L.Get("tab_asr").c_str(), s);
            iy = asr.Field(L.Get("tts_enabled").c_str(),
                [&](){ media_engine::ImGuiWidget::Checkbox("##asr_en", &config.asr.enabled); });
            iy = asr.Field(L.Get("asr_push_to_talk").c_str(),
                [&](){ media_engine::ImGuiWidget::Checkbox("##asr_ptt", &config.asr.push_to_talk); });
            iy = asr.Field(L.Get("asr_backend").c_str(), [&](){
                float cw_half = ((cx + cw) - asr.WidgetX()) * 0.5f;
                auto _w = media_engine::ScopedItemWidth(cw_half);
                const auto backends = AsrProviderFactory::AvailableBackends();
                const int selected = DrawBackendCombo(
                    "##asr_be", backends, AsrProviderFactory::EffectiveBackend(config.asr));
                if (selected >= 0)
                    config.asr.backend_id = backends[static_cast<size_t>(selected)];
            });

            // 所选 backend 的模型参数（settings.json 的 asr.asr_providers 池）
            const std::string effective_asr = AsrProviderFactory::EffectiveBackend(config.asr);
            auto& asr_provider = config.asr.asr_providers[effective_asr];
            if (effective_asr == "sherpa-onnx") {
                iy = asr.Field(L.Get("asr_model_dir").c_str(), [&](){
                    float cw_half = ((cx + cw) - asr.WidgetX()) * 0.5f;
                    auto _w = media_engine::ScopedItemWidth(cw_half);
                    char buf[512];
                    std::strncpy(buf, asr_provider.model_dir.c_str(), sizeof(buf) - 1);
                    buf[sizeof(buf) - 1] = 0;
                    if (media_engine::ImGuiWidget::InputText("##asr_model_dir", buf, sizeof(buf)))
                        asr_provider.model_dir = buf;
                });
                iy = asr.Field(L.Get("asr_language").c_str(), [&](){
                    float cw_half = ((cx + cw) - asr.WidgetX()) * 0.5f;
                    auto _w = media_engine::ScopedItemWidth(cw_half);
                    char buf[64];
                    std::strncpy(buf, config.asr.language.c_str(), sizeof(buf) - 1);
                    buf[sizeof(buf) - 1] = 0;
                    if (media_engine::ImGuiWidget::InputText("##asr_lang", buf, sizeof(buf)))
                        config.asr.language = buf;
                });
                iy = asr.Field(L.Get("asr_threads").c_str(), [&](){
                    float cw_half = ((cx + cw) - asr.WidgetX()) * 0.5f;
                    auto _w = media_engine::ScopedItemWidth(cw_half);
                    media_engine::ImGuiWidget::InputInt("##asr_threads", &asr_provider.num_threads);
                });
                iy = asr.Field(L.Get("asr_prefer_fp32").c_str(), [&](){
                    media_engine::ImGuiWidget::Checkbox("##asr_fp32", &asr_provider.prefer_fp32);
                });
            } else if (effective_asr == "aidvoice") {
                iy = asr.Field(L.Get("asr_model_dir").c_str(), [&](){
                    float cw_half = ((cx + cw) - asr.WidgetX()) * 0.5f;
                    auto _w = media_engine::ScopedItemWidth(cw_half);
                    char buf[512];
                    std::strncpy(buf, asr_provider.model_dir.c_str(), sizeof(buf) - 1);
                    buf[sizeof(buf) - 1] = 0;
                    if (media_engine::ImGuiWidget::InputText("##asr_model_dir", buf, sizeof(buf)))
                        asr_provider.model_dir = buf;
                });
                iy = asr.Field("echo_ms 推理窗口(ms)", [&](){
                    float cw_half = ((cx + cw) - asr.WidgetX()) * 0.5f;
                    auto _w = media_engine::ScopedItemWidth(cw_half);
                    media_engine::ImGuiWidget::InputInt("##asr_echo_ms", &asr_provider.echo_ms);
                });
                iy = asr.Field("timeout_ms 单句超时(ms)", [&](){
                    float cw_half = ((cx + cw) - asr.WidgetX()) * 0.5f;
                    auto _w = media_engine::ScopedItemWidth(cw_half);
                    media_engine::ImGuiWidget::InputInt("##asr_timeout_ms", &asr_provider.timeout_ms);
                });
                iy = asr.Field("reuse_instance 复用实例", [&](){
                    media_engine::ImGuiWidget::Checkbox("##asr_reuse", &asr_provider.reuse_instance);
                });
            }
        }
    }

    ActionBar(f.a, f.btn_h,
        [&](){ config.SaveToFile(); },
        [&](){ config = ProsophorConfig::LoadFromFile(ProsophorConfig::DefaultConfigPath()); });
}

} // namespace prosophor
