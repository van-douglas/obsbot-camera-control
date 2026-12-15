#ifndef GTK_SLEEP_BACKGROUND_H
#define GTK_SLEEP_BACKGROUND_H

#include <gtk/gtk.h>
#include <functional>

using Upload = std::function<bool(const uint8_t *, size_t)>;
void uploadBackground(GtkWindow *parent, Upload send, std::function<void(bool)> finished);

#endif
