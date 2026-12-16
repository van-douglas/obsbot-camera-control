#include "MeetSe2Preview.h"
#include "V4l2Backend.h"

#include <QBuffer>
#include <QDebug>
#include <QImageReader>
#include <QElapsedTimer>
#include <QFile>
#include <QMutexLocker>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <linux/usbdevice_fs.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <utility>
#include <system_error>

namespace {

constexpr unsigned kStreamInterface = 1;
constexpr unsigned kStreamEndpoint = 0x82;
using ObsbotUvc::Request;
enum class StreamSelector : quint16 { Probe = 0x0100, Commit = 0x0200 };
constexpr quint32 kInterval100Fps = 100000; // UVC intervals are in 100 ns units.
constexpr int kMaxFrameBytes = 4 * 1024 * 1024;
constexpr int kFrameTimeoutMs = 6000;
using StreamControl = std::array<unsigned char, 26>;

QImage decodeFrame(QByteArray &frame, const QSize &expected)
{
    QBuffer buffer(&frame);
    if (!buffer.open(QIODevice::ReadOnly))
        return {};
    QImageReader reader(&buffer, "JPEG");
    reader.setAutoDetectImageFormat(false);
    if (reader.size() != expected)
        return {};
    return reader.read();
}

QString usbError()
{
    return QString::fromStdString(std::generic_category().message(errno));
}

bool is100Fps(const StreamControl &control)
{
    return control[2] == 1 && control[3] == 1 &&
           qFromLittleEndian<quint32>(control.data() + 4) == kInterval100Fps;
}

bool streamControl(int fd, Request request, StreamSelector selector, StreamControl &control)
{
    usbdevfs_ctrltransfer transfer{};
    transfer.bRequestType = request == Request::SetCurrent ? 0x21 : 0xa1;
    transfer.bRequest = static_cast<quint8>(request);
    transfer.wValue = static_cast<quint16>(selector);
    transfer.wIndex = kStreamInterface;
    transfer.wLength = static_cast<quint16>(control.size());
    transfer.timeout = 1000;
    transfer.data = control.data();
    return ioctl(fd, USBDEVFS_CONTROL, &transfer) == static_cast<int>(control.size());
}

class StreamingInterface
{
public:
    explicit StreamingInterface(int fd) : m_fd(fd) {}

    bool claim()
    {
        usbdevfs_disconnect_claim request{};
        request.interface = kStreamInterface;
        request.flags = USBDEVFS_DISCONNECT_CLAIM_IF_DRIVER;
        std::strcpy(request.driver, "uvcvideo");
        m_claimed = ioctl(m_fd, USBDEVFS_DISCONNECT_CLAIM, &request) == 0;
        return m_claimed;
    }

    ~StreamingInterface()
    {
        if (!m_claimed)
            return;

        // Stop the USB stream before handing the interface back to uvcvideo.
        usbdevfs_setinterface alternateSetting{kStreamInterface, 0};
        ioctl(m_fd, USBDEVFS_SETINTERFACE, &alternateSetting);
        unsigned streamInterface = kStreamInterface;
        ioctl(m_fd, USBDEVFS_RELEASEINTERFACE, &streamInterface);
        usbdevfs_ioctl rebind{static_cast<int>(kStreamInterface), static_cast<int>(USBDEVFS_CONNECT), nullptr};
        if (ioctl(m_fd, USBDEVFS_IOCTL, &rebind) < 0 && errno != ENODEV && errno != EBUSY)
            qWarning() << "Could not rebind the USB streaming driver:" << usbError();
    }

private:
    int m_fd;
    bool m_claimed = false;
};

} // namespace

const std::array<MeetSe2Preview::Mode, 3> MeetSe2Preview::modes{{
    {{1920, 1080}, 100, 1},
    {{1280, 720}, 120, 2},
    {{1280, 720}, 150, 2}
}};

QString MeetSe2Preview::Mode::id() const
{
    return QStringLiteral("%1x%2@%3").arg(size.width()).arg(size.height()).arg(fps);
}

const MeetSe2Preview::Mode *MeetSe2Preview::findMode(const QString &id)
{
    const auto it = std::find_if(modes.begin(), modes.end(), [&](const Mode &mode) { return mode.id() == id; });
    return it == modes.end() ? nullptr : &*it;
}

MeetSe2Preview::MeetSe2Preview(QString videoDevicePath, QString usbAddress, Mode mode,
                               std::function<void(const QImage &)> frameHandler)
    : m_videoDevicePath(std::move(videoDevicePath))
    , m_usbAddress(std::move(usbAddress))
    , m_mode(mode)
    , m_frameHandler(std::move(frameHandler))
{
}

QImage MeetSe2Preview::takeFrame()
{
    const QMutexLocker lock(&m_frameMutex);
    return std::exchange(m_latestFrame, {});
}

void MeetSe2Preview::run()
{
    m_error = capture();
}

