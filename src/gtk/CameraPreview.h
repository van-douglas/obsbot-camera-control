#ifndef GTK_CAMERA_PREVIEW_H
#define GTK_CAMERA_PREVIEW_H

#include <gst/gst.h>
#include <gtk/gtk.h>
#include <functional>
#include <string>

class CameraPreview
{
public:
    CameraPreview() = default;
    ~CameraPreview();
    CameraPreview(const CameraPreview &) = delete;
    CameraPreview &operator=(const CameraPreview &) = delete;

    void start(const std::string &device, GtkPicture *picture);
    void stop();
    bool running() const { return m_pipeline != nullptr; }
    std::function<void(const char *)> onError;

private:
    static gboolean handleMessage(GstBus *, GstMessage *message, gpointer data);

    GstElement *m_pipeline = nullptr;
    guint m_watch = 0;
};

#endif // GTK_CAMERA_PREVIEW_H
