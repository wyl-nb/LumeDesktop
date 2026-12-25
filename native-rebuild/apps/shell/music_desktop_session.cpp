#include "apps/shell/music_desktop_session.h"

#include "core/widget/widget_preferences_store.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/music_desktop_controls.h"
#include "vendor/nlohmann/json.hpp"

#include <set>
#include <utility>

namespace lume::shell {
namespace {

using Json = nlohmann::json;
using platform::windows::DesktopLyricStyle;
using platform::windows::MusicDesktopControls;
using platform::windows::WidgetTextAlign;

const char* AlignmentName(WidgetTextAlign value) {
    switch (value) {
        case WidgetTextAlign::Left: return "left";
        case WidgetTextAlign::Right: return "right";
        default: return "center";
    }
}
std::optional<WidgetTextAlign> Alignment(const Json& value) {
    if (value == "left") return WidgetTextAlign::Left;
    if (value == "center") return WidgetTextAlign::Center;
    if (value == "right") return WidgetTextAlign::Right;
    return {};
}
bool InRange(const Json& value, int minimum, int maximum) {
    return value.is_number_integer() && value >= minimum && value <= maximum;
}
Json EncodeLyrics(const DesktopLyricStyle& value) {
    return {{"fontSize", value.fontSize}, {"color", value.color}, {"alignment", AlignmentName(value.alignment)}};
}
std::optional<DesktopLyricStyle> DecodeLyrics(const Json& value) {
    if (!value.is_object() || value.size() != 3 || !value.contains("fontSize") || !value.contains("color") ||
        !value.contains("alignment") || !InRange(value["fontSize"], DesktopLyricStyle::MinSize, DesktopLyricStyle::MaxSize) ||
        !InRange(value["color"], 0, 0xffffff)) return {};
    const auto align = Alignment(value["alignment"]);
    if (!align) return {};
    return DesktopLyricStyle{value["fontSize"].get<int>(), value["color"].get<std::uint32_t>(), *align};
}
using platform::windows::WidgetAction;

struct Message {
    enum class Action { Snapshot, Enabled, Material, FontSize, Color, Alignment };
    Action action = Action::Snapshot;
    bool value = false;
    WidgetAction material = WidgetAction::Liquid;
    int number = 0;
    WidgetTextAlign alignment = WidgetTextAlign::Center;
};

std::optional<Message> Parse(const std::wstring& input) {
    if (input.empty() || input.size() > 1024 || input.find(L'\0') != std::wstring::npos) return {};
    try {
        struct Invalid {};
        std::set<std::string> keys;
        const auto json = Json::parse(input.begin(), input.end(),
            [&](int depth, Json::parse_event_t event, Json& value) {
                if (depth > 1 || event == Json::parse_event_t::array_start ||
                    (event == Json::parse_event_t::object_start && depth != 0)) throw Invalid{};
                if (event == Json::parse_event_t::key &&
                    (!keys.insert(value.get<std::string>()).second || keys.size() > 4)) throw Invalid{};
                return true;
            });
        if (!json.is_object() || !json.contains("version") ||
            !json["version"].is_number_integer() || json["version"] != 1 ||
            !json.contains("scope") || json["scope"] != "music-desktop" ||
            !json.contains("action")) return {};
        if (json["action"] == "snapshot" && json.size() == 3) return Message{};
        if (json["action"] == "setEnabled" && json.size() == 4 &&
            json.contains("value") && json["value"].is_boolean())
            return Message{Message::Action::Enabled, json["value"].get<bool>()};
        if (json.size() == 4 && json.contains("value")) {
            const auto& value = json["value"];
            const auto& action = json["action"];
            if (action == "setFontSize" && InRange(value, DesktopLyricStyle::MinSize, DesktopLyricStyle::MaxSize))
                return Message{Message::Action::FontSize, false, WidgetAction::Liquid, value.get<int>()};
            if (action == "setLyricColor" && InRange(value, 0, 0xffffff))
                return Message{Message::Action::Color, false, WidgetAction::Liquid, value.get<int>()};
            if (action == "setLyricAlignment") {
                if (const auto align = Alignment(value))
                    return Message{Message::Action::Alignment, false, WidgetAction::Liquid, 0, *align};
            }
        }
        if (json["action"] == "setMaterial" && json.size() == 4 && json.contains("value")) {
            const auto& value = json["value"];
            if (value == "liquid-glass") return Message{Message::Action::Material, false, WidgetAction::Liquid};
            if (value == "frosted-glass") return Message{Message::Action::Material, false, WidgetAction::Frosted};
            if (value == "acrylic") return Message{Message::Action::Material, false, WidgetAction::Acrylic};
        }
    } catch (...) {}
    return {};
}

struct Applying {
    bool& flag;
    explicit Applying(bool& value) : flag(value) { flag = true; }
    ~Applying() { flag = false; }
};

const char* LoadStatus(widget::LoadState state) {
    switch (state) {
    case widget::LoadState::Fresh: return "fresh";
    case widget::LoadState::Loaded: return "loaded";
    case widget::LoadState::Recovered: return "recovered";
    case widget::LoadState::Failed: return "failed";
    }
    return "failed";
}

} // namespace

struct MusicDesktopSession::Impl {
    Impl(HINSTANCE instance, MusicDesktopSessionOptions options, CommandHandler commandHandler,
         std::function<void()> openSettings)
        : options(std::move(options)), commandHandler(std::move(commandHandler)),
          openSettings(std::move(openSettings)),
          files(this->options.files ? *this->options.files : localFiles),
          store(files, MusicDesktopControls::Limits),
          controls(instance, [this](const auto& command) {
              if (stopped || this->options.verification || !this->commandHandler) return;
              const auto callback = this->commandHandler;
              callback(command);
          }, [this](WidgetAction action, const auto& value) {
              Native(action, value);
              NotifyChanged();
          }, this->options.wake, MusicDesktopControls::Presentation::Lyrics) {
        if (this->options.glassScope) controls.SetGlassScope(this->options.glassScope);
        notifiedState = State();
    }

