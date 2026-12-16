#include "VideoSystem.h"
#include "V4l2Backend.h"
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <linux/videodev2.h>
#include <mutex>
#include <thread>

namespace {

using ObsbotUvc::Payload;
constexpr uint32_t unavailableFlags = V4L2_CTRL_FLAG_DISABLED | V4L2_CTRL_FLAG_READ_ONLY;
enum class Recipient : uint8_t { CameraControl = 0x02, DeviceInfo = 0x0d };
constexpr uint16_t kMeetSe2GetFirmwareVersion = 0x0408;
constexpr uint16_t kMeetSe2SetFaceFocus = 0x3602;
constexpr uint16_t kMeetSe2GetHighResolutionMode = 0xdcc2;
constexpr uint16_t kMeetSe2SetHighResolutionMode = 0xdc82;
constexpr uint16_t kMeetSe2GetAutoOrientation = 0x3e82;
constexpr uint16_t kMeetSe2SetAutoOrientation = 0x3ec2;
constexpr uint16_t kMeetSe2GetAutoSleep = 0xa182;
constexpr uint16_t kMeetSe2SetAutoSleep = 0xa1c2;
constexpr uint16_t kMeetSe2SetSleeping = 0xa0c2;
constexpr uint8_t kMeetSe2SleepBackgroundUploadSelector = 5;
constexpr uint16_t kMeetSe2SleepBackgroundChunkSize = 51;
std::mutex meetSe2FramedMutex;
std::mutex meetSe2SleepBackgroundMutex;
uint16_t meetSe2FrameSequence = 1;

void writeLe16(Payload &payload, size_t offset, uint16_t value)
{
    payload[offset] = static_cast<uint8_t>(value & 0xffu);
    payload[offset + 1] = static_cast<uint8_t>(value >> 8u);
}

uint16_t readLe16(const Payload &payload, size_t offset)
{
    return static_cast<uint16_t>(payload[offset] | (unsigned(payload[offset + 1]) << 8u));
}

void writeLe32(Payload &payload, size_t offset, uint32_t value)
{
    writeLe16(payload, offset, value & 0xffffu);
    writeLe16(payload, offset + 2, static_cast<uint16_t>(value >> 16u));
}

uint32_t readLe32(const Payload &payload, size_t offset)
{
    return readLe16(payload, offset) | (uint32_t(readLe16(payload, offset + 2)) << 16u);
}

uint16_t crc16Usb(const unsigned char *data, size_t size)
{
    uint32_t crc = 0xffffu;
    for (size_t index = 0; index < size; ++index) {
        crc ^= data[index];
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc & 1u) ? (crc >> 1u) ^ 0xa001u : crc >> 1u;
    }
    return static_cast<uint16_t>(crc ^ 0xffffu);
}

struct MeetSe2FrameArgument {
    uint32_t value = 0;
    uint8_t length = 4;
    uint8_t flags = 0x25;
};

// Selector 2 has one reply mailbox. Hold the same lock for writes and request/reply pairs.
int sendMeetSe2Frame(int fd, Recipient recipient, uint16_t commandId, uint16_t sequence,
                     std::optional<MeetSe2FrameArgument> argument)
{
    Payload frame{0xaa, 0x01, 0, 0, 12, 0, 0, 0, 0x0a, static_cast<uint8_t>(recipient)};
    if (argument)
        frame[1] = argument->flags;
    writeLe16(frame, 2, sequence);
    writeLe16(frame, 10, commandId);
    writeLe16(frame, 6, crc16Usb(frame.data(), 12));
    if (argument) {
        writeLe16(frame, 12, argument->length);
        for (size_t index = 0; index < argument->length; ++index)
            frame[16 + index] = (argument->value >> (8 * index)) & 0xffu;
        writeLe16(frame, 14, crc16Usb(frame.data() + 12, 4 + argument->length));
    }
    return ObsbotUvc::query(fd, ObsbotUvc::Request::SetCurrent, frame, 2) ? 0 : -errno;
}

