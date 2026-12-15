#include "CameraWindow.h"
#include "SleepBackground.h"
#include <algorithm>

CameraWindow::CameraWindow(GtkWindow *window) : m_window(window)
{
    gtk_window_set_title(window, "OBSBOT Camera Control");
    gtk_window_set_default_size(window, 1200, 720);
    gtk_widget_set_size_request(GTK_WIDGET(window), 380, 420);

    auto *split = ADW_OVERLAY_SPLIT_VIEW(adw_overlay_split_view_new());
    adw_overlay_split_view_set_sidebar_position(split, GTK_PACK_END);
    adw_overlay_split_view_set_min_sidebar_width(split, 370);
    adw_overlay_split_view_set_max_sidebar_width(split, 460);
    adw_overlay_split_view_set_sidebar_width_fraction(split, 0.36);
    adw_overlay_split_view_set_content(split, previewPane(split));
    adw_overlay_split_view_set_sidebar(split, settingsPane(split));
    m_toasts = ADW_TOAST_OVERLAY(adw_toast_overlay_new());
    adw_toast_overlay_set_child(m_toasts, GTK_WIDGET(split));
    adw_application_window_set_content(ADW_APPLICATION_WINDOW(window), GTK_WIDGET(m_toasts));

    auto *compact = adw_breakpoint_new(adw_breakpoint_condition_parse("max-width: 850sp"));
    adw_breakpoint_add_setters(compact, G_OBJECT(split), "collapsed", true, nullptr);
    adw_application_window_add_breakpoint(ADW_APPLICATION_WINDOW(window), compact);

    m_controls.notify = [this](const char *message) { showToast(message); };
    m_controls.rotate = [this](int degrees) {
        m_rotation = degrees;
        if (!gtk_toggle_button_get_active(m_lock)) {
            m_appliedRotation = degrees;
            m_preview.setRotation(degrees);
        }
    };
    m_controls.confirmRestart = [this](const CameraFeature &feature) { confirmRestart(feature); };
    m_controls.upload = [this] { upload(); };
    g_signal_connect(window, "close-request", G_CALLBACK(+[](GtkWindow *, CameraWindow *self) -> gboolean {
        if (self->m_uploading)
            self->showToast("Wait for the sleep background upload to finish");
        return self->m_uploading;
    }), this);
    if (!m_settings.valid())
        showToast("Invalid settings.yaml. Changes will not be saved.");
    m_preview.onError = [this](const char *message) { showStatus("Preview Unavailable", message); };
    gtk_widget_set_sensitive(m_bar, false);
    showStatus("Waiting for Camera", "Connect a supported webcam to get started.");
    checkCamera();
    m_timer = g_timeout_add(500, [](gpointer data) -> gboolean {
        static_cast<CameraWindow *>(data)->checkCamera();
        return G_SOURCE_CONTINUE;
    }, this);
}

CameraWindow::~CameraWindow()
{
    g_source_remove(m_timer);
}

GtkWidget *CameraWindow::settingsPane(AdwOverlaySplitView *split)
{
    auto *toolbar = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
    auto *header = ADW_HEADER_BAR(adw_header_bar_new());
    adw_header_bar_set_title_widget(header, adw_window_title_new("Camera Controls", ""));
    auto *close = gtk_button_new_from_icon_name("go-next-symbolic");
    gtk_widget_set_tooltip_text(close, "Hide controls");
    g_object_bind_property(split, "collapsed", close, "visible", G_BINDING_SYNC_CREATE);
    g_signal_connect(close, "clicked", G_CALLBACK(+[](GtkButton *, AdwOverlaySplitView *view) {
        adw_overlay_split_view_set_show_sidebar(view, false);
    }), split);
    adw_header_bar_pack_start(header, close);
    adw_toolbar_view_add_top_bar(toolbar, GTK_WIDGET(header));
    auto *switcher = ADW_VIEW_SWITCHER(adw_view_switcher_new());
    adw_view_switcher_set_stack(switcher, ADW_VIEW_STACK(m_controls.widget()));
    adw_view_switcher_set_policy(switcher, ADW_VIEW_SWITCHER_POLICY_NARROW);
    gtk_widget_set_margin_start(GTK_WIDGET(switcher), 12);
    gtk_widget_set_margin_end(GTK_WIDGET(switcher), 12);
    gtk_widget_set_margin_bottom(GTK_WIDGET(switcher), 8);
    adw_toolbar_view_add_top_bar(toolbar, GTK_WIDGET(switcher));
    adw_toolbar_view_set_content(toolbar, m_controls.widget());
    return GTK_WIDGET(toolbar);
}