    ~Impl() {
        options.notify = {};
        Shutdown();
    }

    void NotifyChanged() {
        if (applying) return;
        const auto current = State();
        if (notifiedState == current) return;
        notifiedState = current;
        if (!options.notify) return;
        const auto callback = options.notify;
        try { callback(current); } catch (...) {}
    }

    bool Runtime(const widget::Preferences& value) noexcept {
        try {
            if (options.verification || !value.enabled) {
                controls.Hide();
                auto hidden = value;
                hidden.enabled = false;
                return controls.Configure(hidden);
            }
            if (!controls.Configure(value)) return false;
            if (controls.Visible() || controls.Show()) return true;
            controls.Hide();
        } catch (...) {}
        return false;
    }

    std::string StylePath() const {
        return options.lyricsPath.empty() ? options.path + ".lyrics.json" : options.lyricsPath;
    }
    bool ReloadLyrics() {
        const auto path = StylePath();
        DesktopLyricStyle next;
        if (files.Exists(path)) {
            std::string text;
            if (!files.ReadBounded(path, 1024, text)) return false;
            const auto data = Json::parse(text, nullptr, false);
            if (!data.is_object() || data.size() != 2 || !data.contains("version") ||
                !InRange(data["version"], 1, 1) || !data.contains("lyrics")) return false;
            const auto decoded = DecodeLyrics(data["lyrics"]);
            if (!decoded) return false;
            next = *decoded;
        }
        if (!controls.ConfigureLyrics(next)) return false;
        lyrics = next;
        return true;
    }
    bool SaveLyrics(const DesktopLyricStyle& next) {
        Applying guard(applying);
        if (options.path.empty() || options.path.find('\0') != std::string::npos) {
            error = "path";
            return false;
        }
        if (!controls.ConfigureLyrics(next)) {
            error = "runtime";
            return false;
        }
        const auto path = StylePath();
        const auto temp = path + ".tmp";
        const auto data = Json{{"version", 1}, {"lyrics", EncodeLyrics(next)}}.dump();
        bool saved = false;
        try { saved = files.Write(temp, data) && files.Rename(temp, path); } catch (...) {}
        if (!saved) {
            try { files.Remove(temp); } catch (...) {}
            error = controls.ConfigureLyrics(lyrics) ? "save" : "rollback";
            return false;
        }
        lyrics = next;
        error.clear();
        return true;
    }

    bool Restore() {
        if (stopped || applying) return false;
        if (restored) return restoreOk;
        Applying guard(applying);
        restored = true;
        error.clear();
        if (options.path.empty() || options.path.find('\0') != std::string::npos) {
            load = widget::LoadState::Failed;
            error = "path";
            return false;
        }
        try {
            const auto loaded = store.Load(options.path);
            prefs = loaded.value;
            load = loaded.state;
        } catch (...) {
            load = widget::LoadState::Failed;
        }
        bool styleOk = false;
        try { styleOk = ReloadLyrics(); } catch (...) {}
        if (load == widget::LoadState::Failed || !styleOk) error = "load";
        bool mediaOk = true;
        if (!options.verification && options.mediaControls) {
            mediaOk = SUCCEEDED(controls.EnableSystemMediaControls());
            if (!mediaOk && error.empty()) error = "smtc";
        }
        const bool runtimeOk = Runtime(prefs);
        if (!runtimeOk) {
            controls.Hide();
            error = "runtime";
        }
        restoreOk = load != widget::LoadState::Failed && styleOk && mediaOk && runtimeOk;
        return restoreOk;
    }

