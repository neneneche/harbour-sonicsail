#include "audiotags.h"

#include <QFile>
#include <QSaveFile>
#include <QSet>
#include <QVector>
#include <QtEndian>
#include <limits>

namespace AudioTags {
namespace {

quint32 be32(const QByteArray &bytes, int offset = 0)
{
    return qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(bytes.constData() + offset));
}

QByteArray number(quint32 value)
{
    QByteArray bytes(4, '\0');
    qToBigEndian(value, reinterpret_cast<uchar *>(bytes.data()));
    return bytes;
}

QByteArray atom(const QByteArray &type, const QByteArray &body)
{
    return number(body.size() + 8) + type + body;
}

struct Box {
    qint64 pos;
    qint64 size;
    int header;
    QByteArray type;
};

bool readBox(QIODevice &input, qint64 end, Box &box)
{
    box.pos = input.pos();
    if (end - box.pos < 8)
        return false;
    const QByteArray head = input.read(8);
    if (head.size() != 8)
        return false;
    quint64 size = be32(head);
    box.header = 8;
    if (size == 1) {
        const QByteArray extended = input.read(8);
        if (extended.size() != 8)
            return false;
        size = qFromBigEndian<quint64>(reinterpret_cast<const uchar *>(extended.constData()));
        box.header = 16;
    } else if (size == 0) {
        size = end - box.pos;
    }
    if (size < quint64(box.header) || size > quint64(end - box.pos))
        return false;
    box.size = qint64(size);
    box.type = head.mid(4, 4);
    return true;
}

bool copyBytes(QFile &input, QSaveFile &output, qint64 size)
{
    while (size > 0) {
        const QByteArray block = input.read(qMin(size, qint64(256 * 1024)));
        if (block.isEmpty() || output.write(block) != block.size())
            return false;
        size -= block.size();
    }
    return true;
}

QByteArray mp4Items(const Metadata &tags)
{
    QByteArray items;
    const auto item = [&items](const char *name, int kind, const QByteArray &data) {
        if (!data.isEmpty())
            items += atom(name, atom("data", number(kind) + number(0) + data));
    };
    item("\251nam", 1, tags.title.toUtf8());
    item("\251ART", 1, tags.artist.toUtf8());
    item("aART", 1, tags.albumArtist.toUtf8());
    item("\251alb", 1, tags.album.toUtf8());
    item("\251gen", 1, tags.genre.toUtf8());
    item("\251day", 1, tags.date.toUtf8());
    item("\251cmt", 1, tags.comment.toUtf8());
    if (tags.trackNumber > 0 && tags.trackNumber <= 65535)
        item("trkn", 0, number(tags.trackNumber) + number(0));
    item("covr", 13, tags.jpeg);
    return items;
}

// Replace the written keys only; preserve other items and user data.
bool updateContainer(QIODevice &input, qint64 end, const QByteArray &childType,
                     const QByteArray &replacement, QByteArray &body)
{
    bool replaced = false;
    while (input.pos() < end) {
        Box box;
        if (!readBox(input, end, box))
            return false;
        if (box.type == childType) {
            if (replaced)
                return false;
            body += replacement;
            replaced = true;
        } else {
            if (!input.seek(box.pos))
                return false;
            QByteArray bytes = input.read(box.size);
            if (bytes.size() != box.size)
                return false;
            if (be32(bytes) == 0)
                bytes.replace(0, 4, number(bytes.size()));
            body += bytes;
        }
        if (!input.seek(box.pos + box.size))
            return false;
    }
    if (!replaced)
        body += replacement;
    return true;
}

bool findChild(QIODevice &input, qint64 begin, qint64 end, const QByteArray &type, Box &child)
{
    child.size = 0;
    if (begin > end || !input.seek(begin))
        return false;
    while (input.pos() < end) {
        Box box;
        if (!readBox(input, end, box))
            return false;
        if (box.type == type) {
            if (child.size)
                return false;
            child = box;
        }
        if (!input.seek(box.pos + box.size))
            return false;
    }
    return true;
}

bool movie(QFile &input, const Box &moov, const Metadata &tags, QByteArray &result)
{
    Box udta, meta, ilst, handler;
    const qint64 begin = moov.pos + moov.header;
    const qint64 end = moov.pos + moov.size;
    if (!findChild(input, begin, end, "udta", udta))
        return false;
    if (udta.size && !findChild(input, udta.pos + udta.header, udta.pos + udta.size, "meta", meta))
        return false;
    if (!udta.size)
        meta.size = 0;
    QByteArray metaBody = number(0);
    QByteArray items = mp4Items(tags);
    if (meta.size) {
        const qint64 start = meta.pos + meta.header + 4;
        const qint64 stop = meta.pos + meta.size;
        if (!findChild(input, start, stop, "hdlr", handler)
                || !findChild(input, start, stop, "ilst", ilst)
                || !handler.size || handler.size < handler.header + 12
                || !input.seek(handler.pos + handler.header + 8)
                || input.read(4) != "mdir")
            return false;
        if (ilst.size) {
            const QSet<QByteArray> written = {"\251nam", "\251ART", "aART", "\251alb", "\251gen",
                                             "\251day", "trkn", "\251cmt", "covr"};
            if (!input.seek(ilst.pos + ilst.header))
                return false;
            while (input.pos() < ilst.pos + ilst.size) {
                Box box;
                if (!readBox(input, ilst.pos + ilst.size, box))
                    return false;
                if (!written.contains(box.type)) {
                    const QByteArray body = input.read(box.size - box.header);
                    if (body.size() != box.size - box.header)
                        return false;
                    items += atom(box.type, body);
                }
                if (!input.seek(box.pos + box.size))
                    return false;
            }
        }
        if (!input.seek(start) || !updateContainer(input, stop, "ilst", atom("ilst", items), metaBody))
            return false;
    } else {
        metaBody += atom("hdlr", number(0) + number(0) + "mdir" + "appl" + QByteArray(9, '\0'));
        metaBody += atom("ilst", items);
    }
    const QByteArray newMeta = atom("meta", metaBody);
    QByteArray userData;
    if (udta.size) {
        if (!input.seek(udta.pos + udta.header)
                || !updateContainer(input, udta.pos + udta.size, "meta", newMeta, userData))
            return false;
    } else {
        userData = newMeta;
    }
    QByteArray movieBody;
    if (!input.seek(begin) || !updateContainer(input, end, "udta", atom("udta", userData), movieBody))
        return false;
    result = atom("moov", movieBody);
    return true;
}

bool relativeFragment(QFile &input, const Box &moof)
{
    const qint64 end = moof.pos + moof.size;
    if (!input.seek(moof.pos + moof.header))
        return false;
    while (input.pos() < end) {
        Box box;
        if (!readBox(input, end, box))
            return false;
        if (box.type == "traf") {
            Box tfhd, auxiliaryOffsets;
            const qint64 begin = box.pos + box.header;
            const qint64 stop = box.pos + box.size;
            if (!findChild(input, begin, stop, "tfhd", tfhd) || tfhd.size < tfhd.header + 8
                    || !findChild(input, begin, stop, "saio", auxiliaryOffsets) || auxiliaryOffsets.size
                    || !input.seek(tfhd.pos + tfhd.header))
                return false;
            const QByteArray flags = input.read(4);
            if (flags.size() != 4 || (be32(flags) & 1)) // no absolute base_data_offset
                return false;
        }
        if (!input.seek(box.pos + box.size))
            return false;
    }
    return true;
}

Result mp4(QFile &input, const Metadata &tags)
{
    Box moov = {};
    QVector<Box> boxes;
    bool fragmented = false;
    bool media = false;
    if (!input.seek(0))
        return Result::Failed;
    while (input.pos() < input.size()) {
        Box box;
        if (!readBox(input, input.size(), box))
            return Result::Failed;
        if (box.type == "moov") {
            if (moov.size || box.size > 64 * 1024 * 1024)
                return Result::Failed;
            moov = box;
        } else if (box.type == "moof") {
            fragmented = true;
        } else if (box.type == "mdat") {
            media = true;
        }
        boxes.append(box);
        if (!input.seek(box.pos + box.size))
            return Result::Failed;
    }
    if (!moov.size || !media)
        return Result::Unsupported;
    if (fragmented) {
        // HLS indexes and fragment data offsets are relative; move them all together.
        for (const Box &box : boxes) {
            if (box.pos < moov.pos && box.type != "ftyp" && box.type != "free")
                return Result::Unsupported;
            if (box.pos > moov.pos && box.type != "styp" && box.type != "sidx"
                    && box.type != "moof" && box.type != "mdat" && box.type != "free")
                return Result::Unsupported;
            if (box.type == "moof" && !relativeFragment(input, box))
                return Result::Unsupported;
        }
        Box track;
        // Only empty sample tables may be shifted without adjusting chunk offsets.
        qint64 pos = moov.pos + moov.header;
        const qint64 end = moov.pos + moov.size;
        while (pos < end) {
            if (!input.seek(pos) || !readBox(input, end, track))
                return Result::Failed;
            pos += track.size;
            if (track.type != "trak")
                continue;
            Box table = track;
            for (const QByteArray &type : {QByteArray("mdia"), QByteArray("minf"), QByteArray("stbl")}) {
                Box child;
                if (!findChild(input, table.pos + table.header, table.pos + table.size, type, child)
                        || !child.size)
                    return Result::Unsupported;
                table = child;
            }
            for (const QByteArray &type : {QByteArray("stco"), QByteArray("co64")}) {
                Box offsets;
                if (!findChild(input, table.pos + table.header, table.pos + table.size, type, offsets)
                        || (offsets.size && (offsets.size != offsets.header + 8
                        || !input.seek(offsets.pos + offsets.header + 4) || input.read(4) != number(0))))
                    return Result::Unsupported;
            }
        }
    }
    QByteArray taggedMovie;
    if (!movie(input, moov, tags, taggedMovie))
        return Result::Failed;
    QSaveFile output(input.fileName());
    if (!output.open(QIODevice::WriteOnly))
        return Result::Failed;
    for (const Box &box : boxes) {
        if (box.type == "moov" && (fragmented || box.pos + box.size == input.size())) {
            if (output.write(taggedMovie) != taggedMovie.size())
                return Result::Failed;
        } else if (box.type == "moov") {
            // Leave all media bytes at their old positions (including stco/co64 targets).
            if (!input.seek(box.pos))
                return Result::Failed;
            QByteArray header = input.read(box.header);
            header.replace(4, 4, "free");
            if (output.write(header) != header.size() || !copyBytes(input, output, box.size - box.header))
                return Result::Failed;
        } else {
            if (!input.seek(box.pos))
                return Result::Failed;
            if (!fragmented && box.pos > moov.pos && box.pos + box.size == input.size()) {
                const QByteArray size = input.peek(4);
                if (size == number(0)) {
                    if (box.size > std::numeric_limits<quint32>::max() || !input.seek(box.pos + 4)
                            || output.write(number(quint32(box.size))) != 4
                            || !copyBytes(input, output, box.size - 4))
                        return Result::Failed;
                    continue;
                }
            }
            if (!copyBytes(input, output, box.size))
                return Result::Failed;
        }
    }
    if (!fragmented && moov.pos + moov.size != input.size()
            && output.write(taggedMovie) != taggedMovie.size())
        return Result::Failed;
    return output.commit() ? Result::Written : Result::Failed;
}

QByteArray synchsafe(quint32 size)
{
    return number(((size & 0x0fe00000) << 3) | ((size & 0x001fc000) << 2)
                  | ((size & 0x00003f80) << 1) | (size & 0x7f));
}

bool mpegLayerThree(const QByteArray &header)
{
    if (header.size() < 4)
        return false;
    const quint32 bits = be32(header);
    return (bits & 0xffe00000) == 0xffe00000 && ((bits >> 19) & 3) != 1
            && ((bits >> 17) & 3) == 1 && ((bits >> 12) & 15) != 15 && ((bits >> 10) & 3) != 3;
}

Result mp3(QFile &input, const Metadata &tags)
{
    const QByteArray head = input.peek(10);
    qint64 audio = 0;
    if (head.startsWith("ID3")) {
        if (head.size() != 10 || head.at(3) < 2 || head.at(3) > 4 || (be32(head, 6) & 0x80808080))
            return Result::Failed;
        audio = 10;
        quint32 tagSize = 0;
        for (int i = 6; i < 10; ++i)
            tagSize = (tagSize << 7) | uchar(head.at(i));
        audio += tagSize;
        if (head.at(3) == 4 && (head.at(5) & 0x10))
            audio += 10;
    }
    if (audio > input.size() || !input.seek(audio) || !mpegLayerThree(input.peek(4)))
        return Result::Unsupported;
    QByteArray frames;
    const auto frame = [&frames](const char *name, const QByteArray &body) {
        frames += QByteArray(name) + synchsafe(body.size()) + QByteArray(2, '\0') + body;
    };
    const auto text = [&frame](const char *name, const QString &value) {
        if (!value.isEmpty())
            frame(name, QByteArray(1, '\3') + value.toUtf8());
    };
    text("TIT2", tags.title);
    text("TPE1", tags.artist);
    text("TPE2", tags.albumArtist);
    text("TALB", tags.album);
    text("TCON", tags.genre);
    text("TDRC", tags.date);
    if (tags.trackNumber > 0)
        text("TRCK", QString::number(tags.trackNumber));
    if (!tags.comment.isEmpty())
        frame("COMM", QByteArray("\3eng\0", 5) + tags.comment.toUtf8());
    if (!tags.jpeg.isEmpty())
        frame("APIC", QByteArray("\3image/jpeg\0\3\0", 14) + tags.jpeg);
    const QByteArray tag = QByteArray("ID3\4\0\0", 6) + synchsafe(frames.size()) + frames;
    QSaveFile output(input.fileName());
    if (!output.open(QIODevice::WriteOnly) || output.write(tag) != tag.size()
            || !copyBytes(input, output, input.size() - audio))
        return Result::Failed;
    return output.commit() ? Result::Written : Result::Failed;
}

}

Result write(const QString &path, const Metadata &tags)
{
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly))
        return Result::Failed;
    const QByteArray head = input.peek(8);
    const QByteArray type = head.mid(4, 4);
    if (type == "ftyp" || type == "styp" || type == "moov" || type == "mdat" || type == "free")
        return mp4(input, tags);
    return mp3(input, tags);
}

}
