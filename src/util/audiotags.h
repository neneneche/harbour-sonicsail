#pragma once

#include <QByteArray>
#include <QString>

namespace AudioTags {

struct Metadata {
    QString title;
    QString artist;
    QString albumArtist;
    QString album;
    QString genre;
    QString date;
    QString comment;
    int trackNumber = 0;
    QByteArray jpeg;
};

enum class Result { Written, Unsupported, Failed };
Result write(const QString &path, const Metadata &tags);

}
