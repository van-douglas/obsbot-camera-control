#include "SimulatedCamera.h"
#include "VideoSystem.h"
#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <sys/stat.h>

namespace fs = std::filesystem;

namespace {

// Each scenario runs in a fresh process and private working directory.
std::map<ino_t, SimulatedCamera> cameras;

int fail(int error)
{
    errno = error;
    return -1;
}

int extension(SimulatedCamera &camera, const uvc_xu_control_query &query)
{
    if (query.unit != 2 || query.selector != 6 || query.size != camera.status.size() || !query.data)
        return fail(EINVAL);
    if (query.query == UVC_GET_CUR) {
        if (camera.failReads)
            return fail(EIO);
        std::copy(camera.status.begin(), camera.status.end(), query.data);
        return 0;
    }
    if (query.query != UVC_SET_CUR)
        return fail(EINVAL);
    ++camera.writes;
    if (camera.failWrites)
        return fail(EIO);
    if (query.data[1] != 1 || query.data[2] > 1)
        return fail(EINVAL);
    // Independent wire values for HDR, horizontal mirror and microphone auto gain.
    size_t offset;
    switch (query.data[0]) {
        case 0x01: offset = 6; break;
        case 0x14: offset = 19; break;
        case 0x17: offset = 25; break;
        default: return fail(EINVAL);
    }
    if (!camera.ignoreWrites)
        camera.status[offset] = query.data[2];
    return 0;
}

} // namespace

SimulatedCamera &SimulatedCamera::connect(unsigned node, unsigned port, Model model)
{
    const auto video = "video" + std::to_string(node);
    const auto file = VideoSystem::devicePath(video);
    const auto sys = fs::path(VideoSystem::sysfsDirectory()) / video;
    const auto usb = fs::current_path() / ("usb-" + std::to_string(port));
    fs::create_directories(sys);
    fs::create_directories(usb / "interface");
    fs::create_directory_symlink(usb / "interface", sys / "device");
    std::ofstream(usb / "idVendor") << (model == Model::Generic ? "1234" : "3564");
    std::ofstream(usb / "idProduct") << (model == Model::Generic ? "abcd" :
                                         model == Model::Meet2 ? "fefb" : "ff09");
    std::ofstream(usb / "busnum") << 1;
    std::ofstream(usb / "devnum") << cameras.size() + 1;
    std::ofstream(file) << video;
    struct stat info{};
    if (stat(file.c_str(), &info) != 0 || !S_ISREG(info.st_mode))
        throw std::runtime_error("Cannot create simulated camera");
    auto &camera = cameras[info.st_ino];
    camera.path = file;
    camera.name = model == Model::Generic ? "USB Camera" :
                  model == Model::Meet2 ? "OBSBOT Meet 2" : "OBSBOT Meet SE 2";
    if (model != Model::Generic)
        camera.status[0] = model == Model::Meet2 ? 0x24 : 0x27;
    camera.controls[V4L2_CID_BRIGHTNESS] = {50};
    return camera;
}

void SimulatedCamera::disconnect()
{
    fs::remove_all(fs::path(VideoSystem::sysfsDirectory()) / fs::path(path).filename());
    // Retain the inode so a replacement cannot reuse it during the test.
    fs::rename(path, path + ".removed-" + std::to_string(cameras.size()));
    path.clear();
}

namespace VideoSystem {

std::string sysfsDirectory()
{
    return (fs::current_path() / "sys").string();
}

std::string devicePath(const std::string &node)
{
    return (fs::current_path() / node).string();
}

std::string nodeAddress(const std::string &path)
{
    struct stat info{};
    if (stat(path.c_str(), &info) || !cameras.count(info.st_ino))
        return {};
    return path + ":" + std::to_string(info.st_ino);
}

int request(int fd, void *data, unsigned long operation)
{
    struct stat info{};
    if (fstat(fd, &info) || !S_ISREG(info.st_mode))
        return fail(ENODEV);
    const auto found = cameras.find(info.st_ino);
    if (found == cameras.end() || found->second.path.empty())
        return fail(ENODEV);
    auto &camera = found->second;
    if (operation == VIDIOC_QUERYCAP) {
        ++camera.probes;
        auto &cap = *static_cast<v4l2_capability *>(data);
        cap.capabilities = V4L2_CAP_DEVICE_CAPS;
        cap.device_caps = camera.capabilities;
        camera.name.copy(reinterpret_cast<char *>(cap.card), sizeof(cap.card) - 1);
        camera.driver.copy(reinterpret_cast<char *>(cap.driver), sizeof(cap.driver) - 1);
        return 0;
    }
    if (operation == UVCIOC_CTRL_QUERY)
        return extension(camera, *static_cast<uvc_xu_control_query *>(data));
    if (operation == VIDIOC_QUERYCTRL) {
        auto &query = *static_cast<v4l2_queryctrl *>(data);
        const auto it = camera.controls.find(query.id);
        if (it == camera.controls.end())
            return fail(EINVAL);
        query.minimum = it->second.min;
        query.maximum = it->second.max;
        query.step = it->second.step;
        query.flags = it->second.flags;
        return 0;
    }
    if (operation != VIDIOC_G_CTRL && operation != VIDIOC_S_CTRL)
        return fail(ENOTTY);
    auto &control = *static_cast<v4l2_control *>(data);
    const auto it = camera.controls.find(control.id);
    if (it == camera.controls.end())
        return fail(EINVAL);
    if (operation == VIDIOC_G_CTRL) {
        if (camera.failReads)
            return fail(EIO);
        control.value = it->second.value;
    } else {
        ++camera.writes;
        if (camera.failWrites || (it->second.flags & V4L2_CTRL_FLAG_READ_ONLY))
            return fail(EIO);
        it->second.value = control.value;
    }
    return 0;
}

} // namespace VideoSystem
