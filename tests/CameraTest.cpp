#include "CameraProfile.h"
#include "Commands.h"
#include "SimulatedCamera.h"
#include <algorithm>
#include <filesystem>
#include <glib.h>
#include <iostream>
#include <stdexcept>

namespace {

namespace fs = std::filesystem;
using Model = SimulatedCamera::Model;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

const CameraFeature &feature(const CameraProfile &profile, const std::string &key)
{
    const auto it = std::find_if(profile.features.begin(), profile.features.end(),
                                 [&](const auto &item) { return item.key == key; });
    if (it == profile.features.end())
        throw std::runtime_error("Missing control " + key);
    return *it;
}

std::unique_ptr<CameraProfile> discover(V4l2Backend &backend)
{
    const auto devices = CameraDiscovery().scan();
    CHECK(devices.size() == 1);
    auto profile = openCamera(backend, devices.front());
    CHECK(profile && !profile->address().empty());
    profile->discover();
    return profile;
}

void discovery()
{
    CameraDiscovery scanner;
    CHECK(scanner.scan().empty());
    auto &first = SimulatedCamera::connect(0, 1);
    const auto &second = SimulatedCamera::connect(1, 2);
    auto &metadata = SimulatedCamera::connect(2, 3);
    metadata.capabilities = V4L2_CAP_META_CAPTURE | V4L2_CAP_STREAMING;
    SimulatedCamera::connect(3, 4).driver = "v4l2 loopback";
    SimulatedCamera::connect(4, 5).capabilities |= V4L2_CAP_VIDEO_OUTPUT;
    SimulatedCamera::connect(5, 6).capabilities = V4L2_CAP_VIDEO_CAPTURE;
    SimulatedCamera::connect(6, 7, Model::Meet2);
    SimulatedCamera::connect(7, 8, Model::MeetSe2);
    auto devices = scanner.scan();
    CHECK(devices.size() == 4);
    CHECK(devices[0].model == "meet_se_2" && devices[1].model == "meet_2");
    const auto original = devices[2];
    CHECK(original.path == first.path && devices[3].path == second.path);
    CHECK(original.model == devices[3].model && original.port != devices[3].port);
    CHECK(scanner.scan().size() == 4 && first.probes == 1 && metadata.probes == 1);
    V4l2Backend backend;
    auto profile = openCamera(backend, original);
    CHECK(profile && profile->address() == original.address);
    first.disconnect();
    CHECK(profile->address().empty() && scanner.scan().size() == 3);
    CHECK(!backend.getControlValue(V4L2_CID_BRIGHTNESS));
    auto &replacement = SimulatedCamera::connect(0, 9);
    CHECK(!openCamera(backend, original));
    devices = scanner.scan();
    CHECK(devices.size() == 4 && devices[2].port != original.port);
    CHECK(replacement.probes == 1 && second.probes == 1);
    replacement.disconnect();
    SimulatedCamera::connect(8, 1);
    devices = scanner.scan();
    CHECK(devices.size() == 4 && devices[3].port == original.port);
    CHECK(devices[3].address != original.address && openCamera(backend, devices[3]));
}

void controls()
{
    auto &camera = SimulatedCamera::connect(0, 1);
    camera.controls[V4L2_CID_CONTRAST].flags = V4L2_CTRL_FLAG_READ_ONLY;
    camera.controls[V4L2_CID_FOCUS_AUTO] = {1, 0, 1};
    camera.controls[V4L2_CID_FOCUS_ABSOLUTE] = {10, 0, 100, 5};
    camera.controls[V4L2_CID_ZOOM_ABSOLUTE] = {1, 1, 12};
    V4l2Backend backend;
    auto profile = discover(backend);
    CHECK(profile->id() == "v4l2_1234_abcd");
    CHECK(feature(*profile, "zoom").pageSteps == 1);
    CHECK(std::none_of(profile->features.begin(), profile->features.end(),
                       [](const auto &f) { return f.key == "contrast" || f.key == "hdr"; }));
    CHECK(!profile->capture().count("focus"));
    Values applied;
    CHECK(profile->apply({{"autofocus", 0}, {"focus", 35}}, true, applied));
    CHECK(camera.writes == 2 && profile->capture().at("focus") == 35);
    CHECK(!profile->apply({{"focus", 37}, {"zoom", 13}}, true, applied));
    CHECK(camera.writes == 2);
    camera.failReads = true;
    CHECK(!profile->apply({{"brightness", 20}}, false, applied));
    CHECK(camera.writes == 2);
    camera.failReads = false;
    camera.failWrites = true;
    CHECK(!profile->apply({{"brightness", 20}}, false, applied));
    CHECK(camera.writes == 3 && profile->capture().at("brightness") == 50);
}

void meet2()
{
    auto &camera = SimulatedCamera::connect(0, 1, Model::Meet2);
    V4l2Backend backend;
    auto profile = discover(backend);
    Values applied;
    CHECK(profile->apply({{"mirror", 1}, {"audio_auto_gain", 1}}, true, applied));
    CHECK(camera.status[19] == 1 && camera.status[25] == 0);
    CHECK(profile->apply({{"audio_auto_gain", 1}}, false, applied));
    CHECK(camera.status[25] == 1 && !profile->capture().count("audio_auto_gain"));
    camera.ignoreWrites = true;
    CHECK(!profile->apply({{"mirror", 0}}, true, applied));
    CHECK(profile->capture().at("mirror") == 1);
    camera.status[0] = 0;
    profile->discover();
    CHECK(!profile->capture().count("mirror"));
}

void meetSe2()
{
    auto &camera = SimulatedCamera::connect(0, 1, Model::MeetSe2);
    camera.status[9] = 1;
    camera.status[10] = 30;
    camera.status[33] = 3;
    camera.status[34] = 0x10;
    camera.controls[V4L2_CID_ZOOM_ABSOLUTE] = {1, 1, 12};
    V4l2Backend backend;
    auto profile = discover(backend);
    CHECK(profile->id() == "meet_se_2" && profile->supportsRotation());
    Values applied;
    CHECK(profile->apply({{"light", 0}, {"sleep_microphone", 1}, {"microphone", 0},
                          {"high_resolution", 1}, {"sleep", 1}}, false, applied));
    CHECK(applied.empty() && camera.writes == 0);
    profile->previewRate = 100;
    CHECK(!profile->apply({{"hdr", 1}}, true, applied) && camera.writes == 0);
    profile->previewRate = 60;
    CHECK(profile->apply({{"hdr", 1}, {"mirror", 1}}, true, applied));
    CHECK(camera.status[6] == 1 && camera.status[19] == 1 && camera.writes == 2);
    camera.status[12] = 0x05;
    camera.status[24] = 1;
    camera.status[32] = 0x10;
    CHECK(!profile->poll() && profile->rotation() == 90);
    CHECK(feature(*profile, "framing").choices.at(2).second == "Single Body");
    CHECK(!feature(*profile, "zoom").enabled());
    camera.status[12] = 0x02;
    CHECK(!profile->poll() && profile->rotation() == -90);
    camera.status[12] = 0x04;
    camera.status[24] = 0;
    camera.status[32] = 0;
    CHECK(!profile->poll() && profile->rotation() == 0);
    CHECK(feature(*profile, "zoom").enabled());
    camera.status[0] = 0;
    profile->discover();
    CHECK(!feature(*profile, "hdr").read());
}

int cli(std::initializer_list<const char *> args)
{
    return runCli(static_cast<int>(args.size()), args.begin());
}

void commands()
{
    CHECK(cli({"cli", "--status"}) == 1);
    const auto &first = SimulatedCamera::connect(0, 1);
    auto &second = SimulatedCamera::connect(1, 2);
    CHECK(Settings("settings.yaml").put("v4l2_1234_abcd", {{"brightness", 80}}));
    CHECK(Settings("presets.yaml").put("v4l2_1234_abcd_2", {{"brightness", 30}}));
    CHECK(cli({"cli", "--list"}) == 0);
    CHECK(cli({"cli"}) == 1);
    CHECK(cli({"cli", "--device", second.path.c_str(), "--status"}) == 0);
    CHECK(first.writes == 0 && second.writes == 0);
    CHECK(cli({"cli", "--device", second.path.c_str()}) == 0);
    CHECK(second.controls.at(V4L2_CID_BRIGHTNESS).value == 80 && first.writes == 0);
    second.disconnect();
    CHECK(cli({"cli", "--preset", "2"}) == 0);
    CHECK(first.controls.at(V4L2_CID_BRIGHTNESS).value == 30);
    CHECK(cli({"cli", "--preset", "3"}) == 1);
    CHECK(cli({"cli", "--preset", "4"}) == 2);
    CHECK(first.writes == 1);
}

} // namespace

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    const std::map<std::string, void (*)()> scenarios{
        {"discovery", discovery}, {"controls", controls}, {"meet2", meet2},
        {"meet-se2", meetSe2}, {"cli", commands}};
    const auto original = fs::current_path();
    char home[] = "/tmp/obsbot-camera-XXXXXX";
    if (!mkdtemp(home))
        return 1;
    int result = 0;
    try {
        CHECK(g_setenv("HOME", home, TRUE));
        CHECK(fs::path(g_get_home_dir()) == home);
        fs::current_path(home);
        scenarios.at(argv[1])();
    } catch (const std::exception &error) {
        std::cerr << argv[1] << " failed: " << error.what() << '\n';
        result = 1;
    }
    fs::current_path(original);
    fs::remove_all(home);
    return result;
}
