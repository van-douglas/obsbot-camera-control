#include "V4l2Backend.h"
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <dirent.h>
#include <array>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <linux/usb/video.h>
#include <linux/uvcvideo.h>
#include <linux/videodev2.h>

namespace {

using MeetSe2ExtensionPayload = std::array<unsigned char, 60>;

bool queryMeetSe2Extension(int fd, unsigned char request, MeetSe2ExtensionPayload &data)
{
    // Meet SE 2 extension unit 2, status and settings selector 6.
    uvc_xu_control_query query{2, 6, request, static_cast<uint16_t>(data.size()), data.data()};
    return ioctl(fd, UVCIOC_CTRL_QUERY, &query) == 0;
}

V4l2Backend::MeetSe2Controls readMeetSe2Controls(int fd)
{
    MeetSe2ExtensionPayload status{};
    if (!queryMeetSe2Extension(fd, UVC_GET_CUR, status) || status[0] != 0x27)
        return {};

    V4l2Backend::MeetSe2Controls controls;
    if (status[6] <= 1)
        controls.hdr = status[6] != 0;
    if (status[0x08] <= static_cast<uint8_t>(V4l2Backend::MeetSe2NoiseReduction::Strong))
        controls.noiseReduction = static_cast<V4l2Backend::MeetSe2NoiseReduction>(status[0x08]);
    if (status[0x19] <= 1)
        controls.audioAutoGain = status[0x19] != 0;
    const uint8_t distance = status[0x22] & 0x0f;
    if (distance <= static_cast<uint8_t>(V4l2Backend::MeetSe2RadioDistance::Far))
        controls.radioDistance = static_cast<V4l2Backend::MeetSe2RadioDistance>(distance);
    controls.microphoneEnabled = (status[0x22] & 0x10) != 0;
    switch (status[0x0c]) {
        case 0x02: controls.portraitRotation = -90; break;
        case 0x05: controls.portraitRotation = 90; break;
        default: controls.portraitRotation = 0; break;
    }
    if (status[0x18] == 0 && status[0x1c] == 0xff && status[0x20] == 0xff)
        controls.framingMode = MeetSe2FramingMode::Group;
    else if (status[0x18] == 1 && status[0x1c] == 0 && status[0x20] == 0x10)
        controls.framingMode = MeetSe2FramingMode::Single;
    else if (status[0x18] == 1 && status[0x1c] == 1 && status[0x20] == 0x11)
        controls.framingMode = MeetSe2FramingMode::UpperBody;

    // The activity byte can read zero with a mode selected or stay nonzero after Off.
    if (controls.framingMode)
        controls.autoFraming = true;
    else if (status[0x18] == 0 && status[0x1c] == 0 && status[0x20] == 0)
        controls.autoFraming = false;
    else if (status[0x11] == 0 || status[0x11] == 1 || status[0x11] == 3)
        controls.autoFraming = status[0x11] != 0;

    // The status packs the gesture toggles, framing mode and zoom ratio in LE16.
    const uint16_t gestureSettings = status[0x26] | (status[0x27] << 8);
    const auto zoomRatio = static_cast<uint16_t>(gestureSettings >> 4);
    if (zoomRatio >= 100 && zoomRatio <= 400) {
        controls.gestures = V4l2Backend::MeetSe2GestureSettings{
            (gestureSettings & 0x01) != 0,
            static_cast<uint8_t>((gestureSettings >> 1) & 0x03),
            (gestureSettings & 0x08) != 0,
            zoomRatio
        };
    }
    return controls;
}

} // namespace

V4l2Backend::V4l2Backend() = default;

V4l2Backend::~V4l2Backend()
{
    close();
}

bool V4l2Backend::open(const std::string &devicePath)
{
    close();
    int fd = ::open(devicePath.c_str(), O_RDWR | O_NONBLOCK);
    if (fd < 0)
        return false;
    ::close(fd);
    m_devicePath = devicePath;
    m_configured = true;
    return true;
}

