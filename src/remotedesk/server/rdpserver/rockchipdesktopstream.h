#pragma once

#include "rockchipflvreader.h"
#include <QByteArray>
#include <QDebug>
#include <QElapsedTimer>
#include <QLocalSocket>
#include <functional>

// Receives Annex B access units from a socket-activated capture of HDMI scanout.
// The normal encoder remains available while the capture starts or reconnects.
class RockchipDesktopStream final
{
public:
    // The return value is the accepted outgoing timestamp, including any
    // adjustment made at handover from the native encoder.
    using Receiver = std::function<qint64(const QByteArray&, bool, qint64)>;
    explicit RockchipDesktopStream(Receiver receiver) : receiver_(std::move(receiver))
    {
        clock_.start();
        socket_.setReadBufferSize(4 * 1024 * 1024);
        QObject::connect(&socket_, &QLocalSocket::connected, &socket_, [this] {
            socket_.write(profile_);
        });
        QObject::connect(&socket_, &QLocalSocket::disconnected, &socket_, [this] {
            live_ = false;
            reader_ = {};
        });
        QObject::connect(&socket_, &QLocalSocket::readyRead, &socket_, [this] { readFrames(); });
    }
    ~RockchipDesktopStream() { QObject::disconnect(&socket_, nullptr, &socket_, nullptr); }

    void stop()
    {
        live_ = false;
        socket_.abort();
        reader_ = {};
        profile_.clear();
    }
    bool live() const { return live_ && clock_.elapsed() - lastFrame_ < 1800; }
    void configure(int sourceWidth, int sourceHeight, int w, int h, int fps, int bitrate, qint64 lastTimestamp)
    {
        const QByteArray next = "FLV2 " + QByteArray::number(sourceWidth) + ' ' +
                                QByteArray::number(sourceHeight) + ' ' + QByteArray::number(w) + ' ' + QByteArray::number(h) + ' ' +
                                QByteArray::number(fps) + ' ' + QByteArray::number(bitrate) + '\n';
        const qint64 now = clock_.elapsed();
        if (profile_ != next) {
            stop();
            profile_ = next;
            retryAt_ = 0;
            retryDelayMs_ = 3000;
        }
        if (socket_.state() != QLocalSocket::UnconnectedState && now - lastFrame_ > 3500) {
            socket_.abort();
            live_ = false;
        }
        if (socket_.state() == QLocalSocket::UnconnectedState && now >= retryAt_) {
            reader_ = {};
            origin_ = lastTimestamp + 1 - now;
            lastFrame_ = now;
            retryAt_ = now + retryDelayMs_;
            retryDelayMs_ = qMin(60000, 2 * retryDelayMs_);
            socket_.connectToServer(QString::fromLocal8Bit(qgetenv("QTRD_RK_CAPTURE_SOCKET")));
        }
    }

private:
    void readFrames()
    {
        if (!reader_.feed(socket_.readAll(), [this](const QByteArray& unit, bool key, quint32 ts) {
            if (!live_ && !key) return;
            const qint64 now = clock_.elapsed();
            if (!live_) {
                qInfo() << "Rockchip HDMI capture active (KMS/RGA/MPP), profile" << profile_.trimmed();
                frameTime_ = origin_ + now;
            } else {
                // FLV milliseconds wrap after about 50 days of continuous capture.
                const quint32 delta = ts - lastSourceTime_;
                if (delta < 0x80000000u)
                    frameTime_ += delta;
                else
                    frameTime_ += qMax<qint64>(1, now - lastFrame_);
            }
            retryDelayMs_ = 3000;
            lastSourceTime_ = ts;
            lastFrame_ = now;
            live_ = true;
            frameTime_ = receiver_(unit, key, frameTime_);
        })) {
            qWarning() << "Invalid framed Rockchip capture stream";
            socket_.abort();
        }
    }

    Receiver receiver_;
    QLocalSocket socket_;
    QElapsedTimer clock_;
    QByteArray profile_;
    RockchipFlvReader reader_;
    qint64 frameTime_ = 0;
    quint32 lastSourceTime_ = 0;
    qint64 origin_ = 0, retryAt_ = 0, lastFrame_ = 0;
    int retryDelayMs_ = 3000;
    bool live_ = false;
};
