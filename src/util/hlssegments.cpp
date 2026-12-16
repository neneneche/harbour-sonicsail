#include "hlssegments.h"

#include <QRegularExpression>
#include <QStringList>

namespace HlsSegments {

QList<QUrl> downloadOrder(const QString &playlist, const QUrl &base)
{
    const QRegularExpression mapUri(QStringLiteral("(?:^|,)URI=\"([^\"]+)\"(?:,|$)"));
    QList<QUrl> segments;
    QUrl initialization;
    for (const QString &line : playlist.split(QLatin1Char('\n'))) {
        const QString entry = line.trimmed();
        if (entry.startsWith(QLatin1String("#EXT-X-MAP:"))) {
            const auto match = mapUri.match(entry.mid(11));
            const QUrl init = base.resolved(QUrl(match.captured(1)));
            if (!match.hasMatch() || !init.isValid() || entry.contains(QLatin1String("BYTERANGE="))
                    || (!initialization.isEmpty() && initialization != init)
                    || (initialization.isEmpty() && !segments.isEmpty()))
                return {};
            if (initialization.isEmpty()) {
                initialization = init;
                segments.append(init);
            }
        } else if (entry.startsWith(QLatin1String("#EXT-X-BYTERANGE:"))) {
            return {};
        } else if (!entry.isEmpty() && !entry.startsWith(QLatin1Char('#'))) {
            const QUrl segment = base.resolved(QUrl(entry));
            if (!segment.isValid())
                return {};
            segments.append(segment);
        }
    }
    return segments.size() > (initialization.isEmpty() ? 0 : 1) ? segments : QList<QUrl>();
}

}
