#pragma once

#include <QList>
#include <QString>
#include <QUrl>

namespace HlsSegments {

// A single full init segment, when present, precedes all media segments.
QList<QUrl> downloadOrder(const QString &playlist, const QUrl &base);

}