GtkWidget *CameraWindow::previewPane(AdwOverlaySplitView *split)
{
    auto *toolbar = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
    auto *header = ADW_HEADER_BAR(adw_header_bar_new());
    m_title = ADW_WINDOW_TITLE(adw_window_title_new("OBSBOT Camera Control", ""));
    adw_header_bar_set_title_widget(header, GTK_WIDGET(m_title));
    adw_header_bar_pack_start(header, m_controls.presetMenu());
    auto *toggle = gtk_toggle_button_new();
    gtk_button_set_icon_name(GTK_BUTTON(toggle), "sidebar-show-right-symbolic");
    gtk_widget_set_tooltip_text(toggle, "Show camera controls");
    g_object_bind_property(split, "show-sidebar", toggle, "active",
                           GBindingFlags(G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE));
    adw_header_bar_pack_end(header, toggle);
    adw_toolbar_view_add_top_bar(toolbar, GTK_WIDGET(header));

    m_stack = GTK_STACK(gtk_stack_new());
    m_status = ADW_STATUS_PAGE(adw_status_page_new());
    adw_status_page_set_icon_name(m_status, "camera-video-symbolic");
    gtk_stack_add_child(m_stack, GTK_WIDGET(m_status));
    m_picture = GTK_PICTURE(gtk_picture_new());
    gtk_stack_add_child(m_stack, GTK_WIDGET(m_picture));
    adw_toolbar_view_set_content(toolbar, GTK_WIDGET(m_stack));

    m_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_add_css_class(m_bar, "toolbar");
    m_formatMenu = GTK_DROP_DOWN(gtk_drop_down_new(nullptr, nullptr));
    gtk_widget_set_tooltip_text(GTK_WIDGET(m_formatMenu), "Preview resolution and frame rate");
    gtk_box_append(GTK_BOX(m_bar), GTK_WIDGET(m_formatMenu));
    g_signal_connect(m_formatMenu, "notify::selected", G_CALLBACK(+[](GObject *, GParamSpec *, CameraWindow *self) {
        const auto index = gtk_drop_down_get_selected(self->m_formatMenu);
        if (!self->m_updating && index < self->m_formats.size()) {
            self->m_format = self->m_formats[index].label();
            self->savePreview();
            self->updatePreview();
        }
    }), this);

    m_lock = GTK_TOGGLE_BUTTON(gtk_toggle_button_new());
    gtk_button_set_icon_name(GTK_BUTTON(m_lock), "rotation-locked-symbolic");
    gtk_widget_set_tooltip_text(GTK_WIDGET(m_lock), "Lock preview rotation");
    gtk_box_append(GTK_BOX(m_bar), GTK_WIDGET(m_lock));
    g_signal_connect(m_lock, "toggled", G_CALLBACK(+[](GtkToggleButton *, CameraWindow *self) {
        self->m_controls.rotate(self->m_rotation);
        if (!self->m_updating)
            self->savePreview();
    }), this);

    auto *space = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(space, true);
    gtk_box_append(GTK_BOX(m_bar), space);
    m_snapshot = gtk_button_new_from_icon_name("camera-photo-symbolic");
    gtk_widget_set_tooltip_text(m_snapshot, "Save snapshot to Pictures");
    gtk_box_append(GTK_BOX(m_bar), m_snapshot);
    g_signal_connect(m_snapshot, "clicked", G_CALLBACK(+[](GtkButton *, CameraWindow *self) {
        self->snapshot();
    }), this);
    m_button = GTK_BUTTON(gtk_button_new());
    gtk_box_append(GTK_BOX(m_bar), GTK_WIDGET(m_button));
    g_signal_connect(m_button, "clicked", G_CALLBACK(+[](GtkButton *, CameraWindow *self) {
        self->m_previewWanted = !self->m_preview.running();
        self->m_retryUntil = 0;
        self->savePreview();
        self->updatePreview();
    }), this);
    m_outputMenu = GTK_DROP_DOWN(gtk_drop_down_new(nullptr, nullptr));
    gtk_widget_set_tooltip_text(GTK_WIDGET(m_outputMenu), "Send preview to a virtual webcam");
    g_signal_connect(m_outputMenu, "notify::selected", G_CALLBACK(+[](GObject *, GParamSpec *, CameraWindow *self) {
        const auto index = gtk_drop_down_get_selected(self->m_outputMenu);
        if (self->m_updating || index > self->m_outputs.size())
            return;
        self->m_output = index ? self->m_outputs[index - 1] : -1;
        if (index)
            self->m_previewWanted = true;
        self->savePreview();
        self->updatePreview();
    }), this);
    gtk_widget_set_halign(GTK_WIDGET(m_outputMenu), GTK_ALIGN_CENTER);
    gtk_widget_set_margin_bottom(GTK_WIDGET(m_outputMenu), 8);
    auto *bottom = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    gtk_box_append(bottom, m_bar);
    gtk_box_append(bottom, GTK_WIDGET(m_outputMenu));
    gtk_widget_set_visible(GTK_WIDGET(m_outputMenu), false);
    adw_toolbar_view_add_bottom_bar(toolbar, GTK_WIDGET(bottom));
    return GTK_WIDGET(toolbar);
}

