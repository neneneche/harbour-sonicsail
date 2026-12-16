#include "downloadmanager.h"
#include "hlssegments.h"
#include "../api/apiclient.h"

#include <QStandardPaths>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QRegularExpression>
#include <QDate>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QEventLoop>
#include <QTimer>
#include <QDebug>
#include <QJsonDocument>
#include <QJsonObject>

DownloadManager::DownloadManager(ApiClient *api, QObject *parent)
    : QObject(parent)
    , m_api(api)
{
    connect(m_api, &ApiClient::success, this, &DownloadManager::onApiSuccess);
    connect(m_api, &ApiClient::failed, this, &DownloadManager::onApiFailed);
}

QString DownloadManager::musicDir() const
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
    const QString dir = base + QStringLiteral("/Soundsail");
    QDir().mkpath(dir);
    return dir;
}

void DownloadManager::setStatus(const QString &s)
{
    if (m_status == s)
        return;
    m_status = s;
    emit statusMessageChanged();
}

void DownloadManager::setBusy(bool b)
{
    if (m_busy == b)
        return;
    m_busy = b;
    emit busyChanged();
}

void DownloadManager::downloadTrack(const QVariantMap &track, bool saveToMusic)
{
    QString title = track.value(QStringLiteral("title")).toString();
    QString artist = track.value(QStringLiteral("username")).toString();
    if (artist.isEmpty())
        artist = track.value(QStringLiteral("user")).toMap().value(QStringLiteral("username")).toString();
    if (title.isEmpty())
        title = QStringLiteral("track");

    QString safe = (artist + QStringLiteral(" - ") + title);
    safe.replace(QLatin1Char('/'), QLatin1Char('-'));
    safe.replace(QLatin1Char('\\'), QLatin1Char('-'));
    safe.replace(QLatin1Char(':'), QLatin1Char('-'));
    safe = safe.left(120);

    QString urn = track.value(QStringLiteral("urn")).toString();
    QString id = track.value(QStringLiteral("id")).toString();
    if (id.isEmpty() || id == QLatin1String("0")) {
        const int c = urn.lastIndexOf(QLatin1Char(':'));
        if (c >= 0)
            id = urn.mid(c + 1);
    }
    if (id.isEmpty()) {
        emit failed(tr("No track id"));
        return;
    }
    // manual download: allow re-download
    m_doneIds.remove(id);
    enqueue({id, safe, saveToMusic, track});
}

void DownloadManager::autoDownload(const QVariantMap &track, bool saveToMusic)
{
    QString urn = track.value(QStringLiteral("urn")).toString();
    QString id = track.value(QStringLiteral("id")).toString();
    if (id.isEmpty() || id == QLatin1String("0")) {
        const int c = urn.lastIndexOf(QLatin1Char(':'));
        if (c >= 0)
            id = urn.mid(c + 1);
    }
    if (id.isEmpty() || m_doneIds.contains(id) || m_activeIds.contains(id))
        return;

    QString title = track.value(QStringLiteral("title")).toString();
    QString artist = track.value(QStringLiteral("username")).toString();
    if (artist.isEmpty())
        artist = track.value(QStringLiteral("user")).toMap().value(QStringLiteral("username")).toString();
    if (title.isEmpty())
        title = QStringLiteral("track");
    QString safe = (artist + QStringLiteral(" - ") + title);
    safe.replace(QLatin1Char('/'), QLatin1Char('-'));
    safe.replace(QLatin1Char('\\'), QLatin1Char('-'));
    safe.replace(QLatin1Char(':'), QLatin1Char('-'));
    safe = safe.left(120);

    enqueue({id, safe, saveToMusic, track});
}

void DownloadManager::enqueue(const Job &job)
{
    m_queue.append(job);
    if (!m_busy)
        processNext();
}

