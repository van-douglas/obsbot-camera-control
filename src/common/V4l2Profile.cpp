#include "CameraProfile.h"
#include "ObsbotUvc.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <fcntl.h>
#include <glib.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

namespace fs = std::filesystem;
using Kind = CameraFeature::Kind;
using Storage = CameraFeature::Storage;

std::string nodeAddress(const std::string &path)
{
    struct stat info{};
    if (stat(path.c_str(), &info) || !S_ISCHR(info.st_mode))
        return {};
    return path + ":" + std::to_string(info.st_ino);
}

std::optional<CameraDevice> probe(int fd, const std::string &path, const std::string &address)
{
    v4l2_capability cap{};
    const int result = ioctl(fd, VIDIOC_QUERYCAP, &cap);
    constexpr uint32_t outputFlags = V4L2_CAP_VIDEO_OUTPUT | V4L2_CAP_VIDEO_M2M;
    const auto flags = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) ? cap.device_caps : cap.capabilities;
    const std::string driver(reinterpret_cast<char *>(cap.driver));
    if (result || !(flags & V4L2_CAP_VIDEO_CAPTURE) || !(flags & V4L2_CAP_STREAMING) ||
        (flags & outputFlags) || driver == "v4l2 loopback")
        return {};

    const auto node = fs::path("/sys/class/video4linux") / fs::path(path).filename();
    std::error_code error;
    const auto parent = fs::canonical(node / "device", error);
    if (error)
        return {};
    const auto usb = parent.parent_path();
    std::string vendor, product;
    std::ifstream(usb / "idVendor") >> vendor;
    std::ifstream(usb / "idProduct") >> product;
    std::string name(reinterpret_cast<char *>(cap.card));
    if (const auto colon = name.find(':'); colon != std::string::npos)
        name.resize(colon);
    std::string model, port;
    if (!vendor.empty() && !product.empty()) {
        model = "v4l2_" + vendor + "_" + product;
        port = usb.string();
        if (vendor == "3564" && product == "ff09")
            model = "meet_se_2";
        else if (vendor == "3564" && product == "fefb" && name == "OBSBOT Meet 2")
            model = "meet_2";
    } else {
        model = "v4l2_" + std::to_string(g_str_hash((driver + "/" + name).c_str()));
        port = parent.string();
    }
    std::string index;
    std::ifstream(node / "index") >> index;
    if (!index.empty() && index != "0")
        port += "/" + index;
    return CameraDevice{path, name, model, port, address};
}

class V4l2Profile : public CameraProfile
{
public:
    V4l2Profile(V4l2Backend &camera, const CameraDevice &device) : CameraProfile(camera), m_device(device) {}
    std::string id() const override { return m_device.model; }
    std::string name() const override { return m_device.name; }
    std::string address() const override { return nodeAddress(m_device.path); }
    std::string port() const override { return m_device.port; }

    void discover() override
    {
        features.clear();
        standardFraming([] { return true; });
        group("Framing", "Orientation");
        flip("mirror", "Mirror", V4L2_CID_HFLIP);
        flip("vertical_flip", "Flip Vertically", V4L2_CID_VFLIP);
        standardImage();
        group("Device", "Camera");
        add("path", "Video Device", Kind::Info, {}, {}, Storage::Transient).description = m_device.path;
    }

private:
    void flip(const char *key, const char *title, uint32_t control)
    {
        if (camera.queryRange(control).writable)
            add(key, title, Kind::Switch, [this, control] { return camera.getControlValue(control); },
                [this, control](int value) { return camera.setControl(V4l2Backend::ControlId{control}, value); });
    }

    CameraDevice m_device;
};

class Meet2Profile final : public V4l2Profile
{
public:
    using V4l2Profile::V4l2Profile;

    void discover() override
    {
        V4l2Profile::discover();
        m_available = refreshStatus();
        if (!m_available)
            return;

        if (!camera.queryRange(V4L2_CID_HFLIP).writable) {
            group("Framing", "Orientation");
            toggle("mirror", "Mirror", ObsbotUvc::Opcode::Mirror, 19, Storage::Preset);
        }
        group("Audio", "Microphone");
        toggle("audio_auto_gain", "Automatic Gain", ObsbotUvc::Opcode::AudioAutoGain, 25, Storage::Setting);
    }

    bool poll() override
    {
        if (m_available)
            refreshStatus();
        return false;
    }

private:
    bool refreshStatus()
    {
        const int fd = open(camera.devicePath().c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            return false;
        ObsbotUvc::Payload status{};
        const bool valid = ObsbotUvc::readStatus(fd, status, 0x24);
        close(fd);
        if (valid)
            m_status = status;
        return valid;
    }

    void toggle(const char *key, const char *title, ObsbotUvc::Opcode opcode, size_t offset, Storage storage)
    {
        if (m_status[offset] > 1)
            return;
        add(key, title, Kind::Switch, [this, offset] { return m_status[offset]; },
            [this, opcode, offset](int value) {
                const int fd = open(camera.devicePath().c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
                if (fd < 0)
                    return false;
                ObsbotUvc::Payload status{};
                const bool ok = ObsbotUvc::readStatus(fd, status, 0x24) && status[offset] <= 1 &&
                                ObsbotUvc::setByte(fd, opcode, static_cast<uint8_t>(value)) &&
                                ObsbotUvc::readStatus(fd, status, 0x24) && status[offset] == value;
                close(fd);
                if (ok)
                    m_status = status;
                return ok;
            }, storage);
    }

    bool m_available = false;
    ObsbotUvc::Payload m_status{};
};

} // namespace

std::vector<CameraDevice> CameraDiscovery::scan()
{
    std::vector<CameraDevice> devices;
    // Cache metadata and output nodes too, so polling never reopens them.
    decltype(m_nodes) nodes;
    std::error_code error;
    fs::directory_iterator it("/sys/class/video4linux", error);
    for (; !error && it != fs::directory_iterator(); it.increment(error)) {
        const auto node = it->path().filename().string();
        if (node.compare(0, 5, "video") != 0)
            continue;
        const auto path = "/dev/" + node;
        const auto address = nodeAddress(path);
        if (address.empty())
            continue;
        const auto known = m_nodes.find(address);
        if (known != m_nodes.end()) {
            nodes.emplace(address, known->second);
        } else {
            const int fd = open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0)
                continue;
            nodes.emplace(address, probe(fd, path, address));
            close(fd);
        }
        if (const auto &device = nodes.at(address))
            devices.push_back(*device);
    }
    m_nodes = std::move(nodes);
    std::sort(devices.begin(), devices.end(), [](const CameraDevice &a, const CameraDevice &b) {
        const auto rank = [](const auto &d) { return d.model == "meet_se_2" ? 0 : d.model == "meet_2" ? 1 : 2; };
        return rank(a) == rank(b) ? a.path < b.path : rank(a) < rank(b);
    });
    return devices;
}

std::unique_ptr<CameraProfile> openCamera(V4l2Backend &camera, const CameraDevice &device)
{
    if (nodeAddress(device.path) != device.address || !camera.open(device.path))
        return {};
    if (device.model == "meet_se_2")
        return makeMeetSe2Profile(camera);
    if (device.model == "meet_2")
        return std::make_unique<Meet2Profile>(camera, device);
    return std::make_unique<V4l2Profile>(camera, device);
}