void V4l2Backend::close()
{
    m_configured = false;
    m_devicePath.clear();
}

int V4l2Backend::openDevice() const
{
    if (m_devicePath.empty())
        return -1;
    return ::open(m_devicePath.c_str(), O_RDWR | O_NONBLOCK);
}

std::string V4l2Backend::findObsbotDevice(const std::string &meetSe2Port)
{
    DIR *dir = opendir("/dev");
    if (!dir)
        return {};

    struct dirent *entry;
    while ((entry = readdir(dir)) != nullptr) {
        std::string name = entry->d_name;
        if (name.find("video") != 0)
            continue;

        std::string path = "/dev/" + name;
        if (!meetSe2Port.empty() && meetSe2UsbPort(path) != meetSe2Port)
            continue;
        int fd = ::open(path.c_str(), O_RDWR | O_NONBLOCK);
        if (fd < 0)
            continue;

        struct v4l2_capability cap{};
        if (ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0) {
            std::string card(reinterpret_cast<const char *>(cap.card));
            bool isVideoCapture = (cap.device_caps & V4L2_CAP_VIDEO_CAPTURE) != 0;
            if (card.find("OBSBOT") != std::string::npos && isVideoCapture) {
                ::close(fd);
                closedir(dir);
                return path;
            }
        }
        ::close(fd);
    }
    closedir(dir);
    return {};
}

std::string V4l2Backend::meetSe2UsbPort(const std::string &devicePath)
{
    namespace fs = std::filesystem;
    std::error_code error;
    const auto device = fs::canonical(devicePath, error).filename().string();
    if (error || device.compare(0, 5, "video") != 0)
        return {};

    const auto usbPath = fs::canonical(fs::path("/sys/class/video4linux") / device / "device" / "..", error);
    if (error)
        return {};
    std::string vendor, product;
    std::ifstream(usbPath / "idVendor") >> vendor;
    std::ifstream(usbPath / "idProduct") >> product;
    if (vendor != "3564" || product != "ff09")
        return {};
    return usbPath.string();
}

std::string V4l2Backend::meetSe2UsbAddress(const std::string &devicePath)
{
    const std::filesystem::path usbPath = meetSe2UsbPort(devicePath);
    if (usbPath.empty())
        return {};

    int bus = 0;
    int address = 0;
    std::ifstream(usbPath / "busnum") >> bus;
    std::ifstream(usbPath / "devnum") >> address;
    if (bus <= 0 || address <= 0)
        return {};

    std::ostringstream path;
    path << std::setfill('0') << std::setw(3) << bus << '/' << std::setw(3) << address;
    return path.str();
}

V4l2Backend::MeetSe2Controls V4l2Backend::getMeetSe2Controls() const
{
    if (meetSe2UsbAddress(m_devicePath).empty())
        return {};

    const int fd = openDevice();
    if (fd < 0)
        return {};
    const auto controls = readMeetSe2Controls(fd);
    ::close(fd);
    return controls;
}

int V4l2Backend::setMeetSe2HDR(bool enabled) const
{
    if (meetSe2UsbAddress(m_devicePath).empty())
        return -ENODEV;

    const int fd = openDevice();
    if (fd < 0)
        return -errno;

    const auto current = readMeetSe2Controls(fd).hdr;
    int result = 0;
    if (!current) {
        result = -EIO;
    } else if (*current != enabled) {
        // HDR opcode, one-byte payload, then the requested Off/On value.
        MeetSe2ExtensionPayload command{0x01, 0x01, static_cast<unsigned char>(enabled)};
        if (!queryMeetSe2Extension(fd, UVC_SET_CUR, command))
            result = -errno;
        else if (readMeetSe2Controls(fd).hdr != enabled)
            result = -EIO;
    }
    ::close(fd);
    return result;
}