void CameraWindow::showToast(const char *message)
{
    adw_toast_overlay_add_toast(m_toasts, adw_toast_new(message));
}

void CameraWindow::snapshot()
{
    const char *pictures = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
    g_autofree char *folder = pictures ? g_build_filename(pictures, "OBSBOT", nullptr) :
                                        g_build_filename(g_get_home_dir(), "Pictures", "OBSBOT", nullptr);
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    g_autofree char *name = g_date_time_format(now, "OBSBOT-%Y%m%d-%H%M%S-%f.png");
    g_autofree char *path = g_build_filename(folder, name, nullptr);
    if (g_mkdir_with_parents(folder, 0755) == 0 && m_preview.snapshot(path))
        showToast("Snapshot saved to Pictures/OBSBOT");
    else
        showToast("Could not save the snapshot");
}

void CameraWindow::savePreview()
{
    if (!m_profile || m_updating)
        return;
    Values values{{"preview", m_previewWanted}, {"rotation_locked", gtk_toggle_button_get_active(m_lock)},
                  {"rotation", m_appliedRotation}};
    const auto index = gtk_drop_down_get_selected(m_formatMenu);
    if (index < m_formats.size()) {
        values["height"] = m_formats[index].height;
        values["fps"] = m_formats[index].fps;
    }
    if (!m_settings.update(m_profile->id(), values))
        showToast("Could not save settings.yaml");
}

void CameraWindow::loadPreview()
{
    const auto &settings = m_settings.get(m_profile->id());
    const auto get = [&settings](const char *key, int fallback) {
        auto it = settings.find(key);
        return it != settings.end() ? it->second : fallback;
    };
    m_updating = true;
    m_previewWanted = get("preview", 1) == 1;
    m_format = std::to_string(get("height", 1080)) + "p · " + std::to_string(get("fps", 30)) + " fps";
    const int degrees = get("rotation", 0);
    m_appliedRotation = degrees == 90 || degrees == -90 ? degrees : 0;
    gtk_widget_set_visible(GTK_WIDGET(m_lock), m_profile->supportsRotation());
    gtk_toggle_button_set_active(m_lock, m_profile->supportsRotation() && get("rotation_locked", 0) == 1);
    m_updating = false;
}