void DownloadManager::processNext()
{
    if (m_busy || m_queue.isEmpty()) {
        if (!m_busy)
            setStatus(QString());
        return;
    }
    const Job job = m_queue.takeFirst();
    if (m_doneIds.contains(job.id) || m_activeIds.contains(job.id)) {
        processNext();
        return;
    }
    m_activeIds.insert(job.id);
    m_currentId = job.id;
    m_track = job.track;
    resolveAndDownload(job.id, job.baseName, job.toMusic);
}

void DownloadManager::finishJob(bool ok, const QString &message)
{
    if (!m_currentId.isEmpty()) {
        m_activeIds.remove(m_currentId);
        if (ok)
            m_doneIds.insert(m_currentId);
        m_currentId.clear();
    }
    setBusy(false);
    if (!ok) {
        setStatus(message);
        emit failed(message);
    }
    // next in queue
    processNext();
}

void DownloadManager::resolveAndDownload(const QString &trackId, const QString &baseName, bool toMusic)
{
    m_baseName = baseName;
    m_toMusic = toMusic;
    m_candidates.clear();
    m_candIndex = -1;
    setBusy(true);
    setStatus(tr("Fetching stream…"));
    m_api->get(QStringLiteral("/tracks/%1").arg(trackId), QVariantMap(),
               QStringLiteral("dl-track"));
}

void DownloadManager::onApiSuccess(const QString &tag, const QVariantMap &data)
{
    if (tag == QLatin1String("dl-track")) {
        collectTags(data);
        const QVariantList trans = data.value(QStringLiteral("media")).toMap()
                .value(QStringLiteral("transcodings")).toList();
        for (const QVariant &tv : trans) {
            const QVariantMap t = tv.toMap();
            const QString url = t.value(QStringLiteral("url")).toString();
            const QString preset = t.value(QStringLiteral("preset")).toString();
            const QString protocol = t.value(QStringLiteral("format")).toMap()
                    .value(QStringLiteral("protocol")).toString();
            if (url.isEmpty() || preset.contains(QLatin1String("ctr")) || preset.contains(QLatin1String("cbc")))
                continue;
            const bool progressive = protocol == QLatin1String("progressive")
                    || protocol == QLatin1String("http")
                    || url.contains(QLatin1String("/stream/progressive"));
            // include HLS (SoundCloud is HLS-only for many tracks)
            if (progressive && preset.contains(QLatin1String("mp3")))
                m_candidates.prepend(url);
            else if (progressive)
                m_candidates.append(url);
            else if (preset.contains(QLatin1String("abr")))
                m_candidates.append(url); // last
            else
                m_candidates.append(url);
        }
        if (m_candidates.isEmpty()) {
            finishJob(false, tr("No downloadable stream"));
            return;
        }
        m_candIndex = 0;
        setStatus(tr("Resolving…"));
        m_api->get(m_candidates.at(0), QVariantMap(), QStringLiteral("dl-media"));
        return;
    }

    if (tag == QLatin1String("dl-media")) {
        const QString realUrl = data.value(QStringLiteral("url")).toString();
        if (realUrl.isEmpty()) {
            if (m_candIndex + 1 < m_candidates.size()) {
                ++m_candIndex;
                m_api->get(m_candidates.at(m_candIndex), QVariantMap(), QStringLiteral("dl-media"));
                return;
            }
            finishJob(false, tr("Could not resolve download URL"));
            return;
        }
        startDownload(QUrl(realUrl), m_baseName, m_toMusic);
    }
}

void DownloadManager::onApiFailed(const QString &tag, int status, const QString &message)
{
    if (!tag.startsWith(QLatin1String("dl-")))
        return;
    Q_UNUSED(status)
    if (tag == QLatin1String("dl-media") && m_candIndex + 1 < m_candidates.size()) {
        ++m_candIndex;
        m_api->get(m_candidates.at(m_candIndex), QVariantMap(), QStringLiteral("dl-media"));
        return;
    }
    finishJob(false, message.isEmpty() ? tr("Download failed") : message);
}

