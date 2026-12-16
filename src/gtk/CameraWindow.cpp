#include "CameraWindow.h"
#include "SleepBackground.h"
#include <algorithm>

CameraWindow::CameraWindow(GtkWindow *window) : m_window(window)
{
    gtk_window_set_title(window, "OBSBOT Camera Control");
#if GTK_CHECK_VERSION(4, 20, 0)
    gtk_window_set_gravity(window, GTK_WINDOW_GRAVITY_TOP_END);
#endif
    gtk_window_set_default_size(window, m_expandedWidth, 720);
    gtk_widget_set_size_request(GTK_WIDGET(window), 380, 420);

    auto *split = ADW_OVERLAY_SPLIT_VIEW(adw_overlay_split_view_new());
    m_split = split;
    adw_overlay_split_view_set_sidebar_position(split, GTK_PACK_END);
    adw_overlay_split_view_set_min_sidebar_width(split, 370);
    adw_overlay_split_view_set_max_sidebar_width(split, 460);
    adw_overlay_split_view_set_sidebar_width_fraction(split, 0.36);
    adw_overlay_split_view_set_content(split, previewPane(split));
    adw_overlay_split_view_set_sidebar(split, settingsPane(split));
    m_toasts = ADW_TOAST_OVERLAY(adw_toast_overlay_new());
    // Apply the narrow-window breakpoint only to the expanded layout.
    auto *bin = ADW_BREAKPOINT_BIN(adw_breakpoint_bin_new());
    gtk_widget_set_size_request(GTK_WIDGET(bin), 380, 420);
    adw_breakpoint_bin_set_child(bin, GTK_WIDGET(split));
    auto *layout = GTK_STACK(gtk_stack_new());
    gtk_stack_set_hhomogeneous(layout, false);
    gtk_stack_add_named(layout, GTK_WIDGET(bin), "expanded");
    adw_toast_overlay_set_child(m_toasts, GTK_WIDGET(layout));
    adw_application_window_set_content(ADW_APPLICATION_WINDOW(window), GTK_WIDGET(m_toasts));

    auto *compact = adw_breakpoint_new(adw_breakpoint_condition_parse("max-width: 850sp"));
    adw_breakpoint_add_setters(compact, G_OBJECT(split), "collapsed", true, nullptr);
    adw_breakpoint_bin_add_breakpoint(bin, compact);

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
    g_signal_connect(window, "notify::is-active", G_CALLBACK(+[](GtkWindow *, GParamSpec *, CameraWindow *self) {
        self->focusChanged();
    }), this);
    g_signal_connect(window, "close-request", G_CALLBACK(+[](GtkWindow *, CameraWindow *self) -> gboolean {
        if (self->m_uploading)
            self->showToast("Wait for the sleep background upload to finish");
        return self->m_uploading;
    }), this);
    if (!m_settings.valid())
        showToast("Invalid settings.yaml. Changes will not be saved.");
    m_preview.onError = [this](const char *message) {
        showStatus(Status::Unavailable, message);
        if (m_previewHidden)
            showToast(message);
    };
    gtk_widget_set_sensitive(m_bar, false);
    showStatus(Status::Waiting, "Connect a supported webcam to get started.");
    const auto &app = m_settings.get("application");
    if (app.count("preview_hidden") && app.at("preview_hidden") == 1)
        setPreviewHidden(true);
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
    auto *panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(panel), GTK_WIDGET(switcher));
    gtk_widget_set_vexpand(m_controls.widget(), true);
    gtk_box_append(GTK_BOX(panel), m_controls.widget());
    auto *pages = GTK_STACK(gtk_stack_new());
    gtk_stack_add_named(pages, panel, "settings");
    adw_toolbar_view_set_content(toolbar, GTK_WIDGET(pages));
    return GTK_WIDGET(toolbar);
}