void CameraWindow::updateOutputs()
{
    m_updating = true;
    m_output = -1;
    m_outputs = CameraPreview::outputs();
    g_autoptr(GtkStringList) model = gtk_string_list_new(nullptr);
    gtk_string_list_append(model, "Virtual Webcam Off");
    for (int number : m_outputs)
        gtk_string_list_append(model, ("Share via /dev/video" + std::to_string(number)).c_str());
    gtk_drop_down_set_model(m_outputMenu, G_LIST_MODEL(model));
    gtk_drop_down_set_selected(m_outputMenu, 0);
    gtk_widget_set_visible(GTK_WIDGET(m_outputMenu), !m_outputs.empty());
    m_updating = false;
}

void CameraWindow::upload()
{
    if (!m_profile || m_uploading || m_address != m_profile->address())
        return;
    auto send = m_profile->uploader();
    if (!send)
        return;
    m_uploading = true;
    m_controls.setBusy(true);
    gtk_widget_set_sensitive(m_bar, false);
    gtk_widget_set_sensitive(GTK_WIDGET(m_outputMenu), false);
    uploadBackground(m_window, std::move(send), [this](bool success) {
        m_uploading = false;
        m_controls.setBusy(false);
        gtk_widget_set_sensitive(m_bar, true);
        gtk_widget_set_sensitive(GTK_WIDGET(m_outputMenu), true);
        if (success && m_address == m_profile->address()) {
            const bool saved = m_settings.update(m_profile->id(), m_profile->uploadSettings());
            m_controls.disconnectCamera();
            m_controls.connectCamera(*m_profile, false);
            showToast(saved ? "Custom sleep background uploaded" : "Image uploaded, but settings could not be saved");
        }
    });
}

void CameraWindow::confirmRestart(const CameraFeature &feature)
{
    const auto message = "Changing " + feature.title + " interrupts video and audio in all applications.";
    auto *dialog = ADW_ALERT_DIALOG(adw_alert_dialog_new("Restart Camera?", message.c_str()));
    adw_alert_dialog_add_responses(dialog, "cancel", "Cancel", "restart", "Restart Camera", nullptr);
    adw_alert_dialog_set_close_response(dialog, "cancel");
    adw_alert_dialog_set_default_response(dialog, "cancel");
    adw_alert_dialog_set_response_appearance(dialog, "restart", ADW_RESPONSE_DESTRUCTIVE);
    using Action = std::function<void()>;
    auto *action = new Action([this, key = feature.key, enabled = !feature.read().value_or(0), address = m_address] {
        if (!m_profile || address != m_address || m_profile->address() != address)
            return;
        const auto port = m_profile->port();
        const auto &features = m_profile->features;
        const auto it = std::find_if(features.begin(), features.end(), [&](const auto &item) { return item.key == key; });
        if (it == features.end() || !it->write(enabled)) {
            showToast("The camera rejected the change");
            return;
        }
        m_oldAddress = address;
        m_restartPort = port;
        m_restartDeadline = g_get_monotonic_time() + 45 * G_TIME_SPAN_SECOND;
        disconnectCamera();
        showStatus("Restarting Camera", "Waiting for the camera to reconnect…");
    });
    g_signal_connect_data(dialog, "response", G_CALLBACK(+[](AdwAlertDialog *, const char *response, Action *action) {
        if (g_str_equal(response, "restart"))
            (*action)();
    }), action, [](gpointer data, GClosure *) { delete static_cast<Action *>(data); }, G_CONNECT_DEFAULT);
    adw_dialog_present(ADW_DIALOG(dialog), GTK_WIDGET(m_window));
}

