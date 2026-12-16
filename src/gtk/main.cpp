#include "CameraWindow.h"
#include <memory>

namespace {

void deleteWindow(gpointer data)
{
    delete static_cast<CameraWindow *>(data);
}

void activate(GtkApplication *app, gpointer)
{
    auto *window = gtk_application_get_active_window(app);
    if (!window) {
        window = GTK_WINDOW(adw_application_window_new(app));
        auto controller = std::make_unique<CameraWindow>(window);
        g_object_set_data_full(G_OBJECT(window), "camera-window", controller.release(), deleteWindow);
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