void DownloadManager::startDownload(const QUrl &url, const QString &baseName, bool toMusic)
{
    setStatus(tr("Downloading…"));

    QString dir = toMusic ? musicDir()
                          : QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                            + QStringLiteral("/streams");
    QDir().mkpath(dir);

    const QString s = url.toString();
    // HLS playlist: download and concatenate AAC/TS segments into one file
    if (s.contains(QLatin1String(".m3u8")) || s.contains(QLatin1String("playlist"))) {
        downloadHls(url, dir + QLatin1Char('/') + baseName + QStringLiteral(".m4a"));
        return;
    }

    const QString ext = s.contains(QLatin1String(".m4a")) || s.contains(QLatin1String("aac"))
            ? QStringLiteral(".m4a") : QStringLiteral(".mp3");
    const QString path = dir + QLatin1Char('/') + baseName + ext;

    QNetworkAccessManager nam;
    QNetworkRequest req(url);
    req.setRawHeader("User-Agent",
                     "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
                     "(KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36");
    req.setRawHeader("Referer", "https://soundcloud.com/");
    req.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);

    QNetworkReply *reply = nam.get(req);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timer.start(120000);
    loop.exec();

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (!reply->isFinished() || reply->error() != QNetworkReply::NoError || status < 200 || status >= 300) {
        reply->deleteLater();
        finishJob(false, tr("Download failed (%1)").arg(status));
        return;
    }

    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        reply->deleteLater();
        finishJob(false, tr("Cannot write %1").arg(path));
        return;
    }
    const QByteArray bytes = reply->readAll();
    reply->deleteLater();
    if (bytes.isEmpty() || f.write(bytes) != bytes.size() || !f.commit()) {
        finishJob(false, tr("Could not save download"));
        return;
    }
    finishDownload(path);
}

void DownloadManager::downloadHls(const QUrl &playlistUrl, const QString &outPath)
{
    QNetworkAccessManager nam;
    QNetworkRequest req(playlistUrl);
    req.setRawHeader("User-Agent",
                     "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
                     "(KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36");
    req.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);

    QNetworkReply *reply = nam.get(req);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timer.start(60000);
    loop.exec();

    if (!reply->isFinished() || reply->error() != QNetworkReply::NoError) {
        reply->deleteLater();
        finishJob(false, tr("HLS playlist failed"));
        return;
    }
    const QUrl playlistBase = reply->url();
    const QString playlist = QString::fromUtf8(reply->readAll());
    reply->deleteLater();

    const QList<QUrl> segments = HlsSegments::downloadOrder(playlist, playlistBase);
    if (segments.isEmpty()) {
        finishJob(false, tr("No supported HLS segments"));
        return;
    }

    QSaveFile out(outPath);
    if (!out.open(QIODevice::WriteOnly)) {
        finishJob(false, tr("Cannot write %1").arg(outPath));
        return;
    }

    int i = 0;
    for (const QUrl &segment : segments) {
        setStatus(tr("Downloading… %1%").arg(100 * i / segments.size()));
        QNetworkRequest sreq(segment);
        sreq.setRawHeader("User-Agent",
                          "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36");
        sreq.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);
        QNetworkReply *sr = nam.get(sreq);
        QEventLoop el;
        QTimer t2;
        t2.setSingleShot(true);
        connect(&t2, &QTimer::timeout, &el, &QEventLoop::quit);
        connect(sr, &QNetworkReply::finished, &el, &QEventLoop::quit);
        t2.start(30000);
        el.exec();
        const bool ok = sr->isFinished() && sr->error() == QNetworkReply::NoError;
        const QByteArray bytes = sr->readAll();
        sr->deleteLater();
        if (!ok || bytes.isEmpty() || out.write(bytes) != bytes.size()) {
            finishJob(false, tr("Could not save HLS segment"));
            return;
        }
        ++i;
    }
    if (!out.commit()) {
        finishJob(false, tr("Could not save download"));
        return;
    }
    finishDownload(outPath);
}