int V4l2Backend::setMeetSe2AutoFraming(std::optional<MeetSe2FramingMode> mode) const
{
    if (meetSe2UsbAddress(m_devicePath).empty())
        return -ENODEV;

    const int fd = openDevice();
    if (fd < 0)
        return -errno;

    MeetSe2ExtensionPayload command{0x00, 0x01, 0x00};
    if (mode) {
        switch (*mode) {
            case MeetSe2FramingMode::Group: command = {0x0d, 0x02, 0x00, 0xff}; break;
            case MeetSe2FramingMode::Single: command = {0x0d, 0x02, 0x01, 0x00}; break;
            case MeetSe2FramingMode::UpperBody: command = {0x0d, 0x02, 0x01, 0x01}; break;
        }
    }
    const int result = queryMeetSe2Extension(fd, UVC_SET_CUR, command) ? 0 : -errno;
    ::close(fd);
    return result;
}

int V4l2Backend::updateMeetSe2Gestures(const MeetSe2GestureChange &change, MeetSe2GestureSettings &requested) const
{
    if (meetSe2UsbAddress(m_devicePath).empty())
        return -ENODEV;
    if (change.zoomRatio && (*change.zoomRatio < 100 || *change.zoomRatio > 400))
        return -EINVAL;

    const int fd = openDevice();
    if (fd < 0)
        return -errno;

    const auto current = readMeetSe2Controls(fd).gestures;
    int result = 0;
    if (!current) {
        result = -EIO;
    } else {
        requested = {
            change.autoFraming.value_or(current->autoFraming),
            current->framingMode,
            change.zoomEnabled.value_or(current->zoomEnabled),
            change.zoomRatio.value_or(current->zoomRatio)
        };
        if (!(requested == *current)) {
            // Opcode 0x20 replaces all five gesture setting bytes in one write.
            MeetSe2ExtensionPayload command{
                0x20, 0x05, static_cast<uint8_t>(requested.autoFraming),
                requested.framingMode, static_cast<uint8_t>(requested.zoomEnabled),
                static_cast<uint8_t>(requested.zoomRatio & 0xff),
                static_cast<uint8_t>(requested.zoomRatio >> 8)
            };
            if (!queryMeetSe2Extension(fd, UVC_SET_CUR, command))
                result = -errno;
        }
    }
    ::close(fd);
    return result;
}

int V4l2Backend::setMeetSe2NoiseReduction(MeetSe2NoiseReduction level) const
{
    const auto value = static_cast<uint8_t>(level);
    if (value > static_cast<uint8_t>(MeetSe2NoiseReduction::Strong))
        return -EINVAL;
    return setMeetSe2MicrophoneControl(0x0a, value);
}

int V4l2Backend::setMeetSe2AudioAutoGain(bool enabled) const
{
    return setMeetSe2MicrophoneControl(0x17, static_cast<uint8_t>(enabled));
}

int V4l2Backend::setMeetSe2RadioDistance(MeetSe2RadioDistance distance) const
{
    const auto value = static_cast<uint8_t>(distance);
    if (value > static_cast<uint8_t>(MeetSe2RadioDistance::Far))
        return -EINVAL;
    return setMeetSe2MicrophoneControl(0x1b, value);
}

int V4l2Backend::setMeetSe2MicrophoneEnabled(bool enabled) const
{
    return setMeetSe2MicrophoneControl(0x1c, static_cast<uint8_t>(enabled));
}

int V4l2Backend::setMeetSe2MicrophoneControl(uint8_t opcode, uint8_t value) const
{
    if (meetSe2UsbAddress(m_devicePath).empty())
        return -ENODEV;

    const int fd = openDevice();
    if (fd < 0)
        return -errno;
    MeetSe2ExtensionPayload command{opcode, 0x01, value};
    const int result = queryMeetSe2Extension(fd, UVC_SET_CUR, command) ? 0 : -errno;
    ::close(fd);
    return result;
}

std::string V4l2Backend::cardName() const
{
    int fd = openDevice();
    if (fd < 0)
        return {};
    struct v4l2_capability cap{};
    std::string name;
    if (ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0)
        name = reinterpret_cast<const char *>(cap.card);
    ::close(fd);
    return name;
}

