#include "CameraControls.h"
#include <algorithm>
#include <cmath>

namespace {

using Action = std::function<void()>;
using Kind = CameraFeature::Kind;

void connectAction(gpointer widget, const char *signal, Action callback)
{
    g_signal_connect_data(widget, signal, G_CALLBACK(+[](GObject *, Action *action) {
        (*action)();
    }), new Action(std::move(callback)), [](gpointer data, GClosure *) {
        delete static_cast<Action *>(data);
    }, G_CONNECT_DEFAULT);
}

void onChange(GtkWidget *widget, const char *signal, Action callback)
{
    g_signal_connect_data(widget, signal, G_CALLBACK(+[](GObject *, GParamSpec *, Action *action) {
        (*action)();
    }), new Action(std::move(callback)), [](gpointer data, GClosure *) {
        delete static_cast<Action *>(data);
    }, G_CONNECT_DEFAULT);
}

const char *pageIcon(const std::string &name)
{
    if (name == "Framing")
        return "focus-windows-symbolic";
    if (name == "Image")
        return "image-x-generic-symbolic";
    if (name == "Audio")
        return "audio-input-microphone-symbolic";
    return "camera-video-symbolic";
}

} // namespace

CameraControls::CameraControls(Settings &settings)
    : m_settings(settings), m_pages(ADW_VIEW_STACK(adw_view_stack_new()))
{
    const auto &app = m_settings.get("application");
    if (auto it = app.find("release_on_focus_loss"); it != app.end())
        m_releaseOnFocusLoss = it->second != 0;
}

void CameraControls::add(GtkWidget *row, const char *title)
{
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_preferences_group_add(m_group, row);
}

void CameraControls::change(CameraFeature &feature, int value)
{
    if (m_updating || !m_camera || m_address.empty() || m_camera->address() != m_address)
        return;
    const auto old = feature.read();
    if (old == value)
        return;
    if (feature.kind == Kind::Restart) {
        confirmRestart(feature);
    } else if (!old || !feature.enabled() || !feature.accepts(value) || !feature.write(value)) {
        notify("The camera could not apply that setting");
    } else if (feature.storage != CameraFeature::Storage::Transient &&
               !m_settings.update(m_camera->id(), {{feature.key, value}})) {
        notify("Could not save settings.yaml");
    }
    if (feature.kind != Kind::Number || feature.live)
        refresh(true);
}

void CameraControls::refresh(bool all)
{
    m_updating = true;
    for (const auto &read : m_readers)
        read();
    if (all) {
        for (const auto &read : m_numericReaders)
            read();
    }
    m_updating = false;
}

