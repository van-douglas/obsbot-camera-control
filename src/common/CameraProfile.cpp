#include "CameraProfile.h"
#include <algorithm>

using Kind = CameraFeature::Kind;
using Storage = CameraFeature::Storage;

bool CameraFeature::accepts(int value) const
{
    if (kind == Kind::Choice)
        return std::any_of(choices.begin(), choices.end(), [value](const auto &item) { return item.first == value; });
    if (kind == Kind::Duration)
        return value != 0 && value >= -max && value <= max;
    return value >= min && value <= max && step > 0 && (int64_t(value) - min) % step == 0;
}

void CameraProfile::group(const char *page, const char *title)
{
    m_page = page;
    m_group = title;
}

CameraFeature &CameraProfile::add(std::string key, std::string title, Kind kind, CameraFeature::Read read,
                                  CameraFeature::Write write, Storage storage)
{
    auto &feature = features.emplace_back();
    feature.page = m_page;
    feature.group = m_group;
    feature.key = std::move(key);
    feature.title = std::move(title);
    feature.kind = kind;
    feature.read = std::move(read);
    feature.write = std::move(write);
    feature.storage = storage;
    return feature;
}

Values CameraProfile::capture() const
{
    Values result;
    for (const auto &feature : features) {
        if (feature.storage != Storage::Preset || !feature.enabled())
            continue;
        const auto value = feature.read();
        if (value && feature.accepts(*value))
            result[feature.key] = *value;
    }
    return result;
}

bool CameraProfile::apply(const Values &settings, bool preset, Values &applied)
{
    // Registration order puts automatic modes before their manual dependents.
    bool ok = true;
    for (const auto &feature : features) {
        const auto it = settings.find(feature.key);
        if (it == settings.end() || feature.storage == Storage::Transient ||
            (preset && feature.storage != Storage::Preset) || !feature.write)
            continue;
        if (!feature.enabled()) {
            if (preset)
                ok = false;
            continue;
        }
        const int value = it->second;
        const auto current = feature.read();
        if (!current || !feature.accepts(value) || (*current != value && !feature.write(value))) {
            ok = false;
            continue;
        }
        applied[feature.key] = value;
    }
    return ok;
}

void CameraProfile::number(const char *key, const char *title, ControlId control, int divisor,
                           std::function<bool()> enabled)
{
    const auto range = camera.queryRange(control.id);
    if (!range.writable || range.min >= range.max)
        return;
    auto &field = add(key, title, Kind::Number, [this, control] { return camera.getControlValue(control.id); },
                      [this, control](int value) { return camera.setControl(control, value); });
    field.min = range.min;
    field.max = range.max;
    field.step = range.step;
    if (control.id == V4L2_CID_ZOOM_ABSOLUTE)
        field.pageSteps = 1;
    if (divisor == 3600 && (range.min % divisor || range.step % divisor)) {
        field.title = std::string(control.id == V4L2_CID_PAN_ABSOLUTE ? "Pan" : "Tilt") + " (arcsec)";
        divisor = 1;
    }
    field.divisor = divisor;
    field.enabled = enabled;
    field.live = control.id == V4L2_CID_ZOOM_ABSOLUTE;
    if ((control.id == V4L2_CID_RED_BALANCE || control.id == V4L2_CID_BLUE_BALANCE) &&
        camera.getWhiteBalanceChannels()) {
        const bool red = control.id == V4L2_CID_RED_BALANCE;
        field.read = [this, red]() -> std::optional<int> {
            const auto channels = camera.getWhiteBalanceChannels();
            if (!channels)
                return {};
            return red ? channels->red : channels->blue;
        };
        field.write = [this, red](int value) {
            auto channels = camera.getWhiteBalanceChannels();
            if (!channels)
                return false;
            (red ? channels->red : channels->blue) = value;
            return camera.setWhiteBalanceChannels(*channels);
        };
    }
}