std::optional<uint32_t> readMeetSe2FrameValue(int fd, Recipient recipient, uint16_t commandId, uint16_t dataLength)
{
    const uint16_t sequence = meetSe2FrameSequence++;
    if (sendMeetSe2Frame(fd, recipient, commandId, sequence, std::nullopt) != 0)
        return std::nullopt;

    for (int attempt = 0; attempt < 6; ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
        Payload reply{};
        if (!ObsbotUvc::query(fd, ObsbotUvc::Request::GetCurrent, reply, 2))
            return std::nullopt;
        if (reply[0] != 0xaa || reply[1] != 0x29 || readLe16(reply, 2) != sequence ||
            readLe16(reply, 4) != 12 || reply[8] != static_cast<uint8_t>(recipient) || reply[9] != 0x0a ||
            readLe16(reply, 10) != commandId || readLe16(reply, 12) != dataLength)
            continue;

        const uint16_t headerCrc = readLe16(reply, 6);
        const uint16_t dataCrc = readLe16(reply, 14);
        writeLe16(reply, 6, 0);
        writeLe16(reply, 14, 0);
        if (headerCrc != crc16Usb(reply.data(), 12) || dataCrc != crc16Usb(reply.data() + 12, 4 + dataLength))
            continue;

        if (dataLength == 1)
            return reply[16];
        return readLe32(reply, 16);
    }
    return std::nullopt;
}

std::optional<int> readMeetSe2WideAutoSleepSeconds(int fd)
{
    const auto seconds = readMeetSe2FrameValue(fd, Recipient::CameraControl, kMeetSe2GetAutoSleep, 4);
    if (!seconds)
        return std::nullopt;
    return *seconds <= INT32_MAX ? static_cast<int>(*seconds) : static_cast<int>(int64_t(*seconds) - 0x100000000LL);
}