void CameraControls::render(CameraFeature &feature)
{
    if (feature.kind == Kind::Duration) {
        duration(feature);
        return;
    }
    GtkWidget *row;
    if (feature.kind == Kind::Info) {
        row = adw_action_row_new();
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_label_new(feature.description.c_str()));
    } else if (feature.kind == Kind::Upload) {
        row = adw_action_row_new();
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("document-open-symbolic"));
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), true);
        connectAction(row, "activated", [this] { upload(); });
    } else if (feature.kind == Kind::Switch || feature.kind == Kind::Restart) {
        row = adw_switch_row_new();
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), feature.kind == Kind::Restart ?
            "Changing this setting restarts the camera." : feature.description.c_str());
        onChange(row, "notify::active", [this, row, &feature] {
            change(feature, adw_switch_row_get_active(ADW_SWITCH_ROW(row)));
        });
        m_readers.push_back([row, &feature] {
            const auto current = feature.read();
            if (current)
                adw_switch_row_set_active(ADW_SWITCH_ROW(row), *current);
            if (!feature.disabledDescription.empty())
                adw_action_row_set_subtitle(ADW_ACTION_ROW(row), feature.enabled() ? feature.description.c_str() : feature.disabledDescription.c_str());
        });
    } else if (feature.kind == Kind::Choice) {
        row = adw_combo_row_new();
        g_autoptr(GtkStringList) model = gtk_string_list_new(nullptr);
        for (const auto &item : feature.choices)
            gtk_string_list_append(model, item.second.c_str());
        adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(model));
        onChange(row, "notify::selected", [this, row, &feature] {
            const auto index = adw_combo_row_get_selected(ADW_COMBO_ROW(row));
            if (index < feature.choices.size())
                change(feature, feature.choices[index].first);
        });
        m_readers.push_back([row, &feature] {
            const auto current = feature.read();
            auto *choices = GTK_STRING_LIST(adw_combo_row_get_model(ADW_COMBO_ROW(row)));
            guint selected = GTK_INVALID_LIST_POSITION;
            for (guint i = 0; i < feature.choices.size(); ++i) {
                const auto &[value, label] = feature.choices[i];
                if (label != gtk_string_list_get_string(choices, i)) {
                    const char *labels[] = {label.c_str(), nullptr};
                    gtk_string_list_splice(choices, i, 1, labels);
                }
                if (value == current)
                    selected = i;
            }
            adw_combo_row_set_selected(ADW_COMBO_ROW(row), selected);
        });
    } else {
        const double unit = feature.divisor;
        const int digits = unit == 100 ? 2 : unit == 10 ? 1 : 0;
        auto *adjustment = gtk_adjustment_new(feature.min / unit, feature.min / unit, feature.max / unit,
                                               feature.step / unit, feature.step / unit * feature.pageSteps, 0);
        if ((int64_t(feature.max) - feature.min) / feature.step > 500 || digits) {
            row = adw_spin_row_new(adjustment, feature.step / unit, static_cast<guint>(digits));
        } else {
            row = adw_action_row_new();
            auto *scale = gtk_scale_new(GTK_ORIENTATION_HORIZONTAL, adjustment);
            gtk_widget_set_size_request(scale, 150, -1);
            gtk_widget_set_hexpand(scale, true);
            gtk_scale_set_digits(GTK_SCALE(scale), digits);
            gtk_scale_set_draw_value(GTK_SCALE(scale), true);
            gtk_scale_set_value_pos(GTK_SCALE(scale), GTK_POS_RIGHT);
            gtk_range_set_round_digits(GTK_RANGE(scale), digits);
            adw_action_row_add_suffix(ADW_ACTION_ROW(row), scale);
        }
        connectAction(adjustment, "value-changed", [this, adjustment, unit, &feature] {
            const double raw = gtk_adjustment_get_value(adjustment) * unit;
            const auto steps = std::llround((raw - feature.min) / feature.step);
            const auto value = feature.min + steps * feature.step;
            if (value >= feature.min && value <= feature.max)
                change(feature, static_cast<int>(value));
            if (!m_updating && m_camera && !m_address.empty()) {
                m_updating = true;
                if (const auto current = feature.read())
                    gtk_adjustment_set_value(adjustment, *current / unit);
                m_updating = false;
            }
        });
        auto &readers = feature.live ? m_readers : m_numericReaders;
        readers.push_back([adjustment, unit, &feature] {
            if (const auto value = feature.read())
                gtk_adjustment_set_value(adjustment, *value / unit);
        });
    }
    add(row, feature.title.c_str());
    m_readers.push_back([row, &feature] { gtk_widget_set_sensitive(row, feature.enabled()); });
}

void CameraControls::duration(CameraFeature &feature)
{
    auto *enabled = ADW_SWITCH_ROW(adw_switch_row_new());
    add(GTK_WIDGET(enabled), feature.title.c_str());
    const int limit = feature.max;
    const int wholeHours = limit / 3600;
    auto *hours = ADW_SPIN_ROW(adw_spin_row_new_with_range(0, wholeHours, 1));
    auto *minutes = ADW_SPIN_ROW(adw_spin_row_new_with_range(0, 59, 1));
    auto *seconds = ADW_SPIN_ROW(adw_spin_row_new_with_range(0, 59, 1));
    add(GTK_WIDGET(hours), "Hours");
    add(GTK_WIDGET(minutes), "Minutes");
    add(GTK_WIDGET(seconds), "Seconds");
    const auto save = [this, &feature, enabled, hours, minutes, seconds, limit] {
        const int sum = int(adw_spin_row_get_value(hours)) * 3600 + int(adw_spin_row_get_value(minutes)) * 60
                      + int(adw_spin_row_get_value(seconds));
        change(feature, std::clamp(sum, 1, limit) * (adw_switch_row_get_active(enabled) ? 1 : -1));
    };
    onChange(GTK_WIDGET(enabled), "notify::active", save);
    for (auto *row : {hours, minutes, seconds})
        onChange(GTK_WIDGET(row), "notify::value", save);
    m_readers.push_back([&feature, enabled, hours, minutes, seconds, limit] {
        const int stored = feature.read().value_or(0);
        const int total = static_cast<int>(std::clamp<int64_t>(std::abs(int64_t(stored)), 1, limit));
        const int h = total / 3600;
        const int m = total / 60 % 60;
        adw_switch_row_set_active(enabled, stored > 0);
        for (auto *row : {hours, minutes, seconds})
            gtk_widget_set_sensitive(GTK_WIDGET(row), stored > 0);
        adw_spin_row_set_range(minutes, 0, std::min(59, (limit - h * 3600) / 60));
        adw_spin_row_set_range(seconds, h == 0 && m == 0 ? 1 : 0, std::min(59, limit - h * 3600 - m * 60));
        adw_spin_row_set_value(hours, h);
        adw_spin_row_set_value(minutes, m);
        adw_spin_row_set_value(seconds, total % 60);
    });
}

