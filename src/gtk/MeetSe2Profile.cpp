#include "CameraProfile.h"
#include <array>
#include <chrono>
#include <cstdio>

namespace {

using Kind = CameraFeature::Kind;
using Storage = CameraFeature::Storage;
using Clock = std::chrono::steady_clock;

class MeetSe2Profile final : public CameraProfile
{
public:
    using CameraProfile::CameraProfile;
    std::string id() const override { return "meet_se_2"; }
    std::string name() const override { return "OBSBOT Meet SE 2"; }
    std::string address() const override { return V4l2Backend::meetSe2UsbAddress(camera.devicePath()); }
    std::string port() const override { return V4l2Backend::meetSe2UsbPort(camera.devicePath()); }
    bool supportsRotation() const override { return true; }
    int rotation() const override { return m_rotation; }
    Values uploadSettings() const override
    {
        return {{"background", V4l2Backend::kMeetSe2CustomSleepBackgroundIndex}};
    }
    void discover() override;
    bool poll() override;
    std::function<bool(const uint8_t *, size_t)> uploader() const override;

private:
    void framing();
    void audio();
    void device();
    bool gesture(const V4l2Backend::MeetSe2GestureChange &change);

    template<typename T>
    CameraFeature &field(const char *key, const char *title, std::optional<T> &value,
                         int (V4l2Backend::*command)(T) const, Kind kind = Kind::Switch,
                         Storage storage = Storage::Setting)
    {
        return add(key, title, kind, [&value]() -> std::optional<int> {
            if (value)
                return int(*value);
            return {};
        }, [this, &value, command](int next) {
            if ((camera.*command)(static_cast<T>(next)) != 0)
                return false;
            value = static_cast<T>(next);
            return true;
        }, storage);
    }

