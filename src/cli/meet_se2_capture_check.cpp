#include "MeetSe2Preview.h"
#include "V4l2Backend.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <iostream>

// Run on an idle Meet SE 2. Keep only frame timing and decoded dimensions.
static bool checkMode(const QString &device, const QString &address, const MeetSe2Preview::Mode &mode)
{
    QElapsedTimer timer;
    qint64 first = 0;
    qint64 last = 0;
    int frames = 0;
    int late = 0;
    bool dimensionsMatch = true;

    MeetSe2Preview capture(device, address, mode, [&](const QImage &image) {
        if (!timer.isValid())
            timer.start();
        const qint64 now = timer.nsecsElapsed();
        if (now < 1'000'000'000)
            return;
        if (!frames)
            first = now;
        else if (now - last > 1'500'000'000 / mode.fps)
            ++late;
        ++frames;
        last = now;
        dimensionsMatch = dimensionsMatch && image.size() == mode.size;
        if (last - first >= 5'000'000'000)
            QThread::currentThread()->requestInterruption();
    });
    capture.start();
    if (!capture.wait(20000)) {
        capture.requestInterruption();
        capture.wait();
        std::cerr << "Timed out waiting for decoded frames\n";
        return false;
    }
    if (!capture.errorString().isEmpty()) {
        std::cerr << capture.errorString().toStdString() << '\n';
        return false;
    }
    const double fps = last > first ? (frames - 1) * 1e9 / (last - first) : 0;
    std::cout << mode.id().toStdString() << "  " << frames << " frames, " << fps
              << " fps, " << late << " intervals above 1.5 frame periods\n";
    return dimensionsMatch && fps >= mode.fps * 0.9 && fps <= mode.fps * 1.1;
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (argc != 2) {
        std::cerr << "Usage: meet-se2-capture-check /dev/videoN\n";
        return 2;
    }
    const auto port = V4l2Backend::meetSe2UsbPort(argv[1]);
    const auto path = port.empty() ? std::string{} : V4l2Backend::findObsbotDevice(port);
    if (path.empty()) {
        std::cerr << "No accessible Meet SE 2 capture node on the requested port\n";
        return 1;
    }
    const auto address = QString::fromStdString(V4l2Backend::meetSe2UsbAddress(path));
    for (const auto &mode : MeetSe2Preview::modes) {
        if (!checkMode(QString::fromStdString(path), address, mode))
            return 1;
    }
    return 0;
}
