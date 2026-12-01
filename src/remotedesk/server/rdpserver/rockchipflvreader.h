#pragma once

#include <QByteArray>
#include <QtEndian>
#include <functional>

// The local FFmpeg helper produces a video-only FLV stream. Each video tag
// includes the exact length and timestamp of one encoder output packet.
class RockchipFlvReader final
{
public:
    using Receiver = std::function<void(const QByteArray&, bool, quint32)>;

    bool feed(const QByteArray& bytes, const Receiver& receive)
    {
        buffer_ += bytes;
        if (!headerRead_) {
            // Our FFmpeg writes a nine-byte header and PreviousTagSize0.
            if (buffer_.size() < 13) return true;
            if (!buffer_.startsWith(QByteArray("FLV\x01\x01\0\0\0\x09\0\0\0\0", 13)))
                return false;
            buffer_.remove(0, 13);
            headerRead_ = true;
        }
        while (buffer_.size() >= 11) {
            const auto* p = reinterpret_cast<const quint8*>(buffer_.constData());
            const int size = be24(p + 1);
            if (size > 8 * 1024 * 1024) return false;
            if (buffer_.size() < 11 + size + 4) break;
            if (qFromBigEndian<quint32>(p + 11 + size) != quint32(11 + size)) return false;
            const quint32 timestamp = be24(p + 4) | (quint32(p[7]) << 24);
            const int type = p[0];
            QByteArray tag = buffer_.mid(11, size);
            buffer_.remove(0, 11 + size + 4);
            if (type == 9 && !video(tag, timestamp, receive)) return false;
        }
        return true;
    }

private:
    static int be24(const quint8* p)
    {
        return (int(p[0]) << 16) | (int(p[1]) << 8) | p[2];
    }

    bool video(const QByteArray& tag, quint32 timestamp, const Receiver& receive)
    {
        const auto* p = reinterpret_cast<const quint8*>(tag.constData());
        if (tag.size() < 5 || (p[0] & 15) != 7) return false;
        if (p[1] == 2) return true; // AVC end of sequence
        if (p[1] == 0) {
            // AVCDecoderConfigurationRecord. FFmpeg uses four-byte NAL lengths.
            if (tag.size() < 11 || p[5] != 1 || (p[9] & 3) != 3) return false;
            QByteArray sets;
            int pos = 11;
            for (int group = 0; group < 2; ++group) {
                if (group && pos == tag.size()) return false;
                const int count = group ? p[pos++] : p[10] & 31;
                if (!count) return false;
                for (int n = 0; n < count; ++n) {
                    if (tag.size() - pos < 2) return false;
                    const int len = qFromBigEndian<quint16>(p + pos);
                    pos += 2;
                    if (!len || len > tag.size() - pos) return false;
                    sets.append("\0\0\0\1",4).append(tag.constData() + pos,len);
                    pos += len;
                }
            }
            parameterSets_ = sets;
            return true;
        }
        if (p[1] != 1 || parameterSets_.isEmpty() || be24(p+2) != 0) return false;
        const bool key = (p[0] >> 4) == 1;
        QByteArray unit;
        unit.reserve(tag.size() + (key ? parameterSets_.size() : 0));
        if (key) unit.append(parameterSets_);
        int pos = 5;
        while (pos < tag.size()) {
            if (tag.size() - pos < 4) return false;
            const quint32 size = qFromBigEndian<quint32>(p+pos);
            pos += 4;
            if (!size || size > quint32(tag.size() - pos)) return false;
            const int nalType = p[pos] & 31;
            // Parameter sets in the first key packet may repeat its sequence header.
            if (!key || (nalType != 7 && nalType != 8))
                unit.append("\0\0\0\1",4).append(tag.constData()+pos, int(size));
            pos += int(size);
        }
        if (unit.isEmpty()) return false;
        receive(unit, key, timestamp);
        return true;
    }

    QByteArray buffer_, parameterSets_;
    bool headerRead_ = false;
};
