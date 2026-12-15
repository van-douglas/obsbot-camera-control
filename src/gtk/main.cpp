#include "CameraPreview.h"
#include "V4l2Backend.h"
#include <adwaita.h>

namespace {

class CameraWindow
{
public:
    explicit CameraWindow(GtkWindow *window);
    ~CameraWindow();

private:
    void checkCamera();
    void updatePreview();
    void showStatus(const char *title, const char *description);
    void refreshFocus();
    void changeFocus();

    V4l2Backend m_camera;
    CameraPreview m_preview;
    std::string m_address;
    bool m_previewWanted = true;
    guint m_timer = 0;
    gulong m_focusHandler = 0;

    AdwWindowTitle *m_title;
    GtkStack *m_stack;
    GtkPicture *m_picture;
    AdwStatusPage *m_status;
    GtkButton *m_button;
    AdwSwitchRow *m_focus;
};

CameraWindow::CameraWindow(GtkWindow *window)
{
    gtk_window_set_title(window, "OBSBOT Camera Control");
    gtk_window_set_default_size(window, 860, 640);
    auto *toolbar = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
    adw_application_window_set_content(ADW_APPLICATION_WINDOW(window), GTK_WIDGET(toolbar));

    auto *header = ADW_HEADER_BAR(adw_header_bar_new());
    m_title = ADW_WINDOW_TITLE(adw_window_title_new("OBSBOT Camera Control", ""));
    adw_header_bar_set_title_widget(header, GTK_WIDGET(m_title));
    adw_toolbar_view_add_top_bar(toolbar, GTK_WIDGET(header));

    m_stack = GTK_STACK(gtk_stack_new());
    m_status = ADW_STATUS_PAGE(adw_status_page_new());
    adw_status_page_set_icon_name(m_status, "camera-video-symbolic");
    gtk_stack_add_child(m_stack, GTK_WIDGET(m_status));
    m_picture = GTK_PICTURE(gtk_picture_new());
    gtk_stack_add_child(m_stack, GTK_WIDGET(m_picture));
    adw_toolbar_view_set_content(toolbar, GTK_WIDGET(m_stack));

    auto *clamp = ADW_CLAMP(adw_clamp_new());
    auto *group = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    gtk_widget_set_margin_top(GTK_WIDGET(group), 16);
    gtk_widget_set_margin_bottom(GTK_WIDGET(group), 16);
    gtk_widget_set_margin_start(GTK_WIDGET(group), 16);
    gtk_widget_set_margin_end(GTK_WIDGET(group), 16);
    adw_clamp_set_child(clamp, GTK_WIDGET(group));
    adw_toolbar_view_add_bottom_bar(toolbar, GTK_WIDGET(clamp));

    auto *row = ADW_ACTION_ROW(adw_action_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), "Camera Preview");
    adw_action_row_set_subtitle(row, "1920 × 1080 · 30 fps");
    m_button = GTK_BUTTON(gtk_button_new_with_label("Start Preview"));
    gtk_widget_set_valign(GTK_WIDGET(m_button), GTK_ALIGN_CENTER);
    adw_action_row_add_suffix(row, GTK_WIDGET(m_button));
    adw_preferences_group_add(group, GTK_WIDGET(row));
    g_signal_connect(m_button, "clicked", G_CALLBACK(+[](GtkButton *, CameraWindow *self) {
        self->m_previewWanted = !self->m_preview.running();
        self->updatePreview();
    }), this);

    m_focus = ADW_SWITCH_ROW(adw_switch_row_new());
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(m_focus), "Autofocus");
    adw_preferences_group_add(group, GTK_WIDGET(m_focus));
    m_focusHandler = g_signal_connect(m_focus, "notify::active",
        G_CALLBACK(+[](GObject *, GParamSpec *, CameraWindow *self) {
            self->changeFocus();
        }), this);

    m_preview.onError = [this](const char *message) {
        // A stream error can precede USB removal. Keep the user's choice for reconnect.
        showStatus("Preview Unavailable", message);
    };
    gtk_widget_set_sensitive(GTK_WIDGET(m_button), false);
    gtk_widget_set_sensitive(GTK_WIDGET(m_focus), false);
    showStatus("Waiting for Camera", "Connect an OBSBOT Meet SE 2 to get started.");
    checkCamera();
    m_timer = g_timeout_add_seconds(1, [](gpointer data) -> gboolean {
        static_cast<CameraWindow *>(data)->checkCamera();
        return G_SOURCE_CONTINUE;
    }, this);
}

