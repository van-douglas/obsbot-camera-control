#ifndef GTK_CAMERA_PREVIEW_H
#define GTK_CAMERA_PREVIEW_H

#include <gst/gst.h>
#include <gtk/gtk.h>
#include <functional>
#include <string>
#include <vector>

class CameraPreview
{
public:
    CameraPreview() = default;
    ~CameraPreview();
    CameraPreview(const CameraPreview &) = delete;
    CameraPreview &operator=(const CameraPreview &) = delete;

    struct Format {
        unsigned width = 0, height = 0, fps = 0;
        unsigned denominator = 1;
        bool raw = false;
        unsigned rate() const { return (fps + denominator - 1) / denominator; }
        std::string label() const;
    };
    static std::vector<Format> formats(const std::string &device);
    static std::vector<int> outputs();
    void start(const std::string &device, GtkPicture *picture, Format format, int output = -1);
    void setRotation(int degrees);
    bool snapshot(const char *path) const;
    void stop();
    bool running() const { return m_pipeline != nullptr; }
    std::function<void(const char *)> onError;

private:
    static gboolean handleMessage(GstBus *, GstMessage *message, gpointer data);

    GstElement *m_pipeline = nullptr;
    int m_outputFd = -1;
    guint m_watch = 0;
};

#endif // GTK_CAMERA_PREVIEW_H