int V4l2Backend::getControl(uint32_t id)
{
    return getControlValue(id).value_or(-1);
}

std::optional<int> V4l2Backend::getControlValue(uint32_t id)
{
    int fd = openDevice();
    if (fd < 0)
        return std::nullopt;
    struct v4l2_control ctrl{};
    ctrl.id = id;
    const bool ok = ioctl(fd, VIDIOC_G_CTRL, &ctrl) == 0;
    ::close(fd);
    return ok ? std::optional<int>(ctrl.value) : std::nullopt;
}

bool V4l2Backend::setControl(uint32_t id, int value)
{
    int fd = openDevice();
    if (fd < 0)
        return false;
    struct v4l2_control ctrl{};
    ctrl.id = id;
    ctrl.value = value;
    bool ok = ioctl(fd, VIDIOC_S_CTRL, &ctrl) == 0;
    ::close(fd);
    return ok;
}

V4l2Backend::ControlRange V4l2Backend::queryRange(uint32_t id)
{
    ControlRange range{};
    int fd = openDevice();
    if (fd < 0)
        return range;

    struct v4l2_queryctrl qctrl{};
    qctrl.id = id;
    if (ioctl(fd, VIDIOC_QUERYCTRL, &qctrl) == 0) {
        range.min = qctrl.minimum;
        range.max = qctrl.maximum;
        range.step = qctrl.step == 0 ? 1 : qctrl.step;
        range.defaultValue = qctrl.default_value;
        range.valid = true;
        range.writable = (qctrl.flags & (V4L2_CTRL_FLAG_DISABLED | V4L2_CTRL_FLAG_READ_ONLY)) == 0;
    }
    ::close(fd);
    return range;
}

std::vector<int> V4l2Backend::queryMenuValues(uint32_t id)
{
    std::vector<int> values;
    const int fd = openDevice();
    if (fd < 0)
        return values;

    v4l2_queryctrl control{};
    control.id = id;
    if (ioctl(fd, VIDIOC_QUERYCTRL, &control) == 0 && control.type == V4L2_CTRL_TYPE_MENU &&
        control.minimum >= 0 && (control.flags & (V4L2_CTRL_FLAG_DISABLED | V4L2_CTRL_FLAG_READ_ONLY)) == 0) {
        for (int64_t index = control.minimum; index <= control.maximum; ++index) {
            v4l2_querymenu item{};
            item.id = id;
            item.index = static_cast<uint32_t>(index);
            if (ioctl(fd, VIDIOC_QUERYMENU, &item) == 0)
                values.push_back(static_cast<int>(index));
        }
    }
    ::close(fd);
    return values;
}

bool V4l2Backend::setBrightness(int value) { return setControl(V4L2_CID_BRIGHTNESS, value); }
int V4l2Backend::getBrightness() { return getControl(V4L2_CID_BRIGHTNESS); }
V4l2Backend::ControlRange V4l2Backend::getBrightnessRange() { return queryRange(V4L2_CID_BRIGHTNESS); }

bool V4l2Backend::setContrast(int value) { return setControl(V4L2_CID_CONTRAST, value); }
int V4l2Backend::getContrast() { return getControl(V4L2_CID_CONTRAST); }
V4l2Backend::ControlRange V4l2Backend::getContrastRange() { return queryRange(V4L2_CID_CONTRAST); }

bool V4l2Backend::setSaturation(int value) { return setControl(V4L2_CID_SATURATION, value); }
int V4l2Backend::getSaturation() { return getControl(V4L2_CID_SATURATION); }
V4l2Backend::ControlRange V4l2Backend::getSaturationRange() { return queryRange(V4L2_CID_SATURATION); }