CameraWindow::~CameraWindow()
{
    g_source_remove(m_timer);
}

void CameraWindow::checkCamera()
{
    if (m_camera.isOpen()) {
        if (V4l2Backend::meetSe2UsbAddress(m_camera.devicePath()) == m_address)
            return;

        m_camera.close();
        m_address.clear();
        gtk_widget_set_sensitive(GTK_WIDGET(m_button), false);
        refreshFocus();
        adw_window_title_set_subtitle(m_title, "");
        showStatus("Waiting for Camera", "Reconnect your OBSBOT Meet SE 2.");
    }

    const auto path = V4l2Backend::findMeetSe2Device();
    if (path.empty())
        return;
    const auto address = V4l2Backend::meetSe2UsbAddress(path);
    if (address.empty() || !m_camera.open(path))
        return;

    m_address = address;
    adw_window_title_set_subtitle(m_title, "Meet SE 2");
    gtk_widget_set_sensitive(GTK_WIDGET(m_button), true);
    refreshFocus();
    updatePreview();
}

void CameraWindow::showStatus(const char *title, const char *description)
{
    m_preview.stop();
    gtk_picture_set_paintable(m_picture, nullptr);
    adw_status_page_set_title(m_status, title);
    adw_status_page_set_description(m_status, description);
    gtk_stack_set_visible_child(m_stack, GTK_WIDGET(m_status));
    gtk_button_set_label(m_button, "Start Preview");
}

void CameraWindow::updatePreview()
{
    if (!m_previewWanted) {
        showStatus("Preview Off", "Camera controls are still available.");
        return;
    }
    gtk_button_set_label(m_button, "Stop Preview");
    gtk_stack_set_visible_child(m_stack, GTK_WIDGET(m_picture));
    m_preview.start(m_camera.devicePath(), m_picture);
}

void CameraWindow::refreshFocus()
{
    const auto value = m_camera.getControlValue(V4L2_CID_FOCUS_AUTO);
    const bool writable = value && m_camera.queryRange(V4L2_CID_FOCUS_AUTO).writable;
    g_signal_handler_block(m_focus, m_focusHandler);
    adw_switch_row_set_active(m_focus, value.value_or(0) != 0);
    g_signal_handler_unblock(m_focus, m_focusHandler);
    gtk_widget_set_sensitive(GTK_WIDGET(m_focus), writable);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(m_focus), value ? "" : "Unavailable");
}

void CameraWindow::changeFocus()
{
    const bool requested = adw_switch_row_get_active(m_focus);
    const bool written = m_camera.isOpen() &&
                         V4l2Backend::meetSe2UsbAddress(m_camera.devicePath()) == m_address &&
                         m_camera.setAutoFocus(requested);
    refreshFocus();
    if (!written || adw_switch_row_get_active(m_focus) != requested)
        adw_action_row_set_subtitle(ADW_ACTION_ROW(m_focus), "Could not change autofocus");
}

void activate(GtkApplication *app, gpointer)
{
    auto *window = gtk_application_get_active_window(app);
    if (!window) {
        window = GTK_WINDOW(adw_application_window_new(app));
        g_object_set_data_full(G_OBJECT(window), "camera-window", new CameraWindow(window),
            [](gpointer data) { delete static_cast<CameraWindow *>(data); });
    }
    gtk_window_present(window);
}

} // namespace

int main(int argc, char **argv)
{
    gst_init(&argc, &argv);
    g_autoptr(AdwApplication) app = adw_application_new("io.github.van_douglas.Obsbot",
                                                         G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(activate), nullptr);
    return g_application_run(G_APPLICATION(app), argc, argv);
}
