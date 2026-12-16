#include "Commands.h"
#include "CameraProfile.h"
#include <algorithm>
#include <charconv>
#include <iostream>

namespace {

using Kind = CameraFeature::Kind;

constexpr auto usage =
    "Usage: obsbot-cli [--device /dev/videoN] [--list | --status | -i | --preset 1..3]\n"
    "Without an action, apply the selected camera's settings.yaml section.\n"
    "Use --list to find cameras. Use --status to inspect controls without applying settings.\n"
    "Use -i or --interactive to change controls without saving.\n";

bool parseNumber(const std::string &text, int &value)
{
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end;
}

void status(const CameraProfile &profile)
{
    for (const auto &field : profile.features) {
        if (field.kind == Kind::Info) {
            std::cout << field.key << " = " << field.description << '\n';
            continue;
        }
        if (!field.read)
            continue;
        const auto value = field.read();
        if (!value)
            continue;
        std::cout << field.key << " = " << *value;
        if (field.kind == Kind::Number)
            std::cout << " [" << field.min << ".." << field.max << ", step " << field.step << "]";
        for (const auto &[number, label] : field.choices)
            std::cout << "  " << number << "=" << label;
        if (field.kind == Kind::Restart)
            std::cout << " (change in GTK)";
        else if (!field.enabled())
            std::cout << " (inactive)";
        std::cout << '\n';
    }
}

const CameraFeature *findField(const CameraProfile &profile, const std::string &key)
{
    const auto it = std::find_if(profile.features.begin(), profile.features.end(),
                                 [&](const auto &field) { return field.key == key; });
    return it == profile.features.end() ? nullptr : &*it;
}

bool setValue(const CameraProfile &profile, const std::string &key, int value)
{
    const auto *field = findField(profile, key);
    return field && field->write && field->kind != Kind::Restart && field->accepts(value) &&
           field->enabled() && field->read() && field->write(value);
}

bool adjust(const CameraProfile &profile, const std::string &key, int direction)
{
    const auto *field = findField(profile, key);
    if (!field || !field->read)
        return false;
    const auto value = field->read();
    if (!value)
        return false;
    const auto next = int64_t(*value) + direction * int64_t(field->step);
    return setValue(profile, key, static_cast<int>(std::clamp<int64_t>(next, field->min, field->max)));
}

bool command(const CameraProfile &profile, const std::string &input)
{
    if (input == "0" || input == "status") {
        status(profile);
        return true;
    }
    if (input == "1" || input == "2")
        return setValue(profile, "framing", input == "1" ? 3 : 0);
    if (input == "3" || input == "4")
        return adjust(profile, "zoom", input == "3" ? 1 : -1);
    if (input == "5" || input == "6")
        return adjust(profile, "pan", input == "5" ? -1 : 1);
    if (input == "7" || input == "8")
        return adjust(profile, "tilt", input == "7" ? 1 : -1);
    if (input == "9")
        return setValue(profile, "pan", 0) && setValue(profile, "tilt", 0);
    if (input == "a")
        return setValue(profile, "autofocus", 1);
    if (input == "j" || input == "k")
        return adjust(profile, "focus", input == "k" ? 1 : -1);
    if (input == "h" || input == "H")
        return setValue(profile, "hdr", input == "h");
    const auto equals = input.find('=');
    int value;
    return equals != std::string::npos && parseNumber(input.substr(equals + 1), value) &&
           setValue(profile, input.substr(0, equals), value);
}

int interactive(CameraProfile &profile, const std::string &address)
{
    std::cout << "0 status, key=value in device units, 1/2 upper body/off, 3/4 zoom, 5/6 pan, 7/8 tilt,\n"
                 "9 center, a autofocus, m manual focus, k/j focus, h/H HDR, i framing, q quit\n";
    std::string input;
    while (std::cout << "> " << std::flush && std::cin >> input && input != "q") {
        const bool manual = input == "m";
        if (manual || input == "i") {
            std::cout << (manual ? "Focus value: " : "0 Group, 1 Single, 2 Upper Body: ") << std::flush;
            int number;
            if (!(std::cin >> input) || !parseNumber(input, number) ||
                (!manual && (number < 0 || number > 2)))
                return 1;
            input = manual ? "focus=" + input : "framing=" + std::to_string(number + 1);
        }
        if (profile.address() != address) {
            std::cerr << "Camera disconnected. Select it again.\n";
            return 1;
        }
        if (profile.poll())
            profile.discover();
        if (manual) {
            const auto *focus = findField(profile, "focus");
            int value;
            if (!focus || !parseNumber(input.substr(6), value) || !focus->accepts(value) ||
                (findField(profile, "autofocus") && !setValue(profile, "autofocus", 0))) {
                std::cerr << "Manual focus unavailable or out of range.\n";
                continue;
            }
        }
        if (!command(profile, input))
            std::cerr << "Invalid, unavailable or failed command. Use 0 to list controls.\n";
    }
    return 0;
}

} // namespace

int runCli(int argc, const char *const *argv)
{
    std::string device, action;
    int slot = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            std::cout << usage;
            return 0;
        }
        if (arg == "--device" && device.empty() && i + 1 < argc && *argv[i + 1]) {
            device = argv[++i];
            continue;
        }
        if (!action.empty()) {
            std::cerr << usage;
            return 2;
        }
        if (arg == "--preset") {
            ++i;
            if (i >= argc || !parseNumber(argv[i], slot) || slot < 1 || slot > 3) {
                std::cerr << usage;
                return 2;
            }
        } else if (arg != "--list" && arg != "--status" && arg != "-i" && arg != "--interactive") {
            std::cerr << usage;
            return 2;
        }
        action = arg;
    }

    auto devices = CameraDiscovery().scan();
    if (action == "--list") {
        for (const auto &item : devices)
            std::cout << item.path << "  " << item.name << "  " << item.model << '\n';
        return 0;
    }
    if (!device.empty())
        devices.erase(std::remove_if(devices.begin(), devices.end(),
            [&](const auto &item) { return item.path != device; }), devices.end());
    if (devices.size() != 1) {
        std::cerr << (devices.empty() ? "No matching camera." : "Multiple cameras detected.")
                  << " Use --list and --device /dev/videoN.\n";
        return 1;
    }

    V4l2Backend camera;
    auto profile = openCamera(camera, devices.front());
    if (!profile || profile->address().empty()) {
        std::cerr << "Could not open camera.\n";
        return 1;
    }
    const auto address = profile->address();
    profile->discover();
    std::cout << profile->name() << " (" << camera.devicePath() << ")\n";
    if (action == "--status") {
        status(*profile);
        return 0;
    }
    if (action == "-i" || action == "--interactive")
        return interactive(*profile, address);

    Settings settings(slot ? "presets.yaml" : "settings.yaml");
    const auto section = profile->id() + (slot ? "_" + std::to_string(slot) : "");
    const auto &saved = settings.get(section);
    if (!settings.valid() || saved.empty() || profile->address() != address) {
        std::cerr << "Missing or invalid settings for " << section << ", or camera disconnected.\n";
        return 1;
    }
    Values applied;
    if (!profile->apply(saved, slot != 0, applied) || applied.empty() || (slot && applied.size() != saved.size())) {
        std::cerr << "Could not apply all requested controls. Some changes may have taken effect.\n";
        return 1;
    }
    std::cout << "Applied " << applied.size() << " controls.\n";
    return 0;
}