bool V4l2Backend::setWhiteBalanceAuto(bool enabled) { return setControl(V4L2_CID_AUTO_WHITE_BALANCE, enabled ? 1 : 0); }
bool V4l2Backend::getWhiteBalanceAuto() { return getControl(V4L2_CID_AUTO_WHITE_BALANCE) == 1; }
bool V4l2Backend::setWhiteBalanceTemperature(int kelvin) { return setControl(V4L2_CID_WHITE_BALANCE_TEMPERATURE, kelvin); }
int V4l2Backend::getWhiteBalanceTemperature() { return getControl(V4L2_CID_WHITE_BALANCE_TEMPERATURE); }
V4l2Backend::ControlRange V4l2Backend::getWhiteBalanceTemperatureRange() { return queryRange(V4L2_CID_WHITE_BALANCE_TEMPERATURE); }

bool V4l2Backend::queryWhiteBalanceChannels(unsigned long request, WhiteBalanceChannels &channels) const
{
    const int fd = openDevice();
    if (fd < 0)
        return false;

    // Red and blue share one UVC component control. Submit both fields together.
    std::array<v4l2_ext_control, 2> values{};
    values[0].id = V4L2_CID_RED_BALANCE;
    values[0].value = channels.red;
    values[1].id = V4L2_CID_BLUE_BALANCE;
    values[1].value = channels.blue;

    v4l2_ext_controls controls{};
    controls.which = V4L2_CTRL_WHICH_CUR_VAL;
    controls.count = values.size();
    controls.controls = values.data();
    const bool ok = ioctl(fd, request, &controls) == 0;
    ::close(fd);

    if (ok)
        channels = {values[0].value, values[1].value};
    return ok;
}

std::optional<V4l2Backend::WhiteBalanceChannels> V4l2Backend::getWhiteBalanceChannels() const
{
    WhiteBalanceChannels channels{};
    if (!queryWhiteBalanceChannels(VIDIOC_G_EXT_CTRLS, channels))
        return std::nullopt;
    return channels;
}

bool V4l2Backend::setWhiteBalanceChannels(WhiteBalanceChannels channels) const
{
    return queryWhiteBalanceChannels(VIDIOC_S_EXT_CTRLS, channels);
}

bool V4l2Backend::setPanAbsolute(int value) { return setControl(V4L2_CID_PAN_ABSOLUTE, value); }
int V4l2Backend::getPanAbsolute() { return getControl(V4L2_CID_PAN_ABSOLUTE); }
V4l2Backend::ControlRange V4l2Backend::getPanRange() { return queryRange(V4L2_CID_PAN_ABSOLUTE); }

bool V4l2Backend::setTiltAbsolute(int value) { return setControl(V4L2_CID_TILT_ABSOLUTE, value); }
int V4l2Backend::getTiltAbsolute() { return getControl(V4L2_CID_TILT_ABSOLUTE); }
V4l2Backend::ControlRange V4l2Backend::getTiltRange() { return queryRange(V4L2_CID_TILT_ABSOLUTE); }

bool V4l2Backend::setZoomAbsolute(int value) { return setControl(V4L2_CID_ZOOM_ABSOLUTE, value); }
int V4l2Backend::getZoomAbsolute() { return getControl(V4L2_CID_ZOOM_ABSOLUTE); }
V4l2Backend::ControlRange V4l2Backend::getZoomRange() { return queryRange(V4L2_CID_ZOOM_ABSOLUTE); }

bool V4l2Backend::setAutoExposure(bool automatic)
{
    return setControl(V4L2_CID_EXPOSURE_AUTO, automatic ? V4L2_EXPOSURE_AUTO : V4L2_EXPOSURE_MANUAL);
}

bool V4l2Backend::setExposureAbsolute(int value) { return setControl(V4L2_CID_EXPOSURE_ABSOLUTE, value); }

bool V4l2Backend::setAutoFocus(bool enabled) { return setControl(V4L2_CID_FOCUS_AUTO, enabled ? 1 : 0); }
bool V4l2Backend::getAutoFocus() { return getControl(V4L2_CID_FOCUS_AUTO) == 1; }
bool V4l2Backend::setFocusAbsolute(int value) { return setControl(V4L2_CID_FOCUS_ABSOLUTE, value); }
int V4l2Backend::getFocusAbsolute() { return getControl(V4L2_CID_FOCUS_ABSOLUTE); }
