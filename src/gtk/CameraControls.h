#ifndef GTK_CAMERA_CONTROLS_H
#define GTK_CAMERA_CONTROLS_H

#include "CameraProfile.h"
#include <adwaita.h>

class CameraControls
{
public:
    explicit CameraControls(Settings &settings);
    GtkWidget *widget() const { return GTK_WIDGET(m_pages); }
    GtkWidget *presetMenu();
    void connectCamera(CameraProfile &camera, bool restore = true);
    void disconnectCamera();
    void poll();
    void setPreviewRate(unsigned fps);
    void setBusy(bool busy);
    bool releaseOnFocusLoss() const { return m_releaseOnFocusLoss; }

    std::function<void(const char *)> notify;
    std::function<void(int)> rotate;
    std::function<void(const CameraFeature &)> confirmRestart;
    std::function<void()> upload;

private:
    using Action = std::function<void()>;
    void build();
    void add(GtkWidget *row, const char *title);
    void render(CameraFeature &feature);
    void duration(CameraFeature &feature);
    void change(CameraFeature &feature, int value);
    void refresh(bool all = false);
    void preset(int slot, bool save);
    void renamePreset(int slot);
    void updatePresets();

    Settings &m_settings;
    Settings m_presets{"presets.yaml"};
    CameraProfile *m_camera = nullptr;
    std::string m_address;
    AdwViewStack *m_pages;
    AdwPreferencesGroup *m_group = nullptr;
    GtkWidget *m_menu = nullptr;
    std::vector<GtkWidget *> m_recall;
    std::vector<Action> m_readers, m_numericReaders;
    bool m_releaseOnFocusLoss = true;
    bool m_updating = false;
    std::string m_selectedPage;
};

#endif