    bool Apply(widget::Preferences next) {
        if (stopped || applying || !restored) return false;
        Applying guard(applying);
        if (options.path.empty() || options.path.find('\0') != std::string::npos) {
            error = "path";
            return false;
        }
        const auto previous = prefs;
        if (!widget::Valid(next, MusicDesktopControls::Limits) || !Runtime(next)) {
            error = Runtime(previous) ? "runtime" : "rollback";
            return false;
        }
        if (!options.verification && next.enabled) next = controls.PreferredBounds();
        bool saved = false;
        try {
            saved = options.path.find('\0') == std::string::npos && store.Save(options.path, next);
        } catch (...) {}
        if (!saved) {
            error = Runtime(previous) ? "save" : "rollback";
            return false;
        }
        prefs = next;
        load = widget::LoadState::Loaded;
        error.clear();
        return true;
    }

    void Native(WidgetAction action, const widget::Preferences& value) {
        if (stopped || applying || !restored) return;
        switch (action) {
        case WidgetAction::Settings:
            if (openSettings) {
                const auto callback = openSettings;
                try { callback(); } catch (...) { error = "settings"; }
            }
            return;
        case WidgetAction::Close:
        case WidgetAction::Bounds:
        case WidgetAction::Reset:
        case WidgetAction::Lock:
        case WidgetAction::Liquid:
        case WidgetAction::Frosted:
        case WidgetAction::Acrylic:
            // The controls already applied the native action. prefs stays the
            // last committed value until persistence succeeds, for rollback.
            Apply(value);
            return;
        case WidgetAction::Refresh: return;
        case WidgetAction::Solid:
        case WidgetAction::Transparent: return;
        case WidgetAction::Create:
            if (options.create) {
                const auto callback = options.create;
                try { callback(); } catch (...) {}
            }
            return;
        }
    }

    void SetMaterialSelectionHandler(NativeMaterialSelectionHandler handler) {
        materialSelection = std::move(handler);
        if (!materialSelection) { controls.SetMaterialSelectionHandler({}); return; }
        controls.SetMaterialSelectionHandler([this](WidgetAction material, HWND source) {
            if (stopped || applying || !restored) return;
            const auto request = materialSelection;
            if (request) request({NativeMaterialTarget::MusicDesktop, material == WidgetAction::Frosted,
                                  {}, source, material == WidgetAction::Acrylic});
        });
    }

    std::optional<std::wstring> HandleMaterialSelection(const NativeMaterialRequest& request) {
        if (stopped || applying || !restored || request.target != NativeMaterialTarget::MusicDesktop ||
            !request.id.empty() || !request.source || !IsWindow(request.source) ||
            controls.Handle() != request.source || !controls.Visible()) return {};
        auto next = prefs;
        next.frosted = request.frosted && !request.acrylic;
        next.acrylic = request.acrylic;
        const bool saved = Apply(next);
        return State(true, saved);
    }

    std::wstring State(bool applied = false, bool saved = false) const {
        const bool registered = !stopped && controls.SystemMediaControlsEnabled();
        const bool mediaFailed = !stopped && !options.verification && options.mediaControls && restored &&
                                 FAILED(controls.SystemMediaResult());
        const char* mediaStatus = stopped ? "stopped" : !restored ? "not-restored" :
            options.verification ? "verification" : mediaFailed ? "failed" :
            registered ? "ready" : "inactive";
        const auto text = Json{
            {"version", 1}, {"type", "music-desktop-state"},
            {"enabled", prefs.enabled}, {"running", Running()}, {"stopped", stopped},
            {"locked", prefs.locked}, {"material", prefs.acrylic ? "acrylic" : prefs.frosted ? "frosted-glass" : "liquid-glass"},
            {"width", prefs.width}, {"height", prefs.height}, {"lyrics", EncodeLyrics(lyrics)},
            {"loadStatus", restored ? LoadStatus(load) : "not-restored"},
            {"error", error.empty() && mediaFailed ? "smtc" : error},
            {"smtc", {{"registered", registered}, {"status", mediaStatus}}},
            {"result", applied ? "applied" : "snapshot"}, {"saved", saved}
        }.dump();
        // Only fixed ASCII fields/enums and numbers are exposed, never paths,
        // source URIs, metadata, HRESULTs or exception messages.
        return {text.begin(), text.end()};
    }

