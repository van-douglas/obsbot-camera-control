#include "CameraPreview.h"
#include <gst/video/video.h>
#include <fcntl.h>
#include <algorithm>
#include <filesystem>
#include <cstring>
#include <charconv>
#include <climits>
#include <numeric>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <unistd.h>

std::string CameraPreview::Format::label() const
{
    g_autofree char *label = g_strdup_printf("%u×%u · %.*f fps%s", width, height, denominator == 1 ? 0 : 2,
                                            double(fps) / denominator, raw ? " · YUYV" : "");
    return label;
}

std::vector<CameraPreview::Format> CameraPreview::formats(const std::string &device)
{
    std::vector<Format> result;
    const int fd = open(device.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return result;
    for (auto pixelFormat : {V4L2_PIX_FMT_MJPEG, V4L2_PIX_FMT_YUYV}) {
        v4l2_frmsizeenum size{};
        size.pixel_format = pixelFormat;
        for (; ioctl(fd, VIDIOC_ENUM_FRAMESIZES, &size) == 0; ++size.index) {
            if (size.type != V4L2_FRMSIZE_TYPE_DISCRETE || !size.discrete.width || !size.discrete.height ||
                size.discrete.width > INT_MAX || size.discrete.height > INT_MAX)
                continue;
            v4l2_frmivalenum interval{};
            interval.pixel_format = size.pixel_format;
            interval.width = size.discrete.width;
            interval.height = size.discrete.height;
            for (; ioctl(fd, VIDIOC_ENUM_FRAMEINTERVALS, &interval) == 0; ++interval.index) {
                const auto rate = interval.discrete;
                if (interval.type != V4L2_FRMIVAL_TYPE_DISCRETE || !rate.numerator || !rate.denominator)
                    continue;
                const auto divisor = std::gcd(rate.denominator, rate.numerator);
                if (rate.denominator / divisor > INT_MAX || rate.numerator / divisor > INT_MAX)
                    continue;
                result.push_back({interval.width, interval.height, rate.denominator / divisor,
                                  rate.numerator / divisor, pixelFormat == V4L2_PIX_FMT_YUYV});
            }
        }
    }
    close(fd);
    return result;
}

void CameraPreview::setRotation(int degrees)
{
    if (!m_pipeline)
        return;
    g_autoptr(GstElement) flip = gst_bin_get_by_name(GST_BIN(m_pipeline), "rotation");
    const auto direction = degrees > 0 ? GST_VIDEO_ORIENTATION_90R :
                           degrees < 0 ? GST_VIDEO_ORIENTATION_90L : GST_VIDEO_ORIENTATION_IDENTITY;
    g_object_set(flip, "video-direction", direction, nullptr);
}

namespace {

GBytes *copySnapshotPixels(const GstVideoFrame &frame)
{
    const auto &info = frame.info;
    const auto &map = frame.map[0];
    const auto *plane = static_cast<const guint8 *>(frame.data[0]);
    const auto stride = info.stride[0];
    if (!info.finfo || GST_VIDEO_INFO_FORMAT(&info) != GST_VIDEO_FORMAT_BGRA ||
        !plane || !map.data || info.width <= 0 || info.height <= 0 || stride <= 0)
        return nullptr;

    const gsize pitch = static_cast<gsize>(stride);
    const gsize height = static_cast<gsize>(info.height);
    gsize rowBytes;
    if (!g_size_checked_mul(&rowBytes, static_cast<gsize>(info.width), 4) || rowBytes > pitch)
        return nullptr;

    // Plane offsets and padding belong to the map. The final row may have no padding.
    const auto offset = reinterpret_cast<uintptr_t>(plane) - reinterpret_cast<uintptr_t>(map.data);
    if (offset > map.size || rowBytes > map.size - offset ||
        height - 1 > (map.size - offset - rowBytes) / pitch)
        return nullptr;

    auto *pixels = static_cast<guint8 *>(g_try_malloc_n(height, rowBytes));
    if (!pixels)
        return nullptr;
    for (gsize row = 0; row < height; ++row)
        std::memcpy(pixels + row * rowBytes, plane + row * pitch, rowBytes);
    return g_bytes_new_take(pixels, height * rowBytes);
}

bool savePrivateSnapshot(GdkTexture *texture, const char *path)
{
    g_autofree char *folder = g_path_get_dirname(path);
    if (g_mkdir_with_parents(folder, 0700) != 0)
        return false;

    g_autoptr(GBytes) png = gdk_texture_save_to_png_bytes(texture);
    if (!png)
        return false;

    // Create exclusively, even in a snapshot folder from an older installation.
    g_autoptr(GFile) file = g_file_new_for_path(path);
    g_autoptr(GFileOutputStream) stream = g_file_create(file, G_FILE_CREATE_PRIVATE, nullptr, nullptr);
    if (!stream)
        return false;
    gsize size = 0;
    const auto *data = g_bytes_get_data(png, &size);
    const bool written = g_output_stream_write_all(G_OUTPUT_STREAM(stream), data, size, nullptr, nullptr, nullptr);
    if (g_output_stream_close(G_OUTPUT_STREAM(stream), nullptr, nullptr) && written)
        return true;
    g_file_delete(file, nullptr, nullptr);
    return false;
}

} // namespace

bool CameraPreview::snapshot(const char *path) const
{
    if (!m_pipeline)
        return false;
    g_autoptr(GstElement) sink = gst_bin_get_by_name(GST_BIN(m_pipeline), "preview");
    g_autoptr(GstSample) sample = nullptr;
    g_object_get(sink, "last-sample", &sample, nullptr);
    GstVideoInfo info{};
    GstVideoFrame frame;
    if (!sample || !gst_sample_get_caps(sample) || !gst_sample_get_buffer(sample) ||
        !gst_video_info_from_caps(&info, gst_sample_get_caps(sample)) ||
        !gst_video_frame_map(&frame, &info, gst_sample_get_buffer(sample), GST_MAP_READ))
        return false;
    const int width = frame.info.width;
    const int height = frame.info.height;
    g_autoptr(GBytes) pixels = copySnapshotPixels(frame);
    gst_video_frame_unmap(&frame);
    if (!pixels)
        return false;
    g_autoptr(GdkTexture) texture = gdk_memory_texture_new(width, height, GDK_MEMORY_B8G8R8A8,
                                                          pixels, static_cast<gsize>(width) * 4);
    return texture && savePrivateSnapshot(texture, path);
}

CameraPreview::~CameraPreview()
{
    stop();
}

namespace {

bool loopbackOutput(int fd)
{
    v4l2_capability cap{};
    return ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0 && (cap.device_caps & V4L2_CAP_VIDEO_OUTPUT) &&
           std::strcmp(reinterpret_cast<char *>(cap.driver), "v4l2 loopback") == 0;
}

bool configureOutput(int fd, CameraPreview::Format format)
{
    if (fd < 0 || !loopbackOutput(fd) || !format.height || !format.width ||
        format.width > UINT32_MAX / 2 / format.height)
        return false;
    v4l2_format output{};
    output.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    auto &pix = output.fmt.pix;
    pix.width = format.width;
    pix.height = format.height;
    pix.pixelformat = V4L2_PIX_FMT_YUYV;
    pix.field = V4L2_FIELD_NONE;
    pix.bytesperline = format.width * 2;
    pix.sizeimage = pix.bytesperline * format.height;
    if (ioctl(fd, VIDIOC_S_FMT, &output) < 0 || pix.width != format.width || pix.height != format.height ||
        pix.pixelformat != V4L2_PIX_FMT_YUYV || pix.bytesperline != format.width * 2)
        return false;
    v4l2_streamparm params{};
    params.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    params.parm.output.timeperframe = {format.denominator, format.fps};
    return ioctl(fd, VIDIOC_S_PARM, &params) == 0;
}

} // namespace

std::vector<int> CameraPreview::outputs()
{
    std::vector<int> result;
    std::error_code error;
    std::filesystem::directory_iterator devices("/sys/devices/virtual/video4linux", error);
    for (; !error && devices != std::filesystem::directory_iterator{}; devices.increment(error)) {
        const auto node = devices->path().filename().string();
        if (node.compare(0, 5, "video") != 0)
            continue;
        int index;
        const auto *end = node.data() + node.size();
        const auto resultCode = std::from_chars(node.data() + 5, end, index);
        if (resultCode.ec != std::errc{} || resultCode.ptr != end || index < 0)
            continue;
        const int fd = open(("/dev/" + node).c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            continue;
        if (loopbackOutput(fd))
            result.push_back(index);
        close(fd);
    }
    std::sort(result.begin(), result.end());
    return result;
}

void CameraPreview::start(const std::string &device, GtkPicture *picture, Format format, int output)
{
    stop();
    g_autoptr(GError) error = nullptr;
    g_autofree char *branch = nullptr;
    if (output >= 0) {
        const auto path = "/dev/video" + std::to_string(output);
        m_outputFd = open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (!configureOutput(m_outputFd, format)) {
            onError("The selected virtual webcam is unavailable.");
            return;
        }
        branch = g_strdup_printf(
            "tee name=frames frames. ! queue leaky=downstream max-size-buffers=2 ! "
            "videoconvertscale add-borders=true ! video/x-raw,format=YUY2,width=%u,height=%u,pixel-aspect-ratio=1/1 ! "
            "fdsink fd=%d sync=false frames. ! queue leaky=downstream max-size-buffers=2 ! ",
            format.width, format.height, m_outputFd);
    }
    // Use packed pixels to avoid a GTK Vulkan crash with multi-plane YUV on NVIDIA.
    g_autofree char *description = g_strdup_printf(
        "v4l2src name=camera ! %s,width=%u,height=%u,framerate=%u/%u ! "
        "%svideoflip name=rotation ! %svideoconvert ! video/x-raw,format=BGRA ! "
        "gtk4paintablesink name=preview sync=false",
        format.raw ? "video/x-raw,format=YUY2" : "image/jpeg", format.width, format.height,
        format.fps, format.denominator, format.raw ? "" : "jpegdec ! ", branch ? branch : "");
    m_pipeline = gst_parse_launch(description, &error);
    if (error || !m_pipeline) {
        onError(error ? error->message : "Could not create the video pipeline.");
        return;
    }

    g_autoptr(GstElement) source = gst_bin_get_by_name(GST_BIN(m_pipeline), "camera");
    g_object_set(source, "device", device.c_str(), nullptr);

    g_autoptr(GstElement) sink = gst_bin_get_by_name(GST_BIN(m_pipeline), "preview");
    g_autoptr(GdkPaintable) paintable = nullptr;
    g_object_get(sink, "paintable", &paintable, nullptr);
    gtk_picture_set_paintable(picture, paintable);

    g_autoptr(GstBus) bus = gst_element_get_bus(m_pipeline);
    m_watch = gst_bus_add_watch(bus, handleMessage, this);
    if (gst_element_set_state(m_pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
        onError("Check whether another application is using the camera.");
}

void CameraPreview::stop()
{
    if (m_watch) {
        g_source_remove(m_watch);
        m_watch = 0;
    }
    if (m_pipeline) {
        gst_element_set_state(m_pipeline, GST_STATE_NULL);
        gst_clear_object(&m_pipeline);
    }
    if (m_outputFd >= 0) {
        close(m_outputFd);
        m_outputFd = -1;
    }
}

gboolean CameraPreview::handleMessage(GstBus *, GstMessage *message, gpointer data)
{
    auto *preview = static_cast<CameraPreview *>(data);
    if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
        g_autoptr(GError) error = nullptr;
        gst_message_parse_error(message, &error, nullptr);
        preview->onError(error->message);
        return G_SOURCE_REMOVE;
    }
    if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS) {
        preview->onError("The camera stopped sending video.");
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}
