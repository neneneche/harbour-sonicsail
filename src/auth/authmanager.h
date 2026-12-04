#pragma once

#include <QObject>
#include <QString>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QUrl>
#include <QUrlQuery>

class Settings;
class TokenStore;

class QTimer;

class AuthManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool loggedIn READ isLoggedIn NOTIFY authStateChanged)
    Q_PROPERTY(bool hasCredentials READ hasCredentials NOTIFY authStateChanged)
    Q_PROPERTY(QString userName READ userName NOTIFY authStateChanged)
    Q_PROPERTY(QString userId READ userId NOTIFY authStateChanged)
    Q_PROPERTY(QString mode READ modeString NOTIFY authStateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    // session token for in-page XHR writes (WebWriter bridge)
    Q_PROPERTY(QString accessToken READ currentToken NOTIFY tokenReady)
public:
    explicit AuthManager(Settings *settings, QObject *parent = nullptr);

    bool isLoggedIn() const { return m_loggedIn; }
    bool hasCredentials() const;
    QString userName() const { return m_userName; }
    QString userId() const { return m_userId; }
    QString modeString() const;
    bool busy() const { return m_busy; }

    // Returns a usable access token (mints/refreshes as needed). Empty on failure.
    Q_INVOKABLE void ensureToken();
    Q_INVOKABLE void login();
    Q_INVOKABLE void loginWithToken(const QString &token);
    // Harvests oauth_token from this app's own Sailfish WebView profile
    // (CacheLocation, written by Sailfish.WebView). Silent when not found —
    // intended to be polled while the in-app sign-in page is open.
    Q_INVOKABLE void importOwnWebProfileCookies();
    // Deletes the embedded browser's cookie/session files on disk, limited to
    // this app's own cache/data directories. Returns how many files/dirs were removed.
    // logout() calls this too, so signing out really ends the web session.
    Q_INVOKABLE int clearWebProfileSession();
    Q_INVOKABLE void logout();
    Q_INVOKABLE void cancelLogin();
    // Quietly re-validate the stored user session at startup; emits
    // sessionRefreshing / sessionRefreshed(name) / sessionExpired().
    Q_INVOKABLE void refreshSession();
    // Renews a short-lived web session token (SoundCloud now issues 1 h JWTs)
    // with the oauth_refresh_token harvested from the web profile, if the
    // access token has expired. Called when the API answers 401.
    Q_INVOKABLE void refreshIfStale();

    QString currentToken() const { return m_accessToken; }
    bool isUserMode() const { return m_mode == ModeUser; }

    void setBusy(bool busy);

signals:
    void authStateChanged();
    void busyChanged();
    void tokenReady(const QString &token);
    void tokenFailed(const QString &message);
    void loginFailed(const QString &message);
    void loginSucceeded();
    void sessionRefreshing();
    void sessionRefreshed(const QString &name);
    void sessionExpired();

private slots:
    void onTokenReply();
    void onTokenVerifyReply();
    void onSessionCheckReply();
    void onAuthorizeFinished();
    void onWebRefreshReply();

private:
    enum Mode { ModeNone, ModeAnon, ModeUser };

    void mintClientCredentials();
    void refreshUserToken();
    void exchangeCode(const QString &code);
    void applyToken(const QJsonObject &json, const QString &mode);
    void startPkceLogin();
    QNetworkRequest tokenRequest() const;
    void postToken(const QUrlQuery &form);
    void refreshWebToken();
    void scheduleWebRefresh();
    void checkSession();
    void verifyToken();

    Settings *m_settings = nullptr;
    TokenStore *m_store = nullptr;
    QNetworkAccessManager m_nam;
    QNetworkReply *m_pending = nullptr;

    Mode m_mode = ModeNone;
    QString m_accessToken;
    QString m_refreshToken;
    qint64 m_expiresAt = 0;
    QString m_userName;
    QString m_userId;
    bool m_loggedIn = false;
    bool m_busy = false;
    bool m_ensurePending = false;
    bool m_sessionCheckPending = false;

    QString m_pkceVerifier;
    QString m_pkceState;
    QString m_redirectUri;
    QString m_pendingToken;
    QString m_lastRejectedHarvest;
    QString m_harvestedRefresh;      // oauth_refresh_token found with the harvested token
    QNetworkReply *m_webRefreshReply = nullptr;
    QTimer *m_refreshTimer = nullptr;
    bool m_checkAfterRefresh = false; // run the /me check once the refresh finishes
    bool m_checkRefreshTried = false; // a 401 from /me already triggered one refresh
    bool m_verifyAfterRefresh = false; // sign-in: verify with /me once the refresh finishes
    QString m_lastTriedRefresh;       // last refresh token sent, so a spent one is not retried
};