void CameraControls::build()
{
    std::map<std::string, AdwPreferencesPage *> pages;
    std::map<std::pair<std::string, std::string>, AdwPreferencesGroup *> groups;
    m_updating = true;
    for (auto &feature : m_camera->features) {
        if (feature.read && !feature.read())
            continue;
        auto &page = pages[feature.page];
        if (!page) {
            page = ADW_PREFERENCES_PAGE(adw_preferences_page_new());
            const auto *name = feature.page.c_str();
            adw_view_stack_add_titled_with_icon(m_pages, GTK_WIDGET(page), name, name, pageIcon(name));
        }
        auto &group = groups[{feature.page, feature.group}];
        if (!group) {
            group = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
            adw_preferences_group_set_title(group, feature.group.c_str());
            adw_preferences_page_add(page, group);
        }
        m_group = group;
        render(feature);
    }
    if (auto it = pages.find("Device"); it != pages.end()) {
        auto *group = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
        adw_preferences_group_set_title(group, "Application");
        auto *release = adw_switch_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(release), "Release on Focus Loss");
        adw_action_row_set_subtitle(ADW_ACTION_ROW(release),
            "Stop preview when you switch windows. Restart it manually. Virtual webcam output stays on.");
        adw_switch_row_set_active(ADW_SWITCH_ROW(release), m_releaseOnFocusLoss);
        onChange(release, "notify::active", [this, release] {
            m_releaseOnFocusLoss = adw_switch_row_get_active(ADW_SWITCH_ROW(release));
            if (!m_settings.update("application", {{"release_on_focus_loss", m_releaseOnFocusLoss}}))
                notify("Could not save settings.yaml");
        });
        adw_preferences_group_add(group, release);
        adw_preferences_page_add(it->second, group);
    }
    if (pages.count(m_selectedPage))
        adw_view_stack_set_visible_child_name(m_pages, m_selectedPage.c_str());
    refresh(true);
    updatePresets();
}

void CameraControls::connectCamera(CameraProfile &camera, bool restore)
{
    m_camera = &camera;
    m_address = camera.address();
    camera.discover();
    if (restore && !m_address.empty() && m_address == camera.address()) {
        Values applied;
        if (!camera.apply(m_settings.get(camera.id()), false, applied))
            notify("Some saved camera settings could not be applied");
    }
    build();
    rotate(camera.rotation());
}

void CameraControls::disconnectCamera()
{
    if (const auto *name = adw_view_stack_get_visible_child_name(m_pages))
        m_selectedPage = name;
    m_address.clear();
    m_camera = nullptr;
    m_readers.clear();
    m_numericReaders.clear();
    while (auto *page = gtk_widget_get_first_child(GTK_WIDGET(m_pages)))
        adw_view_stack_remove(m_pages, page);
    updatePresets();
}

void CameraControls::setBusy(bool busy)
{
    gtk_widget_set_sensitive(widget(), !busy);
    if (m_menu)
        gtk_widget_set_sensitive(m_menu, !busy && m_presets.valid());
}

void CameraControls::setPreviewRate(unsigned fps)
{
    if (m_camera) {
        m_camera->previewRate = fps;
        refresh();
    }
}

void CameraControls::poll()
{
    if (!m_camera)
        return;
    const int previous = m_camera->rotation();
    if (m_camera->poll()) {
        auto *camera = m_camera;
        disconnectCamera();
        connectCamera(*camera);
    } else {
        if (previous != m_camera->rotation())
            rotate(m_camera->rotation());
        refresh();
    }
}

GtkWidget *CameraControls::presetMenu()
{
    m_menu = gtk_menu_button_new();
    gtk_menu_button_set_label(GTK_MENU_BUTTON(m_menu), "Presets");
    auto *popover = GTK_POPOVER(gtk_popover_new());
    auto *box = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 6));
    gtk_popover_set_child(popover, GTK_WIDGET(box));
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(m_menu), GTK_WIDGET(popover));
    for (int slot = 1; slot <= 3; ++slot) {
        auto *line = GTK_BOX(gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6));
        auto *recall = gtk_button_new();
        auto *rename = gtk_button_new_from_icon_name("document-edit-symbolic");
        gtk_widget_set_tooltip_text(rename, "Rename preset");
        auto *save = gtk_button_new_from_icon_name("document-save-symbolic");
        gtk_widget_set_tooltip_text(save, "Save current framing and image settings in this slot");
        gtk_widget_set_hexpand(recall, true);
        gtk_box_append(line, recall);
        gtk_box_append(line, rename);
        gtk_box_append(line, save);
        gtk_box_append(box, GTK_WIDGET(line));
        m_recall.push_back(recall);
        connectAction(recall, "clicked", [this, slot] { preset(slot, false); });
        connectAction(rename, "clicked", [this, slot] { renamePreset(slot); });
        connectAction(save, "clicked", [this, slot] { preset(slot, true); });
    }
    updatePresets();
    return m_menu;
}

