#ifndef MEETSE2PREVIEW_H
#define MEETSE2PREVIEW_H

#include <QImage>
#include <QMutex>
#include <QThread>

class MeetSe2Preview : public QThread
{
public:
    explicit MeetSe2Preview(QString videoDevicePath, QString usbAddress);

    QImage takeFrame();
    // Read only after the thread has finished.
    QString errorString() const { return m_error; }

protected:
    void run() override;

private:
    QString capture();

    QString m_videoDevicePath;
    QString m_usbAddress;
    QMutex m_frameMutex;
    QImage m_latestFrame;
    QString m_error;
};

#endif
