#ifndef GTK_CAMERA_WINDOW_H
#define GTK_CAMERA_WINDOW_H

#include "CameraControls.h"
#include "CameraPreview.h"

class CameraWindow
{
public:
    explicit CameraWindow(GtkWindow *window);
    ~CameraWindow();

private:
    void checkCamera();
    void updateDevices();
    void disconnectCamera();
    void updateFormats();
    void updatePreview();
    void focusChanged();
    void setPreviewHidden(bool hidden);
    enum class Status { Unavailable, Waiting, Restarting, Timeout, Off, Released };
    void showStatus(Status status, const char *description);
    void showToast(const char *message);
    void confirmRestart(const CameraFeature &feature);
    void savePreview();
    void loadPreview();
    void updateOutputs();
    void upload();
    void snapshot();
    GtkWidget *previewPane(AdwOverlaySplitView *split);
    GtkWidget *settingsPane(AdwOverlaySplitView *split);

    V4l2Backend m_camera;
    Settings m_settings{"settings.yaml"};
    std::unique_ptr<CameraProfile> m_profile;
    CameraControls m_controls{m_settings};
    std::vector<int> m_outputs;
    int m_output = -1;
    bool m_uploading = false;
    GtkDropDown *m_outputMenu;
    CameraPreview m_preview;
    std::vector<CameraPreview::Format> m_formats;
    std::string m_address;
    CameraDiscovery m_discovery;
    std::vector<CameraDevice> m_devices;
    GtkDropDown *m_deviceMenu;
    std::string m_selectedPort, m_selectedModel;
    std::string m_restartPort;
    std::string m_oldAddress;
    gint64 m_restartDeadline = 0;
    gint64 m_retryUntil = 0;
    bool m_previewWanted = true;
    bool m_previewReleased = false;
    bool m_waitingForFocus = true;
    bool m_updating = false;
    int m_rotation = 0;
    int m_appliedRotation = 0;
    guint m_timer = 0;

    GtkWindow *m_window;
    AdwOverlaySplitView *m_split;
    GtkWidget *m_sidebarToggle;
    GtkButton *m_previewToggle;
    bool m_previewHidden = false;
    int m_expandedWidth = 1200;
    AdwToastOverlay *m_toasts;
    AdwWindowTitle *m_title;
    GtkStack *m_stack;
    GtkPicture *m_picture;
    AdwStatusPage *m_status;
    GtkButton *m_button;
    GtkDropDown *m_formatMenu;
    GtkToggleButton *m_lock;
    GtkWidget *m_snapshot;
    GtkWidget *m_bar;
};

#endif