QString MeetSe2Preview::capture()
{
    // Check for an active V4L2 stream before taking its USB interface.
    QFile video(m_videoDevicePath);
    if (!video.open(QIODevice::ReadWrite | QIODevice::ExistingOnly))
        return tr("Could not open the camera: %1").arg(video.errorString());
    v4l2_requestbuffers buffers{};
    buffers.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buffers.memory = V4L2_MEMORY_MMAP;
    if (ioctl(video.handle(), VIDIOC_REQBUFS, &buffers) < 0)
        return tr("Could not reserve the camera for high-speed capture: %1").arg(usbError());
    video.close();

    if (V4l2Backend::meetSe2UsbAddress(m_videoDevicePath.toStdString()) != m_usbAddress.toStdString())
        return tr("The camera was disconnected.");

    QFile usb(QStringLiteral("/dev/bus/usb/") + m_usbAddress);
    constexpr auto openFlags = QIODevice::ReadWrite | QIODevice::ExistingOnly | QIODevice::Unbuffered;
    if (!usb.open(openFlags)) {
        // VirtualBox can expose the same usbfs node to a user with USB access.
        usb.setFileName(QStringLiteral("/dev/vboxusb/") + m_usbAddress);
        if (!usb.open(openFlags))
            return tr("High-speed capture needs USB write access. Install the camera’s udev rule.");
    }

    // usbfs exposes the cached device descriptor at offset zero.
    const QByteArray descriptor = usb.read(18);
    if (descriptor.size() != 18 || descriptor[1] != 0x01 ||
        qFromLittleEndian<quint16>(descriptor.constData() + 8) != 0x3564 ||
        qFromLittleEndian<quint16>(descriptor.constData() + 10) != 0xff09)
        return tr("The USB device is no longer the Meet SE 2.");

    const int fd = usb.handle();
    if (isInterruptionRequested())
        return {};
    StreamingInterface stream(fd);
    if (!stream.claim())
        return tr("Could not claim the USB streaming interface: %1").arg(usbError());

    // The standard format table omits 100 fps. GET_MIN on the streaming
    // probe returns the shortest interval for MJPEG format 1, frame 1.
    StreamControl candidate{};
    QElapsedTimer probeTimer;
    probeTimer.start();
    while (!streamControl(fd, Request::GetMinimum, StreamSelector::Probe, candidate) || !is100Fps(candidate)) {
        if (isInterruptionRequested())
            return {};
        if (probeTimer.hasExpired(2500))
            return tr("The camera did not report the 1080p 100 fps USB mode.");
        // A recent HDR or stream change can leave the probe temporarily unavailable.
        msleep(100);
    }
    candidate[0] |= 1u; // Host is requesting a fixed frame interval.
    candidate[3] = m_mode.frameIndex;
    const quint32 interval = 10000000u / m_mode.fps;
    qToLittleEndian(interval, candidate.data() + 4);
    StreamControl negotiated{};
    if (!streamControl(fd, Request::SetCurrent, StreamSelector::Probe, candidate) ||
        !streamControl(fd, Request::GetCurrent, StreamSelector::Probe, negotiated) || negotiated[2] != 1 ||
        negotiated[3] != m_mode.frameIndex || qFromLittleEndian<quint32>(negotiated.data() + 4) != interval)
        return tr("The camera could not negotiate %1.").arg(m_mode.id());
    if (isInterruptionRequested())
        return {};
    const auto payloadSize = qFromLittleEndian<quint32>(negotiated.data() + 22);
    if (payloadSize < 2 || payloadSize > 1024 * 1024 ||
        !streamControl(fd, Request::SetCurrent, StreamSelector::Commit, negotiated))
        return tr("The camera could not start the high-speed USB stream.");

    QByteArray payload(payloadSize, Qt::Uninitialized);
    QByteArray frame;
    frame.reserve(kMaxFrameBytes);
    unsigned frameId = 2; // Neither valid frame ID bit.
    bool discardFrame = false;
    usbdevfs_bulktransfer transfer{kStreamEndpoint, payloadSize, 250, payload.data()};
    QElapsedTimer frameTimer;
    frameTimer.start();

    while (!isInterruptionRequested()) {
        if (frameTimer.hasExpired(kFrameTimeoutMs))
            return tr("The camera stopped delivering high-speed video.");
        const int size = ioctl(fd, USBDEVFS_BULK, &transfer);
        if (size < 0) {
            if (errno == ETIMEDOUT || errno == EINTR) {
                discardFrame = true;
                continue;
            }
            return tr("USB capture failed: %1").arg(usbError());
        }
        if (size < 2)
            continue;

        const auto headerSize = static_cast<unsigned char>(payload[0]);
        const auto flags = static_cast<unsigned char>(payload[1]);
        if ((flags & 1u) != frameId) {
            frameId = flags & 1u;
            frame.clear();
            discardFrame = false;
        }
        if (headerSize < 2 || headerSize > size || (flags & 0x40u) ||
            frame.size() + size - headerSize > kMaxFrameBytes)
            discardFrame = true;
        if (!discardFrame)
            frame.append(payload.constData() + headerSize, size - headerSize);
        if ((flags & 2u) == 0)
            continue;

        if (!discardFrame && !frame.isEmpty()) {
            QImage image = decodeFrame(frame, m_mode.size);
            if (image.size() == m_mode.size) {
                frameTimer.restart();
                if (m_frameHandler) {
                    m_frameHandler(image);
                } else {
                    const QMutexLocker lock(&m_frameMutex);
                    m_latestFrame = std::move(image);
                }
            }
        }
        discardFrame = true;
    }
    return {};
}
