#include "CameraPreview.h"

CameraPreview::~CameraPreview()
{
    stop();
}

void CameraPreview::start(const std::string &device, GtkPicture *picture)
{
    stop();
    g_autoptr(GError) error = nullptr;
    // Use packed pixels to avoid a GTK Vulkan crash with multi-plane YUV on NVIDIA.
    m_pipeline = gst_parse_launch(
        "v4l2src name=camera ! image/jpeg,width=1920,height=1080,framerate=30/1 ! "
        "jpegdec ! videoconvert ! video/x-raw,format=BGRA ! "
        "gtk4paintablesink name=preview sync=false", &error);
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