void DownloadManager::collectTags(const QVariantMap &data)
{
    const QVariantMap publisher = data.value(QStringLiteral("publisher_metadata")).toMap();
    m_tags = AudioTags::Metadata();
    m_tags.title = data.value(QStringLiteral("title"), m_track.value(QStringLiteral("title"))).toString();
    m_tags.artist = publisher.value(QStringLiteral("artist")).toString().trimmed();
    if (m_tags.artist.isEmpty())
        m_tags.artist = data.value(QStringLiteral("user")).toMap().value(QStringLiteral("username")).toString();
    if (m_tags.artist.isEmpty())
        m_tags.artist = m_track.value(QStringLiteral("username")).toString();
    m_tags.album = publisher.value(QStringLiteral("album_title")).toString().trimmed();
    m_tags.albumArtist = publisher.value(QStringLiteral("album_artist")).toString().trimmed();
    m_tags.trackNumber = publisher.value(QStringLiteral("track_number")).toInt();
    if (m_tags.album.isEmpty()) {
        m_tags.album = m_track.value(QStringLiteral("playlistTitle")).toString();
        if (m_tags.albumArtist.isEmpty())
            m_tags.albumArtist = m_track.value(QStringLiteral("playlistArtist")).toString();
        m_tags.trackNumber = m_track.value(QStringLiteral("playlistTrackNumber")).toInt();
    }
    if (m_tags.albumArtist.isEmpty())
        m_tags.albumArtist = m_tags.artist;
    m_tags.genre = data.value(QStringLiteral("genre"), m_track.value(QStringLiteral("genre"))).toString();
    const auto date = [](const QVariant &value) {
        QString text = value.toString().left(10);
        text.replace(QLatin1Char('/'), QLatin1Char('-'));
        return QDate::fromString(text, Qt::ISODate).toString(Qt::ISODate);
    };
    m_tags.date = date(data.value(QStringLiteral("release_date")));
    if (m_tags.date.isEmpty())
        m_tags.date = date(data.value(QStringLiteral("created_at")));
    QUrl permalink(data.value(QStringLiteral("permalink_url"),
                              m_track.value(QStringLiteral("permalinkUrl"))).toString());
    permalink.setQuery(QString());
    permalink.setFragment(QString());
    m_tags.comment = permalink.toString(QUrl::RemoveUserInfo);
    m_artworkUrl = QUrl(data.value(QStringLiteral("artwork_url")).toString());
    QString artworkPath = m_artworkUrl.path();
    artworkPath.replace(QRegularExpression(QStringLiteral("-(large|small|tiny|crop|t[0-9]+x[0-9]+)(?=\\.jpg$)")),
                        QStringLiteral("-t500x500"));
    m_artworkUrl.setPath(artworkPath);
}

void DownloadManager::finishDownload(const QString &path)
{
    setStatus(tr("Writing download tags…"));
    if (m_artworkUrl.scheme() == QLatin1String("https")) {
        QNetworkAccessManager nam;
        QNetworkRequest req(m_artworkUrl);
        req.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);
        QNetworkReply *reply = nam.get(req);
        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);
        bool oversized = false;
        connect(reply, &QIODevice::readyRead, &loop, [&]() {
            if (reply->bytesAvailable() > 5 * 1024 * 1024) {
                oversized = true;
                loop.quit();
            }
        });
        connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        timer.start(8000);
        if (!reply->isFinished())
            loop.exec();
        if (!oversized && reply->isFinished() && reply->error() == QNetworkReply::NoError
                && reply->bytesAvailable() <= 5 * 1024 * 1024) {
            const QByteArray jpeg = reply->readAll();
            if (jpeg.startsWith("\xff\xd8\xff") && jpeg.endsWith("\xff\xd9"))
                m_tags.jpeg = jpeg;
        }
        if (m_tags.jpeg.isEmpty())
            qWarning("Download cover artwork unavailable");
    }
    const AudioTags::Result result = AudioTags::write(path, m_tags);
    if (result == AudioTags::Result::Failed)
        qWarning("Could not write download tags; original audio kept");
    else if (result == AudioTags::Result::Unsupported)
        qWarning("Download tags skipped for unsupported audio");
    setStatus(tr("Saved to %1").arg(path));
    emit finished(path);
    finishJob(true, QString());
}