    V4l2Backend::MeetSe2Controls m_state;
    std::optional<bool> m_orientation, m_highResolution;
    std::optional<int> m_timeout;
    int m_rotation = 0;
    Clock::time_point m_framingUntil{}, m_gestureUntil{};
};

bool MeetSe2Profile::gesture(const V4l2Backend::MeetSe2GestureChange &change)
{
    V4l2Backend::MeetSe2GestureSettings result{};
    if (camera.updateMeetSe2Gestures(change, result) != 0)
        return false;
    m_state.gestures = result;
    m_gestureUntil = Clock::now() + std::chrono::milliseconds(3500);
    return true;
}

void MeetSe2Profile::framing()
{
    group("Framing", "Tracking");
    if (m_state.autoFraming) {
        auto &mode = add("framing", "Auto Framing", Kind::Choice, [this] {
            return m_state.autoFraming == true ? 1 + int(m_state.framingMode.value_or(MeetSe2FramingMode::Group)) : 0;
        }, [this](int value) {
            std::optional<MeetSe2FramingMode> requested;
            if (value)
                requested = static_cast<MeetSe2FramingMode>(value - 1);
            if (camera.setMeetSe2AutoFraming(requested) != 0)
                return false;
            m_state.autoFraming = value != 0;
            m_state.framingMode = requested;
            // Readback can lag a framing change by three seconds.
            m_framingUntil = Clock::now() + std::chrono::milliseconds(3500);
            return true;
        });
        mode.choices = {{0,"Off"}, {1,"Group"}, {2,m_rotation ? "Single Body" : "Single Close-Up"}, {3,"Upper Body"}};
    }
    field("mirror", "Mirror Camera Output", m_state.mirror, &V4l2Backend::setMeetSe2Mirror,
          Kind::Switch, Storage::Preset);
    standardFraming([this] { return m_state.autoFraming != true; });

    if (!m_state.gestures)
        return;
    group("Framing", "Gestures");
    add("framing_gesture", "Auto Framing", Kind::Switch, [this] { return m_state.gestures->autoFraming; },
        [this](int v) { return gesture({bool(v), {}, {}}); }, Storage::Setting).description =
        "Hold an open palm beside your face.";
    add("zoom_gesture", "Zoom", Kind::Switch, [this] { return m_state.gestures->zoomEnabled; },
        [this](int v) { return gesture({{}, bool(v), {}}); }, Storage::Setting).description =
        "Make an L with your thumb and index finger while framing is off.";
    auto &amount = add("gesture_zoom", "Zoom Amount (×)", Kind::Number,
                       [this] { return m_state.gestures->zoomRatio; },
                       [this](int value) { return gesture({{}, {}, uint16_t(value)}); }, Storage::Setting);
    amount.min = 100;
    amount.max = 400;
    amount.step = 25;
    amount.divisor = 100;
    amount.enabled = [this] { return m_state.gestures->zoomEnabled; };
}

void MeetSe2Profile::audio()
{
    group("Audio", "Built-in Microphone");
    field("microphone", "Microphone", m_state.microphoneEnabled, &V4l2Backend::setMeetSe2MicrophoneEnabled,
          Kind::Restart, Storage::Transient);
    group("Audio", "Recording");
    const auto first = features.size();
    field("noise_reduction", "Noise Reduction", m_state.noiseReduction, &V4l2Backend::setMeetSe2NoiseReduction,
          Kind::Choice).choices = {{0,"Off"}, {1,"Weak"}, {2,"Medium"}, {3,"Strong"}};
    field("radio_distance", "Radio Distance", m_state.radioDistance, &V4l2Backend::setMeetSe2RadioDistance,
          Kind::Choice).choices = {{0,"Close"}, {1,"Standard"}, {2,"Far"}};
    field("auto_gain", "Auto Gain", m_state.audioAutoGain, &V4l2Backend::setMeetSe2AudioAutoGain);
    field("sleep_microphone", "Keep Microphone On During Sleep", m_state.microphoneDuringSleep,
          &V4l2Backend::setMeetSe2MicrophoneDuringSleep);
    for (size_t i = first; i < features.size(); ++i)
        features[i].enabled = [this] { return m_state.microphoneEnabled == true; };
}

void MeetSe2Profile::device()
{
    const auto firmware = camera.getMeetSe2FirmwareVersion();
    std::array<int, 4> version{};
    const bool recent = std::sscanf(firmware.c_str(), "%d.%d.%d.%d", &version[0], &version[1],
                                    &version[2], &version[3]) == 4 && version >= std::array<int, 4>{1, 4, 13, 1};
    m_highResolution = recent ? camera.getMeetSe2HighResolutionMode() : std::nullopt;
    m_orientation = camera.getMeetSe2AutoOrientation();
    group("Device", "Camera");
    field("light", "Status Light", m_state.statusLightLevel, &V4l2Backend::setMeetSe2StatusLightLevel,
          Kind::Choice).choices = {{0,"Off"}, {1,"Low"}, {2,"Medium"}, {3,"High"}};
    field("orientation", "Auto Orientation", m_orientation, &V4l2Backend::setMeetSe2AutoOrientation).description =
        "Correct upside-down video on the camera.";
    field("high_resolution", "High-Resolution Mode", m_highResolution, &V4l2Backend::setMeetSe2HighResolutionMode,
          Kind::Restart, Storage::Transient);

    group("Device", "Sleep");
    field("sleep", "Sleep Camera", m_state.sleeping, &V4l2Backend::setMeetSe2Sleeping, Kind::Switch, Storage::Transient);
    auto &background = field("background", "Background", m_state.sleepBackgroundIndex,
                             &V4l2Backend::setMeetSe2SleepBackground, Kind::Choice);
    background.choices = {{0,"Black"}, {1,"Come back soon"}};
    if (m_state.hasCustomSleepBackground)
        background.choices.emplace_back(V4l2Backend::kMeetSe2CustomSleepBackgroundIndex, "Custom");
    if (recent && m_state.sleepBackgroundIndex)
        add("upload", "Upload Sleep Background", Kind::Upload, {}, {}, Storage::Transient);
    m_timeout = camera.getMeetSe2WideAutoSleepSeconds();
    const bool wide = m_timeout.has_value();
    if (!wide)
        m_timeout = m_state.autoSleepSeconds;
    group("Device", "Auto Sleep");
    add("sleep_seconds", "Auto Sleep", Kind::Duration, [this] { return m_timeout; }, [this, wide](int seconds) {
        if (camera.setMeetSe2AutoSleepSeconds(seconds, wide) != 0)
            return false;
        m_timeout = seconds;
        return true;
    }, Storage::Setting).max = wide ? V4l2Backend::kMeetSe2AutoSleepLimit : V4l2Backend::kMeetSe2LegacyAutoSleepLimit;
    group("Device", name().c_str());
    add("firmware", "Firmware", Kind::Info, {}, {}, Storage::Transient).description = firmware.empty() ? "Unknown" : firmware;
    add("path", "Video Device", Kind::Info, {}, {}, Storage::Transient).description = camera.devicePath();
}

std::function<bool(const uint8_t *, size_t)> MeetSe2Profile::uploader() const
{
    return [path = camera.devicePath(), original = address()](const uint8_t *data, size_t size) {
        V4l2Backend device;
        return !original.empty() && device.open(path) && V4l2Backend::meetSe2UsbAddress(path) == original &&
               device.uploadMeetSe2SleepBackground(data, size) == 0;
    };
}

void MeetSe2Profile::discover()
{
    features.clear();
    m_state = camera.getMeetSe2Controls();
    m_rotation = m_state.portraitRotation.value_or(m_rotation);
    framing();
    standardImage();
    group("Image", "Focus");
    field("face_focus", "Priority", m_state.faceFocus, &V4l2Backend::setMeetSe2FaceFocus,
          Kind::Choice, Storage::Preset).choices = {{0,"Global"}, {1,"Face"}};
    features.back().enabled = [this] { return camera.getAutoFocus(); };
    group("Image", "Exposure");
    field("hdr", "HDR", m_state.hdr, &V4l2Backend::setMeetSe2HDR, Kind::Switch, Storage::Preset).enabled =
        [this] { return previewRate <= 60; };
    features.back().disabledDescription = "Select 60 fps or below to change HDR.";
    audio();
    device();
}

bool MeetSe2Profile::poll()
{
    auto state = camera.getMeetSe2Controls();
    if (!state.autoSleepSeconds)
        return false;
    if (!m_state.autoSleepSeconds || state.hasCustomSleepBackground != m_state.hasCustomSleepBackground)
        return true;
    if (Clock::now() < m_framingUntil) {
        state.autoFraming = m_state.autoFraming;
        state.framingMode = m_state.framingMode;
    }
    if (Clock::now() < m_gestureUntil || !state.gestures)
        state.gestures = m_state.gestures;
    m_state = state;
    if (state.portraitRotation && *state.portraitRotation != m_rotation) {
        m_rotation = *state.portraitRotation;
        for (auto &feature : features)
            if (feature.key == "framing")
                feature.choices[2].second = m_rotation ? "Single Body" : "Single Close-Up";
    }
    return false;
}

} // namespace

std::unique_ptr<CameraProfile> findCamera(V4l2Backend &camera, const std::string &port)
{
    const auto path = port.empty() ? V4l2Backend::findMeetSe2Device() : V4l2Backend::findObsbotDevice(port);
    if (path.empty() || !camera.open(path))
        return {};
    return std::make_unique<MeetSe2Profile>(camera);
}
