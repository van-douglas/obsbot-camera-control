#include "SleepBackground.h"
#include <adwaita.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <utility>

namespace {

struct Transfer {
    GtkWindow *parent = nullptr;
    Upload send;
    std::function<void(bool)> finished;
    GFile *file = nullptr;
    ~Transfer() { g_clear_object(&file); }
};

constexpr int backgroundWidth = 1536;
constexpr gsize maxImageBytes = gsize{16} * 1024 * 1024;

void prepareImage(GdkPixbufLoader *loader, int width, int height, bool *accepted)
{
    *accepted = width > 0 && height > 0 && width <= 16384 && height <= 16384 &&
                width <= (48 * 1000 * 1000) / height;
    if (!*accepted) {
        gdk_pixbuf_loader_set_size(loader, 1, 1);
        return;
    }
    const int longest = std::max(width, height);
    if (longest > backgroundWidth)
        gdk_pixbuf_loader_set_size(loader, std::max(1, width * backgroundWidth / longest),
                                  std::max(1, height * backgroundWidth / longest));
}

GdkPixbuf *loadBackground(GFile *file)
{
    g_autoptr(GFileInfo) info = g_file_query_info(file, "standard::type,standard::size",
                                                 G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
    if (!info || g_file_info_get_file_type(info) != G_FILE_TYPE_REGULAR ||
        g_file_info_get_size(info) > static_cast<goffset>(maxImageBytes))
        return nullptr;
    g_autoptr(GFileInputStream) stream = g_file_read(file, nullptr, nullptr);
    if (!stream)
        return nullptr;

    auto *input = G_INPUT_STREAM(stream);
    guint8 chunk[16384];
    gsize size = 0;
    if (!g_input_stream_read_all(input, chunk, 8, &size, nullptr, nullptr) || size != 8)
        return nullptr;
    const bool png = std::memcmp(chunk, "\x89PNG\r\n\x1a\n", 8) == 0;
    if (!png && std::memcmp(chunk, "\xff\xd8\xff", 3) != 0)
        return nullptr;

    bool accepted = false;
    g_autoptr(GdkPixbufLoader) loader = gdk_pixbuf_loader_new_with_type(png ? "png" : "jpeg", nullptr);
    if (!loader)
        return nullptr;
    g_signal_connect(loader, "size-prepared", G_CALLBACK(prepareImage), &accepted);
    gsize total = 0;
    bool complete = false;
    while (size <= maxImageBytes - total && gdk_pixbuf_loader_write(loader, chunk, size, nullptr)) {
        total += size;
        const auto count = g_input_stream_read(input, chunk, sizeof(chunk), nullptr, nullptr);
        if (count <= 0) {
            complete = count == 0;
            break;
        }
        size = static_cast<gsize>(count);
    }
    if (!gdk_pixbuf_loader_close(loader, nullptr) || !complete || !accepted)
        return nullptr;
    auto *image = gdk_pixbuf_loader_get_pixbuf(loader);
    return image ? gdk_pixbuf_apply_embedded_orientation(image) : nullptr;
}

bool convertAndSend(Transfer &job)
{
    constexpr int width = backgroundWidth;
    constexpr int height = 864;
    g_autoptr(GdkPixbuf) source = loadBackground(job.file);
    if (!source)
        return false;
    g_autoptr(GdkPixbuf) canvas = gdk_pixbuf_new(GDK_COLORSPACE_RGB, false, 8, width, height);
    if (!canvas)
        return false;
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

void runUpload(GTask *worker, gpointer, gpointer data, GCancellable *)
{
    g_task_return_boolean(worker, convertAndSend(*static_cast<Transfer *>(data)));
}

void finishUpload(GObject *, GAsyncResult *result, gpointer)
{
    auto *job = static_cast<Transfer *>(g_task_get_task_data(G_TASK(result)));
    const bool success = g_task_propagate_boolean(G_TASK(result), nullptr);
    job->finished(success);
    if (!success && job->file && gtk_window_get_application(job->parent)) {
        auto *error = adw_alert_dialog_new("Upload Failed",
            "Check the camera connection and choose a PNG or JPEG up to 16 MiB, "
            "48 megapixels and 16,384 pixels per side.");
        adw_alert_dialog_add_response(ADW_ALERT_DIALOG(error), "close", "Close");
        adw_dialog_present(error, GTK_WIDGET(job->parent));
    }
}

void deleteTransfer(gpointer data)
{
    delete static_cast<Transfer *>(data);
}

void selected(GObject *dialog, GAsyncResult *selection, gpointer context)
{
    g_autoptr(GTask) task = G_TASK(context);
    auto *job = static_cast<Transfer *>(g_task_get_task_data(task));
    job->file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(dialog), selection, nullptr);
    if (job->file)
        g_task_run_in_thread(task, runUpload);
    else
        g_task_return_boolean(task, false);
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
    // The task keeps the parent and transfer alive through selection, cancellation and upload.
    auto job = std::make_unique<Transfer>();
    job->parent = parent;
    job->send = std::move(send);
    job->finished = std::move(finished);
    auto *task = g_task_new(parent, nullptr, finishUpload, nullptr);
    g_task_set_task_data(task, job.release(), deleteTransfer);
    gtk_file_dialog_open(dialog, parent, nullptr, selected, task);
}
