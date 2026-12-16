#include "../src/util/hlssegments.h"

#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

int main(int argc, char **argv)
{
    if (argc != 3)
        return 2;
    QFile playlist(QString::fromLocal8Bit(argv[1]));
    if (!playlist.open(QIODevice::ReadOnly))
        return 2;
    const auto order = HlsSegments::downloadOrder(QString::fromUtf8(playlist.readAll()),
            QUrl::fromLocalFile(QFileInfo(playlist).absoluteFilePath()));
    QSaveFile out(QString::fromLocal8Bit(argv[2]));
    if (order.isEmpty() || !out.open(QIODevice::WriteOnly))
        return 1;
    for (const QUrl &url : order) {
        QFile segment(url.toLocalFile());
        if (!segment.open(QIODevice::ReadOnly))
            return 1;
        const QByteArray bytes = segment.readAll();
        if (bytes.isEmpty() || out.write(bytes) != bytes.size())
            return 1;
    }
    return out.commit() ? 0 : 1;
}
