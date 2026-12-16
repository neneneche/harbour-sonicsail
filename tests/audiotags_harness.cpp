#include "../src/util/audiotags.h"

#include <QFile>
#include <QTextStream>

int main(int argc, char **argv)
{
    if (argc != 3)
        return 2;
    QFile cover(QString::fromLocal8Bit(argv[2]));
    if (!cover.open(QIODevice::ReadOnly))
        return 2;
    AudioTags::Metadata tags;
    tags.title = QString::fromUtf8("Sail \xc3\xa4");
    tags.artist = QStringLiteral("Test artist");
    tags.albumArtist = QStringLiteral("Test album artist");
    tags.album = QStringLiteral("Test album");
    tags.genre = QStringLiteral("Test genre");
    tags.date = QStringLiteral("2026-01-02");
    tags.comment = QStringLiteral("https://soundcloud.com/example/track");
    tags.trackNumber = 7;
    tags.jpeg = cover.readAll();
    const auto result = AudioTags::write(QString::fromLocal8Bit(argv[1]), tags);
    if (result == AudioTags::Result::Written)
        return 0;
    QTextStream(stderr) << (result == AudioTags::Result::Unsupported ? "Unsupported audio\n" : "Tag write failed\n");
    return 1;
}
