#include "SleepBackground.h"
#include <adwaita.h>
#include <memory>
#include <algorithm>

namespace {

struct Transfer {
    GtkWindow *parent;
    Upload send;
    std::function<void(bool)> finished;
    GFile *file = nullptr;
    ~Transfer() { g_clear_object(&file); }
};

bool convertAndSend(Transfer &job)
{
    constexpr int width = 1536;
    constexpr int height = 864;
    g_autoptr(GFileInputStream) stream = g_file_read(job.file, nullptr, nullptr);
    if (!stream)
        return false;
    g_autoptr(GdkPixbuf) image = gdk_pixbuf_new_from_stream_at_scale(G_INPUT_STREAM(stream), width, width,
                                                                     true, nullptr, nullptr);
    if (!image)
        return false;
    g_autoptr(GdkPixbuf) source = gdk_pixbuf_apply_embedded_orientation(image);
    g_autoptr(GdkPixbuf) canvas = gdk_pixbuf_new(GDK_COLORSPACE_RGB, false, 8, width, height);
    gdk_pixbuf_fill(canvas, 0x000000ff);
    const int w = gdk_pixbuf_get_width(source);
    const int h = gdk_pixbuf_get_height(source);
    const double scale = std::min(double(width) / w, double(height) / h);
    const int scaledWidth = std::max(1, int(w * scale));
    const int scaledHeight = std::max(1, int(h * scale));
    const int x = (width - scaledWidth) / 2;
    const int y = (height - scaledHeight) / 2;
    gdk_pixbuf_composite(source, canvas, x, y, scaledWidth, scaledHeight, x, y, scale, scale,
                         GDK_INTERP_BILINEAR, 255);
    g_autofree char *jpeg = nullptr;
    gsize size = 0;
    return gdk_pixbuf_save_to_buffer(canvas, &jpeg, &size, "jpeg", nullptr, "quality", "85", nullptr) &&
           job.send(reinterpret_cast<uint8_t *>(jpeg), size);
}

void selected(GObject *dialog, GAsyncResult *result, gpointer data)
{
    std::unique_ptr<Transfer> job(static_cast<Transfer *>(data));
    job->file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(dialog), result, nullptr);
    if (!job->file) {
        job->finished(false);
        return;
    }
    g_autoptr(GTask) task = g_task_new(job->parent, nullptr, [](GObject *, GAsyncResult *result, gpointer) {
        auto *job = static_cast<Transfer *>(g_task_get_task_data(G_TASK(result)));
        const bool success = g_task_propagate_boolean(G_TASK(result), nullptr);
        job->finished(success);
        if (!success && gtk_window_get_application(job->parent)) {
            auto *error = adw_alert_dialog_new("Upload Failed", "Check the image file and camera connection.");
            adw_alert_dialog_add_response(ADW_ALERT_DIALOG(error), "close", "Close");
            adw_dialog_present(error, GTK_WIDGET(job->parent));
        }
    }, nullptr);
    g_task_set_task_data(task, job.release(), [](gpointer data) { delete static_cast<Transfer *>(data); });
    g_task_run_in_thread(task, [](GTask *task, gpointer, gpointer data, GCancellable *) {
        g_task_return_boolean(task, convertAndSend(*static_cast<Transfer *>(data)));
    });
}

} // namespace

void uploadBackground(GtkWindow *parent, Upload send, std::function<void(bool)> finished)
{
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Replace Custom Sleep Background");
    gtk_file_dialog_set_accept_label(dialog, "Upload and Replace");
    g_autoptr(GtkFileFilter) filter = gtk_file_filter_new();
    gtk_file_filter_add_mime_type(filter, "image/jpeg");
    gtk_file_filter_add_mime_type(filter, "image/png");
    g_autoptr(GListStore) filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_list_store_append(filters, filter);
    gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
    gtk_file_dialog_open(dialog, parent, nullptr, selected, new Transfer{parent, std::move(send), std::move(finished)});
}