void CameraControls::renamePreset(int slot)
{
    gtk_menu_button_popdown(GTK_MENU_BUTTON(m_menu));
    if (!m_camera)
        return;
    const auto number = std::to_string(slot);
    const auto section = m_camera->id() + "_" + number;
    auto *dialog = ADW_ALERT_DIALOG(adw_alert_dialog_new("Rename Preset", "Leave the name blank to restore the default."));
    auto *entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), ("Preset " + number).c_str());
    gtk_entry_set_activates_default(GTK_ENTRY(entry), true);
    gtk_editable_set_text(GTK_EDITABLE(entry), m_presets.name(section).c_str());
    gtk_editable_select_region(GTK_EDITABLE(entry), 0, -1);
    adw_alert_dialog_set_extra_child(dialog, entry);
    adw_dialog_set_focus(ADW_DIALOG(dialog), entry);
    adw_alert_dialog_add_responses(dialog, "cancel", "Cancel", "rename", "Rename", nullptr);
    adw_alert_dialog_set_close_response(dialog, "cancel");
    adw_alert_dialog_set_default_response(dialog, "rename");
    adw_alert_dialog_set_response_appearance(dialog, "rename", ADW_RESPONSE_SUGGESTED);
    auto *action = new Action([this, entry, section] {
        g_autofree char *name = g_strdup(gtk_editable_get_text(GTK_EDITABLE(entry)));
        if (!m_presets.rename(section, g_strstrip(name)))
            notify("Could not rename preset");
        updatePresets();
    });
    g_signal_connect_data(dialog, "response", G_CALLBACK(+[](AdwAlertDialog *, const char *response, Action *callback) {
        if (g_str_equal(response, "rename"))
            (*callback)();
    }), action, [](gpointer data, GClosure *) { delete static_cast<Action *>(data); }, G_CONNECT_DEFAULT);
    adw_dialog_present(ADW_DIALOG(dialog), m_menu);
}

void CameraControls::updatePresets()
{
    if (!m_menu)
        return;
    const bool available = m_camera && std::any_of(m_camera->features.begin(), m_camera->features.end(),
        [](const auto &feature) { return feature.storage == CameraFeature::Storage::Preset && feature.read(); });
    gtk_widget_set_visible(m_menu, available);
    gtk_widget_set_sensitive(m_menu, available && m_presets.valid());
    gtk_widget_set_tooltip_text(m_menu, m_presets.valid() ? "Save and recall camera settings" : "Invalid presets.yaml");
    for (size_t i = 0; m_camera && i < m_recall.size(); ++i) {
        const auto number = std::to_string(i + 1);
        const auto section = m_camera->id() + "_" + number;
        const bool empty = m_presets.get(section).empty();
        auto label = m_presets.name(section);
        if (label.empty())
            label = "Preset " + number;
        if (empty)
            label += " (Empty)";
        auto *button = GTK_BUTTON(m_recall[i]);
        gtk_button_set_label(button, label.c_str());
        auto *text = GTK_LABEL(gtk_button_get_child(button));
        gtk_label_set_max_width_chars(text, 20);
        gtk_label_set_ellipsize(text, PANGO_ELLIPSIZE_END);
        gtk_widget_set_tooltip_text(m_recall[i], label.c_str());
        gtk_widget_set_sensitive(m_recall[i], !empty);
    }
}

void CameraControls::preset(int slot, bool save)
{
    gtk_menu_button_popdown(GTK_MENU_BUTTON(m_menu));
    if (!m_camera || m_address.empty() || m_camera->address() != m_address)
        return;
    const auto section = m_camera->id() + "_" + std::to_string(slot);
    if (save) {
        const auto values = m_camera->capture();
        notify(!values.empty() && m_presets.put(section, values) ? "Preset saved" : "Could not save preset");
        updatePresets();
        return;
    }
    Values applied;
    const auto &saved = m_presets.get(section);
    const bool complete = m_camera->apply(saved, true, applied) && applied.size() == saved.size();
    refresh(true);
    if (!m_settings.update(m_camera->id(), applied))
        notify("Could not save settings.yaml");
    else
        notify(complete ? "Preset applied" : "Some preset settings could not be applied");
}