GtkWidget *CameraWindow::previewPane(AdwOverlaySplitView *split)
{
    auto *toolbar = ADW_TOOLBAR_VIEW(adw_toolbar_view_new());
    auto *header = ADW_HEADER_BAR(adw_header_bar_new());
    m_title = ADW_WINDOW_TITLE(adw_window_title_new("OBSBOT Camera Control", ""));
    auto *titles = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(titles), GTK_WIDGET(m_title));
    m_deviceMenu = GTK_DROP_DOWN(gtk_drop_down_new(nullptr, nullptr));
    gtk_widget_set_visible(GTK_WIDGET(m_deviceMenu), false);
    gtk_widget_set_tooltip_text(GTK_WIDGET(m_deviceMenu), "Select the camera to preview and control");
    gtk_accessible_update_property(GTK_ACCESSIBLE(m_deviceMenu), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   "Active camera", -1);
    gtk_box_append(GTK_BOX(titles), GTK_WIDGET(m_deviceMenu));
    adw_header_bar_set_title_widget(header, titles);
    g_signal_connect(m_deviceMenu, "notify::selected", G_CALLBACK(+[](GObject *, GParamSpec *, CameraWindow *self) {
        const auto index = gtk_drop_down_get_selected(self->m_deviceMenu);
        if (self->m_updating || self->m_uploading || index >= self->m_devices.size())
            return;
        const auto &selected = self->m_devices[index];
        if (self->m_selectedPort == selected.port && self->m_selectedModel == selected.model)
            return;
        self->m_restartDeadline = 0;
        self->m_restartPort.clear();
        self->m_selectedPort = selected.port;
        self->m_selectedModel = selected.model;
        self->disconnectCamera();
        auto *model = gtk_drop_down_get_model(self->m_deviceMenu);
        if (g_list_model_get_n_items(model) > self->m_devices.size())
            gtk_string_list_remove(GTK_STRING_LIST(model), static_cast<guint>(self->m_devices.size()));
        if (self->m_devices.size() == 1) {
            gtk_widget_set_visible(GTK_WIDGET(self->m_deviceMenu), false);
            gtk_widget_set_visible(GTK_WIDGET(self->m_title), true);
        }
        self->checkCamera();
    }), this);
    adw_header_bar_pack_start(header, m_controls.presetMenu());
    m_previewToggle = GTK_BUTTON(gtk_button_new_from_icon_name("view-conceal-symbolic"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(m_previewToggle), "Hide preview");
    g_signal_connect(m_previewToggle, "clicked", G_CALLBACK(+[](GtkButton *, CameraWindow *self) {
        self->setPreviewHidden(!self->m_previewHidden);
        if (!self->m_settings.update("application", {{"preview_hidden", self->m_previewHidden}}))
            self->showToast("Could not save settings.yaml");
    }), this);
    auto *toggle = gtk_toggle_button_new();
    m_sidebarToggle = toggle;
    gtk_button_set_icon_name(GTK_BUTTON(toggle), "sidebar-show-right-symbolic");
    gtk_widget_set_tooltip_text(toggle, "Show camera controls");
    g_object_bind_property(split, "show-sidebar", toggle, "active",
                           GBindingFlags(G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE));
    adw_header_bar_pack_end(header, toggle);
    adw_header_bar_pack_end(header, GTK_WIDGET(m_previewToggle));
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
        self->m_previewReleased = false;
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
        if (index) {
            self->m_previewReleased = false;
            self->m_previewWanted = true;
        }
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
    if (m_preview.snapshot(path))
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
        values["width"] = static_cast<int>(m_formats[index].width);
        values["raw"] = m_formats[index].raw;
        values["fps_denominator"] = static_cast<int>(m_formats[index].denominator);
        values["height"] = static_cast<int>(m_formats[index].height);
        values["fps"] = static_cast<int>(m_formats[index].fps);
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
    m_rotation = 0;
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
    gtk_widget_set_sensitive(GTK_WIDGET(m_previewToggle), false);
    gtk_widget_set_sensitive(GTK_WIDGET(m_deviceMenu), false);
    m_controls.setBusy(true);
    gtk_widget_set_sensitive(m_bar, false);
    gtk_widget_set_sensitive(GTK_WIDGET(m_outputMenu), false);
    uploadBackground(m_window, std::move(send), [this](bool success) {
        m_uploading = false;
        gtk_widget_set_sensitive(GTK_WIDGET(m_previewToggle), true);
        gtk_widget_set_sensitive(GTK_WIDGET(m_deviceMenu), true);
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
        showStatus(Status::Restarting, "Waiting for the camera to reconnect…");
    });
    g_signal_connect_data(dialog, "response", G_CALLBACK(+[](AdwAlertDialog *, const char *response, Action *callback) {
        if (g_str_equal(response, "restart"))
            (*callback)();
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
    showStatus(Status::Waiting, "Reconnect your webcam.");
}

void CameraWindow::updateDevices()
{
    auto devices = m_discovery.scan();
    if (std::equal(devices.begin(), devices.end(), m_devices.begin(), m_devices.end(),
                   [](const CameraDevice &a, const CameraDevice &b) { return a.address == b.address; }))
        return;
    m_devices = std::move(devices);
    g_autoptr(GtkStringList) model = gtk_string_list_new(nullptr);
    guint selected = m_selectedPort.empty() && !m_devices.empty() ? 0 : GTK_INVALID_LIST_POSITION;
    for (guint i = 0; i < m_devices.size(); ++i) {
        const auto &device = m_devices[i];
        gtk_string_list_append(model, (device.name + " · " + device.path).c_str());
        if (device.port == m_selectedPort && device.model == m_selectedModel)
            selected = i;
    }
    if (!m_devices.empty() && selected >= m_devices.size()) {
        selected = static_cast<guint>(m_devices.size());
        gtk_string_list_append(model, "Select a camera");
    }
    m_updating = true;
    gtk_drop_down_set_model(m_deviceMenu, G_LIST_MODEL(model));
    gtk_drop_down_set_selected(m_deviceMenu, selected);
    const bool picker = m_devices.size() > 1 || (!m_devices.empty() && selected >= m_devices.size());
    gtk_widget_set_visible(GTK_WIDGET(m_title), !picker);
    gtk_widget_set_visible(GTK_WIDGET(m_deviceMenu), picker);
    m_updating = false;
}

void CameraWindow::checkCamera()
{
    if (m_uploading)
        return;
    updateDevices();
    const auto now = g_get_monotonic_time();
    if (m_camera.isOpen()) {
        const auto selected = gtk_drop_down_get_selected(m_deviceMenu);
        if (selected < m_devices.size() && m_devices[selected].path == m_camera.devicePath() &&
            m_profile->address() == m_address) {
            m_controls.poll();
            if (m_previewWanted && !m_previewReleased && !m_preview.running() && now < m_retryUntil)
                updatePreview();
            return;
        }
        disconnectCamera();
    }
    if (m_restartDeadline && now > m_restartDeadline) {
        m_restartPort.clear();
        m_restartDeadline = 0;
        showStatus(Status::Timeout, "Reconnect your webcam.");
    }
    const auto index = gtk_drop_down_get_selected(m_deviceMenu);
    if (index >= m_devices.size())
        return;
    const auto &device = m_devices[index];
    if (m_restartDeadline && device.port != m_restartPort)
        return;
    auto profile = openCamera(m_camera, device);
    if (!profile)
        return;
    const auto address = profile->address();
    if (address.empty() || (m_restartDeadline && address == m_oldAddress)) {
        m_camera.close();
        return;
    }
    m_selectedPort = device.port;
    m_selectedModel = device.model;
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
    const auto &settings = m_settings.get(m_profile->id());
    const auto get = [&settings](const char *key, unsigned fallback) {
        const auto it = settings.find(key);
        return it == settings.end() ? fallback : unsigned(it->second);
    };
    guint selected = 0;
    for (guint i = 0; i < m_formats.size(); ++i) {
        const auto label = m_formats[i].label();
        gtk_string_list_append(model, label.c_str());
        const auto &format = m_formats[i];
        if (format.width == get("width", format.width) && format.height == get("height", 1080) &&
            format.fps == get("fps", 30) && format.denominator == get("fps_denominator", 1) &&
            format.raw == get("raw", 0))
            selected = i;
    }
    gtk_drop_down_set_model(m_formatMenu, G_LIST_MODEL(model));
    gtk_drop_down_set_selected(m_formatMenu, selected);
    m_updating = false;
}

void CameraWindow::showStatus(Status status, const char *description)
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
    const char *title;
    switch (status) {
    case Status::Unavailable: title = "Preview Unavailable"; break;
    case Status::Waiting: title = "Waiting for Camera"; break;
    case Status::Restarting: title = "Restarting Camera"; break;
    case Status::Timeout: title = "Camera Restart Timed Out"; break;
    case Status::Off: title = "Preview Off"; break;
    case Status::Released: title = "Camera Released"; break;
    default: return;
    }
    adw_status_page_set_title(m_status, title);
    adw_status_page_set_description(m_status, description);
    if (!m_previewHidden || !m_profile)
        gtk_stack_set_visible_child(m_stack, GTK_WIDGET(m_status));
    gtk_button_set_label(m_button, "Start Preview");
    gtk_widget_set_sensitive(m_snapshot, false);
}

#if GTK_CHECK_VERSION(4, 20, 0)
// A second size request from the controls can reset GTK's Wayland gravity
// offset before the resize is committed. Keep the current image for that frame.
static void holdPanel(GtkWidget *panel)
{
    auto *pages = GTK_STACK(panel);
    if (!gtk_widget_get_mapped(panel) || gtk_stack_get_child_by_name(pages, "snapshot"))
        return;
    g_autoptr(GdkPaintable) paintable = gtk_widget_paintable_new(panel);
    g_autoptr(GdkPaintable) image = gdk_paintable_get_current_image(paintable);
    auto *snapshot = gtk_picture_new_for_paintable(image);
    gtk_stack_add_named(pages, snapshot, "snapshot");
    gtk_stack_set_visible_child(pages, snapshot);
    gtk_widget_add_tick_callback(panel, +[](GtkWidget *widget, GdkFrameClock *, gpointer data) -> gboolean {
        auto *ready = static_cast<bool *>(data);
        if (!*ready) {
            *ready = true;
            return G_SOURCE_CONTINUE;
        }
        auto *stack = GTK_STACK(widget);
        gtk_stack_set_visible_child_name(stack, "settings");
        gtk_stack_remove(stack, gtk_stack_get_child_by_name(stack, "snapshot"));
        return G_SOURCE_REMOVE;
    }, new bool(false), [](gpointer data) { delete static_cast<bool *>(data); });
}

#endif

void CameraWindow::setPreviewHidden(bool hidden)
{
    m_previewHidden = hidden;
    gtk_button_set_icon_name(m_previewToggle, hidden ? "view-reveal-symbolic" : "view-conceal-symbolic");
    gtk_widget_set_tooltip_text(GTK_WIDGET(m_previewToggle), hidden ? "Show preview" : "Hide preview");
    gtk_widget_set_visible(m_sidebarToggle, !hidden);
    gtk_widget_set_visible(m_bar, !hidden);

    // Move the existing controls so the active page and its bindings survive the change.
    auto *sidebar = ADW_TOOLBAR_VIEW(adw_overlay_split_view_get_sidebar(m_split));
    const bool resize = !gtk_window_is_maximized(m_window) && !gtk_window_is_fullscreen(m_window);
    int width, height;
    gtk_window_get_default_size(m_window, &width, &height);
    auto *layout = GTK_STACK(adw_toast_overlay_get_child(m_toasts));
    auto *panel = hidden ? adw_toolbar_view_get_content(sidebar) : gtk_stack_get_child_by_name(m_stack, "controls");
    const int panelWidth = gtk_widget_get_mapped(panel) ? gtk_widget_get_width(panel) : 0;
#if GTK_CHECK_VERSION(4, 20, 0)
    if (resize)
        holdPanel(panel);
#endif
    if (hidden) {
        g_object_ref(panel);
        adw_toolbar_view_set_content(sidebar, nullptr);
        gtk_stack_add_named(m_stack, panel, "controls");
        g_object_unref(panel);
        if (m_profile)
            gtk_stack_set_visible_child(m_stack, panel);
        auto *toolbar = adw_overlay_split_view_get_content(m_split);
        g_object_ref(toolbar);
        adw_overlay_split_view_set_content(m_split, nullptr);
        gtk_stack_add_child(layout, toolbar);
        gtk_stack_set_visible_child(layout, toolbar);
        g_object_unref(toolbar);
        if (resize && width > 0) {
            m_expandedWidth = width;
            const int fallback = int(width * adw_overlay_split_view_get_sidebar_width_fraction(m_split));
            const int compactWidth = panelWidth > 0 ? panelWidth : std::clamp(fallback, 380, 460);
            gtk_window_set_default_size(m_window, std::min(compactWidth, width), height);
        }
    } else {
        auto *toolbar = gtk_stack_get_visible_child(layout);
        g_object_ref(toolbar);
        gtk_stack_set_visible_child_name(layout, "expanded");
        gtk_stack_remove(layout, toolbar);
        adw_overlay_split_view_set_content(m_split, toolbar);
        g_object_unref(toolbar);
        g_object_ref(panel);
        gtk_stack_remove(m_stack, panel);
        adw_toolbar_view_set_content(sidebar, panel);
        g_object_unref(panel);
        if (resize)
            gtk_window_set_default_size(m_window, m_expandedWidth, height);
    }

    if (m_output >= 0 && m_preview.running()) {
        if (!hidden)
            gtk_stack_set_visible_child(m_stack, GTK_WIDGET(m_picture));
    } else if (m_profile) {
        updatePreview();
    }
}

void CameraWindow::focusChanged()
{
    if (gtk_window_is_active(m_window)) {
        // Only the first activation may start a preview automatically.
        if (m_waitingForFocus) {
            m_waitingForFocus = false;
            if (m_profile && m_controls.releaseOnFocusLoss() && !m_preview.running())
                updatePreview();
        }
        return;
    }
    if (!m_controls.releaseOnFocusLoss() || m_output >= 0)
        return;
    m_retryUntil = 0;
    m_previewReleased = true;
    if (m_profile && m_previewWanted && !m_previewHidden)
        updatePreview();
}

void CameraWindow::updatePreview()
{
    if (m_previewHidden)
        gtk_stack_set_visible_child_name(m_stack, "controls");
    if (!m_previewWanted || (m_previewHidden && m_output < 0)) {
        showStatus(Status::Off, "Camera controls are still available.");
        return;
    }
    if (m_output < 0 && (m_previewReleased ||
                         (m_controls.releaseOnFocusLoss() && !gtk_window_is_active(m_window)))) {
        showStatus(Status::Released, "Other apps can use the camera. Select Start Preview to resume.");
        return;
    }
    const auto index = gtk_drop_down_get_selected(m_formatMenu);
    if (index >= m_formats.size()) {
        m_preview.onError("No compatible MJPEG or YUYV formats found.");
        return;
    }
    gtk_button_set_label(m_button, "Stop Preview");
    gtk_widget_set_sensitive(m_snapshot, true);
    if (!m_previewHidden)
        gtk_stack_set_visible_child(m_stack, GTK_WIDGET(m_picture));
    m_controls.setPreviewRate(m_formats[index].rate());
    m_preview.start(m_camera.devicePath(), m_picture, m_formats[index], m_output);
    m_preview.setRotation(m_appliedRotation);
}
