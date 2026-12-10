#include "MeetSe2Preview.h"
#include "V4l2Backend.h"

#include <QDir>
#include <obs-module.h>
#include <util/platform.h>
#include <memory>
#include <mutex>

OBS_DECLARE_MODULE()

namespace {

struct CameraPort {
    std::string port;
    std::string device;
};

std::vector<CameraPort> cameraPorts()
{
    std::vector<CameraPort> cameras;
    const QDir dev(QStringLiteral("/dev"));
    for (const auto &name : dev.entryList({QStringLiteral("video*")}, QDir::System)) {
        const auto device = dev.absoluteFilePath(name).toStdString();
        const auto port = V4l2Backend::meetSe2UsbPort(device);
        if (!port.empty() && V4l2Backend::findObsbotDevice(port) == device)
            cameras.push_back({port, device});
    }
    return cameras;
}

class CameraSource
{
public:
    CameraSource(obs_source_t *source, obs_data_t *settings) : m_source(source)
    {
        update(settings);
    }

    void update(obs_data_t *settings)
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        const std::string port = obs_data_get_string(settings, "port");
        const auto *mode = MeetSe2Preview::findMode(QString::fromUtf8(obs_data_get_string(settings, "mode")));
        if (!mode)
            mode = &MeetSe2Preview::modes.front();
        if (port == m_port && mode == m_mode)
            return;
        stop();
        m_port = port;
        m_mode = mode;
        if (m_visible)
            start();
    }

    void setVisible(bool visible)
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        m_visible = visible;
        if (visible)
            start();
        else
            stop();
    }

private:
    void start()
    {
        if (m_capture)
            return;
        std::string device;
        if (m_port.empty()) {
            const auto cameras = cameraPorts();
            if (!cameras.empty())
                device = cameras.front().device;
        } else {
            device = V4l2Backend::findObsbotDevice(m_port);
        }
        if (device.empty()) {
            blog(LOG_WARNING, "[Meet SE 2] Camera unavailable");
            return;
        }

        m_capture = std::make_unique<MeetSe2Preview>(QString::fromStdString(device),
            QString::fromStdString(V4l2Backend::meetSe2UsbAddress(device)), *m_mode,
            [this](const QImage &image) {
                auto rgba = image.convertToFormat(QImage::Format_RGBA8888);
                if (rgba.isNull())
                    return;
                obs_source_frame frame{};
                frame.format = VIDEO_FORMAT_RGBA;
                frame.full_range = true;
                frame.width = rgba.width();
                frame.height = rgba.height();
                frame.linesize[0] = rgba.bytesPerLine();
                frame.data[0] = rgba.bits();
                frame.timestamp = os_gettime_ns();
                obs_source_output_video(m_source, &frame);
            });
        QObject::connect(m_capture.get(), &QThread::finished, m_capture.get(), [this] {
            if (!m_capture->errorString().isEmpty())
                blog(LOG_WARNING, "[Meet SE 2] %s", qPrintable(m_capture->errorString()));
        }, Qt::DirectConnection);
        m_capture->start();
    }

    void stop()
    {
        if (m_capture) {
            m_capture->requestInterruption();
            m_capture->wait();
            m_capture.reset();
            obs_source_output_video(m_source, nullptr);
        }
    }

    obs_source_t *m_source;
    std::mutex m_mutex;
    std::string m_port;
    const MeetSe2Preview::Mode *m_mode = nullptr;
    bool m_visible = false;
    std::unique_ptr<MeetSe2Preview> m_capture;
};

obs_properties_t *properties(void *)
{
    auto *props = obs_properties_create();
    auto *port = obs_properties_add_list(props, "port", "Camera", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
    obs_property_list_add_string(port, "First detected Meet SE 2", "");
    for (const auto &camera : cameraPorts())
        obs_property_list_add_string(port, camera.device.c_str(), camera.port.c_str());
    auto *mode = obs_properties_add_list(props, "mode", "Capture mode", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
    for (const auto &item : MeetSe2Preview::modes) {
        const auto label = item.id().toStdString();
        obs_property_list_add_string(mode, label.c_str(), label.c_str());
    }
    return props;
}

} // namespace

bool obs_module_load()
{
    obs_source_info info{};
    info.id = "obsbot_meet_se2";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_ASYNC_VIDEO;
    info.get_name = [](void *) { return "OBSBOT Meet SE 2 (USB)"; };
    info.create = [](obs_data_t *settings, obs_source_t *source) -> void * { return new CameraSource(source, settings); };
    info.destroy = [](void *data) {
        auto *camera = static_cast<CameraSource *>(data);
        camera->setVisible(false);
        delete camera;
    };
    info.show = [](void *data) { static_cast<CameraSource *>(data)->setVisible(true); };
    info.hide = [](void *data) { static_cast<CameraSource *>(data)->setVisible(false); };
    info.update = [](void *data, obs_data_t *settings) { static_cast<CameraSource *>(data)->update(settings); };
    info.get_properties = properties;
    info.get_defaults = [](obs_data_t *s) { obs_data_set_default_string(s, "mode", "1920x1080@100"); };
    obs_register_source(&info);
    return true;
}