V4l2Backend::MeetSe2Controls readMeetSe2Controls(int fd)
{
    Payload status{};
    if (!ObsbotUvc::readStatus(fd, status, 0x27))
        return {};

    V4l2Backend::MeetSe2Controls controls;
    if (status[6] <= 1)
        controls.hdr = status[6] != 0;
    if (status[0x0d] <= 1)
        controls.faceFocus = status[0x0d] != 0;
    if (status[0x08] <= static_cast<uint8_t>(V4l2Backend::MeetSe2NoiseReduction::Strong))
        controls.noiseReduction = static_cast<V4l2Backend::MeetSe2NoiseReduction>(status[0x08]);
    if (status[0x19] <= 1)
        controls.audioAutoGain = status[0x19] != 0;
    if (status[0x09] == 1 || status[0x09] == 3)
        controls.sleeping = status[0x09] == 3;
    if ((status[0x1a] & 0x03u) == 0x03) {
        controls.sleepBackgroundIndex = status[0x1b];
        controls.hasCustomSleepBackground = (status[0x1a] & (1u << unsigned(V4l2Backend::kMeetSe2CustomSleepBackgroundIndex))) != 0;
    }
    const int timeout = readLe16(status, 0x0a);
    controls.autoSleepSeconds = timeout < 0x8000 ? timeout : timeout - 0x10000;
    if (status[0x10] <= 1)
        controls.microphoneDuringSleep = status[0x10] != 0;
    if (status[0x13] <= 1)
        controls.mirror = status[0x13] != 0;
    if (status[0x21] <= 3)
        controls.statusLightLevel = status[0x21];
    const uint8_t distance = status[0x22] & 0x0fu;
    if (distance <= static_cast<uint8_t>(V4l2Backend::MeetSe2RadioDistance::Far))
        controls.radioDistance = static_cast<V4l2Backend::MeetSe2RadioDistance>(distance);
    controls.microphoneEnabled = (status[0x22] & 0x10u) != 0;
    switch (status[0x0c]) {
        // The camera can apply the upside-down correction itself.
        case 0x00:
        case 0x04: controls.portraitRotation = 0; break;
        case 0x02: controls.portraitRotation = -90; break;
        case 0x05: controls.portraitRotation = 90; break;
        default: break;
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
    const unsigned gestureSettings = readLe16(status, 0x26);
    const auto zoomRatio = static_cast<uint16_t>(gestureSettings >> 4u);
    if (zoomRatio >= 100 && zoomRatio <= 400) {
        controls.gestures = V4l2Backend::MeetSe2GestureSettings{
            (gestureSettings & 0x01u) != 0,
            static_cast<uint8_t>((gestureSettings >> 1u) & 0x03u),
            (gestureSettings & 0x08u) != 0,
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

bool V4l2Backend::open(const std::string &path)
{
    const int fd = ::open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        close();
        return false;
    }
    ::close(fd);
    m_devicePath = path;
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
    return ::open(m_devicePath.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
}

std::string V4l2Backend::findObsbotDevice(const std::string &meetSe2Port)
{
    return findCaptureDevice(meetSe2Port.empty() ? CaptureDeviceType::AnyObsbot : CaptureDeviceType::MeetSe2,
                             meetSe2Port);
}

std::string V4l2Backend::findMeetSe2Device(const std::string &requestedPath)
{
    if (requestedPath.empty())
        return findCaptureDevice(CaptureDeviceType::MeetSe2);
    const auto port = meetSe2UsbPort(requestedPath);
    return port.empty() ? std::string{} : findCaptureDevice(CaptureDeviceType::MeetSe2, port);
}

std::string V4l2Backend::findOtherObsbotDevice()
{
    return findCaptureDevice(CaptureDeviceType::OtherObsbot);
}

std::string V4l2Backend::findCaptureDevice(CaptureDeviceType type, const std::string &meetSe2Port)
{
    namespace fs = std::filesystem;
    std::error_code error;
    fs::directory_iterator it(VideoSystem::sysfsDirectory(), error);
    for (; !error && it != fs::directory_iterator{}; it.increment(error)) {
        const auto name = it->path().filename().string();
        if (name.compare(0, 5, "video") != 0)
            continue;

        const std::string path = VideoSystem::devicePath(name);
        if (type == CaptureDeviceType::MeetSe2) {
            const auto port = meetSe2UsbPort(path);
            if (port.empty() || (!meetSe2Port.empty() && port != meetSe2Port))
                continue;
        }
        int fd = ::open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            continue;

        struct v4l2_capability cap{};
        if (VideoSystem::request(fd, &cap, VIDIOC_QUERYCAP) == 0) {
            std::string card(reinterpret_cast<const char *>(cap.card));
            bool isVideoCapture = (cap.device_caps & V4L2_CAP_VIDEO_CAPTURE) != 0;
            if (isVideoCapture && (type == CaptureDeviceType::MeetSe2 || card.find("OBSBOT") != std::string::npos) &&
                (type != CaptureDeviceType::OtherObsbot ||
                 (std::memcmp(cap.bus_info, "usb-", 4) == 0 && meetSe2UsbPort(path).empty()))) {
                ::close(fd);
                return path;
            }
        }
        ::close(fd);
    }
    return {};
}

std::string V4l2Backend::meetSe2UsbPort(const std::string &devicePath)
{
    namespace fs = std::filesystem;
    std::error_code error;
    const auto device = fs::canonical(devicePath, error).filename().string();
    if (error || device.compare(0, 5, "video") != 0)
        return {};

    const auto usbPath = fs::canonical(fs::path(VideoSystem::sysfsDirectory()) / device / "device" / "..", error);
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

std::optional<uint32_t> V4l2Backend::getMeetSe2FirmwareVersion() const
{
    if (meetSe2UsbAddress(m_devicePath).empty())
        return {};
    const int fd = openDevice();
    if (fd < 0)
        return {};
    const std::lock_guard<std::mutex> lock(meetSe2FramedMutex);
    const auto version = readMeetSe2FrameValue(fd, Recipient::DeviceInfo, kMeetSe2GetFirmwareVersion, 8);
    ::close(fd);
    return version == 0 ? std::nullopt : version;
}

std::optional<bool> V4l2Backend::getMeetSe2FramedFlag(uint16_t commandId, uint16_t dataLength) const
{
    if (meetSe2UsbAddress(m_devicePath).empty())
        return std::nullopt;
    const int fd = openDevice();
    if (fd < 0)
        return std::nullopt;

    const std::lock_guard<std::mutex> lock(meetSe2FramedMutex);
    const auto value = readMeetSe2FrameValue(fd, Recipient::CameraControl, commandId, dataLength);
    ::close(fd);
    if (!value || *value > 1)
        return std::nullopt;
    return *value == 1;
}

std::optional<bool> V4l2Backend::getMeetSe2HighResolutionMode() const
{
    return getMeetSe2FramedFlag(kMeetSe2GetHighResolutionMode, 1);
}

std::optional<bool> V4l2Backend::getMeetSe2AutoOrientation() const
{
    return getMeetSe2FramedFlag(kMeetSe2GetAutoOrientation, 4);
}

std::optional<int> V4l2Backend::getMeetSe2WideAutoSleepSeconds() const
{
    if (meetSe2UsbAddress(m_devicePath).empty())
        return std::nullopt;
    const int fd = openDevice();
    if (fd < 0)
        return std::nullopt;
    const std::lock_guard<std::mutex> lock(meetSe2FramedMutex);
    const auto seconds = readMeetSe2WideAutoSleepSeconds(fd);
    ::close(fd);
    return seconds;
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
        Payload command{0x01, 0x01, static_cast<unsigned char>(enabled)};
        if (!ObsbotUvc::query(fd, ObsbotUvc::Request::SetCurrent, command))
            result = -errno;
        else if (readMeetSe2Controls(fd).hdr != enabled)
            result = -EIO;
    }
    ::close(fd);
    return result;
}

int V4l2Backend::setMeetSe2FaceFocus(bool enabled) const
{
    if (meetSe2UsbAddress(m_devicePath).empty())
        return -ENODEV;
    const int fd = openDevice();
    if (fd < 0)
        return -errno;

    int result;
    {
        const std::lock_guard<std::mutex> lock(meetSe2FramedMutex);
        result = sendMeetSe2Frame(fd, Recipient::CameraControl, kMeetSe2SetFaceFocus,
                                 meetSe2FrameSequence++, MeetSe2FrameArgument{uint32_t(enabled)});
    }
    if (result == 0) {
        result = -EIO;
        for (int attempt = 0; attempt < 5; ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            if (readMeetSe2Controls(fd).faceFocus == enabled) {
                result = 0;
                break;
            }
        }
    }
    ::close(fd);
    return result;
}

int V4l2Backend::setMeetSe2Mirror(bool mirrored) const
{
    const int result = setMeetSe2ByteControl(ObsbotUvc::Opcode::Mirror, static_cast<uint8_t>(mirrored));
    if (result != 0)
        return result;

    for (int attempt = 0; attempt < 5; ++attempt) {
        if (getMeetSe2Controls().mirror == mirrored)
            return 0;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return -EIO;
}

int V4l2Backend::setMeetSe2AutoFraming(std::optional<MeetSe2FramingMode> mode) const
{
    if (meetSe2UsbAddress(m_devicePath).empty())
        return -ENODEV;

    const int fd = openDevice();
    if (fd < 0)
        return -errno;

    Payload command{0x00, 0x01, 0x00};
    if (mode) {
        switch (*mode) {
            case MeetSe2FramingMode::Group: command = {0x0d, 0x02, 0x00, 0xff}; break;
            case MeetSe2FramingMode::Single: command = {0x0d, 0x02, 0x01, 0x00}; break;
            case MeetSe2FramingMode::UpperBody: command = {0x0d, 0x02, 0x01, 0x01}; break;
        }
    }
    const int result = ObsbotUvc::query(fd, ObsbotUvc::Request::SetCurrent, command) ? 0 : -errno;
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
            Payload command{
                0x20, 0x05, static_cast<uint8_t>(requested.autoFraming),
                requested.framingMode, static_cast<uint8_t>(requested.zoomEnabled),
                static_cast<uint8_t>(requested.zoomRatio & 0xffu),
                static_cast<uint8_t>(requested.zoomRatio >> 8u)
            };
            if (!ObsbotUvc::query(fd, ObsbotUvc::Request::SetCurrent, command))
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
    return setMeetSe2ByteControl(ObsbotUvc::Opcode::NoiseReduction, value);
}

int V4l2Backend::setMeetSe2AudioAutoGain(bool enabled) const
{
    return setMeetSe2ByteControl(ObsbotUvc::Opcode::AudioAutoGain, static_cast<uint8_t>(enabled));
}

int V4l2Backend::setMeetSe2RadioDistance(MeetSe2RadioDistance distance) const
{
    const auto value = static_cast<uint8_t>(distance);
    if (value > static_cast<uint8_t>(MeetSe2RadioDistance::Far))
        return -EINVAL;
    return setMeetSe2ByteControl(ObsbotUvc::Opcode::RadioDistance, value);
}

int V4l2Backend::setMeetSe2MicrophoneEnabled(bool enabled) const
{
    return setMeetSe2ByteControl(ObsbotUvc::Opcode::Microphone, static_cast<uint8_t>(enabled));
}

int V4l2Backend::setMeetSe2StatusLightLevel(int level) const
{
    if (level < 0 || level > 3)
        return -EINVAL;
    const int result = setMeetSe2ByteControl(ObsbotUvc::Opcode::StatusLight, static_cast<uint8_t>(level));
    if (result != 0)
        return result;

    for (int attempt = 0; attempt < 5; ++attempt) {
        if (getMeetSe2Controls().statusLightLevel == level)
            return 0;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return -EIO;
}

int V4l2Backend::setMeetSe2HighResolutionMode(bool enabled) const
{
    if (meetSe2UsbAddress(m_devicePath).empty())
        return -ENODEV;
    const int fd = openDevice();
    if (fd < 0)
        return -errno;

    const std::lock_guard<std::mutex> lock(meetSe2FramedMutex);
    const int result = sendMeetSe2Frame(fd, Recipient::CameraControl, kMeetSe2SetHighResolutionMode,
                                        meetSe2FrameSequence++, MeetSe2FrameArgument{uint32_t(enabled), 1});
    ::close(fd);
    return result;
}

int V4l2Backend::setMeetSe2AutoOrientation(bool enabled) const
{
    if (meetSe2UsbAddress(m_devicePath).empty())
        return -ENODEV;
    const int fd = openDevice();
    if (fd < 0)
        return -errno;

    const std::lock_guard<std::mutex> lock(meetSe2FramedMutex);
    int result = sendMeetSe2Frame(fd, Recipient::CameraControl, kMeetSe2SetAutoOrientation,
                                 meetSe2FrameSequence++, MeetSe2FrameArgument{uint32_t(enabled), 4, 0x21});
    if (result == 0) {
        // The setter's reply is variable. Give the camera time to apply the change and read it back.
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        result = readMeetSe2FrameValue(fd, Recipient::CameraControl, kMeetSe2GetAutoOrientation, 4) == uint32_t(enabled)
            ? 0 : -EIO;
    }
    ::close(fd);
    return result;
}

int V4l2Backend::setMeetSe2Sleeping(bool sleeping) const
{
    if (meetSe2UsbAddress(m_devicePath).empty())
        return -ENODEV;
    const int fd = openDevice();
    if (fd < 0)
        return -errno;

    const std::lock_guard<std::mutex> lock(meetSe2FramedMutex);
    const int result = sendMeetSe2Frame(fd, Recipient::CameraControl, kMeetSe2SetSleeping,
                                        meetSe2FrameSequence++, MeetSe2FrameArgument{uint32_t(sleeping)});
    ::close(fd);
    return result;
}

int V4l2Backend::setMeetSe2SleepBackground(int index) const
{
    if (index != 0 && index != 1 && index != kMeetSe2CustomSleepBackgroundIndex)
        return -EINVAL;
    if (meetSe2UsbAddress(m_devicePath).empty())
        return -ENODEV;

    const int fd = openDevice();
    if (fd < 0)
        return -errno;

    const std::lock_guard<std::mutex> lock(meetSe2SleepBackgroundMutex);
    if (index == kMeetSe2CustomSleepBackgroundIndex && !readMeetSe2Controls(fd).hasCustomSleepBackground) {
        ::close(fd);
        return -ENOENT;
    }

    Payload command{0x0e, 0x02, 0x00, static_cast<uint8_t>(index)};
    int result = -EIO;
    if (ObsbotUvc::query(fd, ObsbotUvc::Request::SetCurrent, command)) {
        for (int attempt = 0; attempt < 5; ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            if (readMeetSe2Controls(fd).sleepBackgroundIndex == index) {
                result = 0;
                break;
            }
        }
    } else {
        result = -errno;
    }
    ::close(fd);
    return result;
}

int V4l2Backend::uploadMeetSe2SleepBackground(const std::string &expectedAddress,
                                             const uint8_t *jpeg, size_t size) const
{
    if (!jpeg || size < 4 || size > UINT32_MAX || jpeg[0] != 0xff || jpeg[1] != 0xd8 ||
        jpeg[size - 2] != 0xff || jpeg[size - 1] != 0xd9)
        return -EINVAL;
    if (expectedAddress.empty())
        return -ENODEV;

    const std::lock_guard<std::mutex> lock(meetSe2SleepBackgroundMutex);
    const int fd = openDevice();
    if (fd < 0)
        return -errno;
    // The device node may have been reused while the user selected an image.
    if (meetSe2UsbAddress(m_devicePath) != expectedAddress) {
        ::close(fd);
        return -ENODEV;
    }

    const auto send = [fd](Payload &payload) {
        return ObsbotUvc::query(fd, ObsbotUvc::Request::SetCurrent, payload, kMeetSe2SleepBackgroundUploadSelector);
    };
    const auto transfer = [&]() -> int {
        // The fixed slot is separate from the two built-in images.
        constexpr char path[] = "/app/private/mask3.jpg";
        Payload start{};
        writeLe32(start, 1, static_cast<uint32_t>(size));
        writeLe16(start, 5, kMeetSe2SleepBackgroundChunkSize);
        std::copy_n(path, sizeof(path), start.begin() + 7);
        if (!send(start))
            return -errno;
        std::this_thread::sleep_for(std::chrono::milliseconds(12));

        uint32_t sequence = 0;
        size_t offset = 0;
        while (offset < size) {
            const auto length = static_cast<uint16_t>(std::min<size_t>(kMeetSe2SleepBackgroundChunkSize, size - offset));
            Payload chunk{0x04};
            writeLe32(chunk, 1, ++sequence);
            writeLe16(chunk, 7, length);
            std::copy_n(jpeg + offset, length, chunk.begin() + 9);
            writeLe16(chunk, 5, crc16Usb(chunk.data() + 1, 8 + length));
            if (!send(chunk))
                return -errno;
            offset += length;
        }

        for (int attempt = 0; attempt < 100; ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            Payload reply{};
            if (!ObsbotUvc::query(fd, ObsbotUvc::Request::GetCurrent, reply, kMeetSe2SleepBackgroundUploadSelector))
                return -errno;
            if (reply[0] == 2 && readLe32(reply, 1) == sequence &&
                readLe32(reply, 5) == size && readLe16(reply, 9) == kMeetSe2SleepBackgroundChunkSize)
                return 0;
        }
        return -EIO;
    };

    int result = -EOPNOTSUPP;
    if (readMeetSe2Controls(fd).sleepBackgroundIndex) {
        Payload reset{0x01};
        if (send(reset)) {
            result = transfer();
            if (!send(reset) && result == 0)
                result = -errno;
        } else {
            result = -errno;
        }
        if (result == 0) {
            const auto controls = readMeetSe2Controls(fd);
            if (!controls.hasCustomSleepBackground || controls.sleepBackgroundIndex != kMeetSe2CustomSleepBackgroundIndex)
                result = -EIO;
        }
    }
    ::close(fd);
    return result;
}

int V4l2Backend::setMeetSe2AutoSleepSeconds(int seconds, bool wideTimer) const
{
    const int limit = wideTimer ? kMeetSe2AutoSleepLimit : kMeetSe2LegacyAutoSleepLimit;
    if (seconds < -limit || seconds > limit)
        return -EINVAL;
    if (meetSe2UsbAddress(m_devicePath).empty())
        return -ENODEV;
    const int fd = openDevice();
    if (fd < 0)
        return -errno;

    int result;
    if (wideTimer) {
        const std::lock_guard<std::mutex> lock(meetSe2FramedMutex);
        result = sendMeetSe2Frame(fd, Recipient::CameraControl, kMeetSe2SetAutoSleep,
                                  meetSe2FrameSequence++, MeetSe2FrameArgument{static_cast<uint32_t>(seconds)});
        if (result == 0) {
            result = -EIO;
            for (int attempt = 0; attempt < 3; ++attempt) {
                if (readMeetSe2WideAutoSleepSeconds(fd) == seconds) {
                    result = 0;
                    break;
                }
            }
        }
    } else {
        Payload command{0x0b, 2};
        writeLe16(command, 2, static_cast<uint16_t>(seconds));
        result = ObsbotUvc::query(fd, ObsbotUvc::Request::SetCurrent, command) ? 0 : -errno;
    }
    ::close(fd);
    return result;
}

int V4l2Backend::setMeetSe2MicrophoneDuringSleep(bool enabled) const
{
    return setMeetSe2ByteControl(ObsbotUvc::Opcode::MicrophoneDuringSleep, static_cast<uint8_t>(enabled));
}

int V4l2Backend::setMeetSe2ByteControl(ObsbotUvc::Opcode opcode, uint8_t value) const
{
    if (meetSe2UsbAddress(m_devicePath).empty())
        return -ENODEV;

    const int fd = openDevice();
    if (fd < 0)
        return -errno;
    const int result = ObsbotUvc::setByte(fd, opcode, value) ? 0 : -errno;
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
    if (VideoSystem::request(fd, &cap, VIDIOC_QUERYCAP) == 0)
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
    const bool ok = VideoSystem::request(fd, &ctrl, VIDIOC_G_CTRL) == 0;
    ::close(fd);
    return ok ? std::optional<int>(ctrl.value) : std::nullopt;
}

bool V4l2Backend::setControl(ControlId control, int value)
{
    int fd = openDevice();
    if (fd < 0)
        return false;
    struct v4l2_control ctrl{};
    ctrl.id = control.id;
    ctrl.value = value;
    bool ok = VideoSystem::request(fd, &ctrl, VIDIOC_S_CTRL) == 0;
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
    if (VideoSystem::request(fd, &qctrl, VIDIOC_QUERYCTRL) == 0) {
        range.min = qctrl.minimum;
        range.max = qctrl.maximum;
        range.step = qctrl.step <= 0 ? 1 : qctrl.step;
        range.defaultValue = qctrl.default_value;
        range.valid = true;
        range.writable = (qctrl.flags & unavailableFlags) == 0;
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
    if (VideoSystem::request(fd, &control, VIDIOC_QUERYCTRL) == 0 && control.type == V4L2_CTRL_TYPE_MENU &&
        control.minimum >= 0 && (control.flags & unavailableFlags) == 0) {
        for (int64_t index = control.minimum; index <= control.maximum; ++index) {
            v4l2_querymenu item{};
            item.id = id;
            item.index = static_cast<uint32_t>(index);
            if (VideoSystem::request(fd, &item, VIDIOC_QUERYMENU) == 0)
                values.push_back(static_cast<int>(index));
        }
    }
    ::close(fd);
    return values;
}

bool V4l2Backend::setBrightness(int value) { return setControl(ControlId{V4L2_CID_BRIGHTNESS}, value); }
int V4l2Backend::getBrightness() { return getControl(V4L2_CID_BRIGHTNESS); }
V4l2Backend::ControlRange V4l2Backend::getBrightnessRange() { return queryRange(V4L2_CID_BRIGHTNESS); }

bool V4l2Backend::setContrast(int value) { return setControl(ControlId{V4L2_CID_CONTRAST}, value); }
int V4l2Backend::getContrast() { return getControl(V4L2_CID_CONTRAST); }
V4l2Backend::ControlRange V4l2Backend::getContrastRange() { return queryRange(V4L2_CID_CONTRAST); }

bool V4l2Backend::setSaturation(int value) { return setControl(ControlId{V4L2_CID_SATURATION}, value); }
int V4l2Backend::getSaturation() { return getControl(V4L2_CID_SATURATION); }
V4l2Backend::ControlRange V4l2Backend::getSaturationRange() { return queryRange(V4L2_CID_SATURATION); }

bool V4l2Backend::setWhiteBalanceAuto(bool enabled) { return setControl(ControlId{V4L2_CID_AUTO_WHITE_BALANCE}, enabled ? 1 : 0); }
bool V4l2Backend::getWhiteBalanceAuto() { return getControl(V4L2_CID_AUTO_WHITE_BALANCE) == 1; }
bool V4l2Backend::setWhiteBalanceTemperature(int kelvin) { return setControl(ControlId{V4L2_CID_WHITE_BALANCE_TEMPERATURE}, kelvin); }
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
    const bool ok = VideoSystem::request(fd, &controls, request) == 0;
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

bool V4l2Backend::setPanAbsolute(int value) { return setControl(ControlId{V4L2_CID_PAN_ABSOLUTE}, value); }
int V4l2Backend::getPanAbsolute() { return getControl(V4L2_CID_PAN_ABSOLUTE); }
V4l2Backend::ControlRange V4l2Backend::getPanRange() { return queryRange(V4L2_CID_PAN_ABSOLUTE); }

bool V4l2Backend::setTiltAbsolute(int value) { return setControl(ControlId{V4L2_CID_TILT_ABSOLUTE}, value); }
int V4l2Backend::getTiltAbsolute() { return getControl(V4L2_CID_TILT_ABSOLUTE); }
V4l2Backend::ControlRange V4l2Backend::getTiltRange() { return queryRange(V4L2_CID_TILT_ABSOLUTE); }

bool V4l2Backend::setZoomAbsolute(int value) { return setControl(ControlId{V4L2_CID_ZOOM_ABSOLUTE}, value); }
int V4l2Backend::getZoomAbsolute() { return getControl(V4L2_CID_ZOOM_ABSOLUTE); }
V4l2Backend::ControlRange V4l2Backend::getZoomRange() { return queryRange(V4L2_CID_ZOOM_ABSOLUTE); }

bool V4l2Backend::setAutoExposure(bool automatic)
{
    return setControl(ControlId{V4L2_CID_EXPOSURE_AUTO}, automatic ? V4L2_EXPOSURE_AUTO : V4L2_EXPOSURE_MANUAL);
}

bool V4l2Backend::setExposureAbsolute(int value) { return setControl(ControlId{V4L2_CID_EXPOSURE_ABSOLUTE}, value); }

bool V4l2Backend::setAutoFocus(bool enabled) { return setControl(ControlId{V4L2_CID_FOCUS_AUTO}, enabled ? 1 : 0); }
bool V4l2Backend::getAutoFocus() { return getControl(V4L2_CID_FOCUS_AUTO) == 1; }
bool V4l2Backend::setFocusAbsolute(int value) { return setControl(ControlId{V4L2_CID_FOCUS_ABSOLUTE}, value); }
int V4l2Backend::getFocusAbsolute() { return getControl(V4L2_CID_FOCUS_ABSOLUTE); }