void CameraProfile::standardFraming(std::function<bool()> manual)
{
    group("Framing", "Manual Framing");
    number("zoom", "Zoom", ControlId{V4L2_CID_ZOOM_ABSOLUTE}, 1, manual);
    number("pan", "Pan (°)", ControlId{V4L2_CID_PAN_ABSOLUTE}, 3600, manual);
    number("tilt", "Tilt (°)", ControlId{V4L2_CID_TILT_ABSOLUTE}, 3600, manual);
}

void CameraProfile::standardImage()
{
    auto control = [this](const char *key, const char *title, uint32_t id, std::vector<const char *> menu = {}) {
        if (!camera.queryRange(id).writable)
            return;
        auto &feature = add(key, title, menu.empty() ? Kind::Switch : Kind::Choice,
                            [this, id] { return camera.getControlValue(id); },
                            [this, id](int value) { return camera.setControl(ControlId{id}, value); });
        if (!menu.empty()) {
            for (int item : camera.queryMenuValues(id))
                if (item >= 0 && size_t(item) < menu.size())
                    feature.choices.emplace_back(item, menu[size_t(item)]);
            if (feature.choices.empty())
                features.pop_back();
        }
    };
    group("Image", "Focus");
    control("autofocus", "Autofocus", V4L2_CID_FOCUS_AUTO);
    number("focus", "Focus", ControlId{V4L2_CID_FOCUS_ABSOLUTE}, 1, [this] { return !camera.getAutoFocus(); });
    group("Image", "Exposure");
    control("exposure", "Mode", V4L2_CID_EXPOSURE_AUTO, {"Auto", "Manual", "Shutter Priority", "Aperture Priority"});
    number("shutter", "Shutter (ms)", ControlId{V4L2_CID_EXPOSURE_ABSOLUTE}, 10, [this] {
        const auto mode = camera.getControlValue(V4L2_CID_EXPOSURE_AUTO);
        return !mode || *mode == V4L2_EXPOSURE_MANUAL || *mode == V4L2_EXPOSURE_SHUTTER_PRIORITY;
    });
    control("image_auto_gain", "Automatic Gain", V4L2_CID_AUTOGAIN);
    number("gain", "Gain", ControlId{V4L2_CID_GAIN}, 1, [this] {
        if (auto automatic = camera.getControlValue(V4L2_CID_AUTOGAIN))
            return *automatic == 0;
        return camera.getControlValue(V4L2_CID_EXPOSURE_AUTO).value_or(V4L2_EXPOSURE_MANUAL) == V4L2_EXPOSURE_MANUAL;
    });
    number("backlight", "Backlight", ControlId{V4L2_CID_BACKLIGHT_COMPENSATION}, 1, [this] {
        const auto mode = camera.getControlValue(V4L2_CID_EXPOSURE_AUTO);
        return !mode || *mode == V4L2_EXPOSURE_AUTO || *mode == V4L2_EXPOSURE_APERTURE_PRIORITY;
    });
    control("anti_flicker", "Anti-Flicker", V4L2_CID_POWER_LINE_FREQUENCY, {"Off", "50 Hz", "60 Hz", "Auto"});
    group("Image", "White Balance");
    control("auto_white_balance", "Automatic", V4L2_CID_AUTO_WHITE_BALANCE);
    auto manual = [this] { return !camera.getWhiteBalanceAuto(); };
    number("temperature", "Temperature (K)", ControlId{V4L2_CID_WHITE_BALANCE_TEMPERATURE}, 1, manual);
    number("red", "Red", ControlId{V4L2_CID_RED_BALANCE}, 1, manual);
    number("blue", "Blue", ControlId{V4L2_CID_BLUE_BALANCE}, 1, manual);
    group("Image", "Picture");
    number("brightness", "Brightness", ControlId{V4L2_CID_BRIGHTNESS});
    number("contrast", "Contrast", ControlId{V4L2_CID_CONTRAST});
    number("saturation", "Saturation", ControlId{V4L2_CID_SATURATION});
    number("sharpness", "Sharpness", ControlId{V4L2_CID_SHARPNESS});
    number("gamma", "Gamma", ControlId{V4L2_CID_GAMMA});
    number("hue", "Hue", ControlId{V4L2_CID_HUE});
}