    std::optional<std::wstring> HandleMessage(const std::wstring& input) {
        const auto message = Parse(input);
        if (!message) return {};
        if (message->action == Message::Action::Snapshot) return State();
        if (stopped || applying) return {};
        if (!restored) {
            error = "not-restored";
            return State(true, false);
        }
        auto style = lyrics;
        switch (message->action) {
        case Message::Action::FontSize: style.fontSize = message->number; break;
        case Message::Action::Color: style.color = static_cast<std::uint32_t>(message->number); break;
        case Message::Action::Alignment: style.alignment = message->alignment; break;
        default: break;
        }
        if (message->action == Message::Action::FontSize || message->action == Message::Action::Color ||
            message->action == Message::Action::Alignment) {
            const bool saved = SaveLyrics(style);
            if (saved && options.lyricsChanged) options.lyricsChanged();
            return State(true, saved);
        }
        auto next = prefs;
        if (message->action == Message::Action::Enabled) next.enabled = message->value;
        else {
            const auto request = materialSelection;
            if (request && controls.Visible()) {
                request({NativeMaterialTarget::MusicDesktop, message->material == WidgetAction::Frosted,
                         {}, controls.Handle(), message->material == WidgetAction::Acrylic});
                return std::wstring{}; // The material dispatcher owns the reply.
            }
            next.frosted = message->material == WidgetAction::Frosted;
            next.acrylic = message->material == WidgetAction::Acrylic;
        }
        const bool saved = Apply(next);
        return State(true, saved);
    }

    bool Running() const { return !stopped && controls.Visible(); }
    void Shutdown() {
        if (stopped) return;
        stopped = true;
        controls.Shutdown();
    }

    MusicDesktopSessionOptions options;
    CommandHandler commandHandler;
    std::function<void()> openSettings;
    NativeMaterialSelectionHandler materialSelection;
    platform::windows::LocalSettingsFileStore localFiles;
    settings::IFileStore& files;
    widget::PreferencesStore store;
    DesktopLyricStyle lyrics;
    widget::Preferences prefs = widget::Defaults(MusicDesktopControls::Limits);
    widget::LoadState load = widget::LoadState::Fresh;
    bool stopped = false, applying = false, restored = false, restoreOk = false;
    std::string error;
    std::wstring notifiedState;
    MusicDesktopControls controls;
};

MusicDesktopSession::MusicDesktopSession(HINSTANCE instance, MusicDesktopSessionOptions options,
    CommandHandler commandHandler, std::function<void()> openSettings)
    : impl_(std::make_unique<Impl>(instance, std::move(options),
        std::move(commandHandler), std::move(openSettings))) {}
MusicDesktopSession::~MusicDesktopSession() = default;
void MusicDesktopSession::SetMaterialSelectionHandler(NativeMaterialSelectionHandler handler) { impl_->SetMaterialSelectionHandler(std::move(handler)); }
std::optional<std::wstring> MusicDesktopSession::HandleMaterialSelection(const NativeMaterialRequest& request) {
    auto result = impl_->HandleMaterialSelection(request);
    if (result) impl_->NotifyChanged();
    return result;
}
bool MusicDesktopSession::ReloadLyrics() {
    if (impl_->stopped || !impl_->restored) return false;
    try { return impl_->ReloadLyrics(); } catch (...) { return false; }
}
bool MusicDesktopSession::Restore() {
    const bool ok = impl_->Restore();
    impl_->NotifyChanged();
    return ok;
}
void MusicDesktopSession::Update(const music::MusicSnapshot& snapshot, const dynamic_island::Media* media) {
    if (!impl_->stopped) {
        impl_->controls.Update(snapshot, media);
        impl_->NotifyChanged();
    }
}
std::optional<std::wstring> MusicDesktopSession::HandleMessage(const std::wstring& message) {
    auto result = impl_->HandleMessage(message);
    if (result) impl_->NotifyChanged();
    return result;
}
std::wstring MusicDesktopSession::State() const { return impl_->State(); }
bool MusicDesktopSession::Enabled() const { return impl_->prefs.enabled; }
bool MusicDesktopSession::Running() const { return impl_->Running(); }
void MusicDesktopSession::Shutdown() {
    impl_->Shutdown();
    impl_->NotifyChanged();
}

} // namespace lume::shell