void CameraWindow::disconnectCamera()
{
    m_controls.disconnectCamera();
    m_profile.reset();
    m_camera.close();
    m_address.clear();
    gtk_widget_set_visible(GTK_WIDGET(m_outputMenu), false);
    gtk_widget_set_sensitive(m_bar, false);
    adw_window_title_set_subtitle(m_title, "");
    showStatus("Waiting for Camera", "Reconnect your webcam.");
}

void CameraWindow::checkCamera()
{
    if (m_uploading)
        return;
    const auto now = g_get_monotonic_time();
    if (m_camera.isOpen()) {
        if (m_profile->address() == m_address) {
            m_controls.poll();
            if (m_previewWanted && !m_preview.running() && now < m_retryUntil)
                updatePreview();
            return;
        }
        disconnectCamera();
    }
    if (m_restartDeadline && now > m_restartDeadline) {
        m_restartPort.clear();
        m_restartDeadline = 0;
        showStatus("Camera Restart Timed Out", "Reconnect your webcam.");
    }
    auto profile = findCamera(m_camera, m_restartPort);
    if (!profile)
        return;
    const auto address = profile->address();
    if (address.empty() || (m_restartDeadline && address == m_oldAddress)) {
        m_camera.close();
        return;
    }
    m_profile = std::move(profile);
    m_address = address;
    m_retryUntil = m_restartDeadline ? now + 6 * G_TIME_SPAN_SECOND : 0;
    m_restartPort.clear();
    m_restartDeadline = 0;
    adw_window_title_set_subtitle(m_title, m_profile->name().c_str());
    gtk_widget_set_sensitive(m_bar, true);
    loadPreview();
    m_controls.connectCamera(*m_profile);
    updateOutputs();
    updateFormats();
    updatePreview();
}

void CameraWindow::updateFormats()
{
    m_updating = true;
    m_formats = CameraPreview::formats(m_camera.devicePath());
    g_autoptr(GtkStringList) model = gtk_string_list_new(nullptr);
    guint selected = 0;
    for (guint i = 0; i < m_formats.size(); ++i) {
        const auto label = m_formats[i].label();
        gtk_string_list_append(model, label.c_str());
        if (label == m_format)
            selected = i;
    }
    gtk_drop_down_set_model(m_formatMenu, G_LIST_MODEL(model));
    gtk_drop_down_set_selected(m_formatMenu, selected);
    m_updating = false;
}

void CameraWindow::showStatus(const char *title, const char *description)
{
    m_preview.stop();
    if (m_output >= 0) {
        m_updating = true;
        m_output = -1;
        gtk_drop_down_set_selected(m_outputMenu, 0);
        m_updating = false;
    }
    m_controls.setPreviewRate(0);
    gtk_picture_set_paintable(m_picture, nullptr);
    adw_status_page_set_title(m_status, title);
    adw_status_page_set_description(m_status, description);
    gtk_stack_set_visible_child(m_stack, GTK_WIDGET(m_status));
    gtk_button_set_label(m_button, "Start Preview");
    gtk_widget_set_sensitive(m_snapshot, false);
}

void CameraWindow::updatePreview()
{
    if (!m_previewWanted) {
        showStatus("Preview Off", "Camera controls are still available.");
        return;
    }
    const auto index = gtk_drop_down_get_selected(m_formatMenu);
    if (index >= m_formats.size()) {
        showStatus("Preview Unavailable", "No compatible MJPEG formats found.");
        return;
    }
    gtk_button_set_label(m_button, "Stop Preview");
    gtk_widget_set_sensitive(m_snapshot, true);
    gtk_stack_set_visible_child(m_stack, GTK_WIDGET(m_picture));
    m_controls.setPreviewRate(m_formats[index].fps);
    m_preview.start(m_camera.devicePath(), m_picture, m_formats[index], m_output);
    m_preview.setRotation(m_appliedRotation);
}
