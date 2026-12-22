#include "chat_history.h"
#include "openai_connection.h"
#include "overlay.h"

#include <QDesktopServices>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QUrlQuery>
#include <QtTest>

class WindowsAuthTest final : public QObject {
    Q_OBJECT

    QUrl link_;

private slots:
    void interceptBrowser(const QUrl &url) { link_ = url; }

    void workspaceDenialFromBundledHelper()
    {
        QTemporaryDir profile;
        QVERIFY(profile.isValid());
        const QDir app(QCoreApplication::applicationDirPath());
        cact::OpenAiConnection connection(profile.path(), app.filePath(QStringLiteral("cact-openai-connection.py")),
                                          nullptr, true);
        QVERIFY(connection.canRemember());
        cact::ChatHistory history;
        QQmlEngine engine;
        cact::OverlayManager manager(engine, history, {}, true, connection.backend(), 0, &connection);
        manager.showOpenAiConnection();
        auto *dialog = manager.findChild<QQuickWindow *>(QStringLiteral("openAiConnectionWindow"));
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->isExposed());
        connection.restore(true, {});
        QTRY_VERIFY(!connection.busy());
        QVERIFY(!connection.connected());
        QVERIFY(connection.status().contains(QStringLiteral("ChatGPTで続ける")));

        // Exercise the deployed helper and the Qt buttons without launching a browser.
        QDesktopServices::setUrlHandler(QStringLiteral("https"), this, "interceptBrowser");
        const auto unset = qScopeGuard([] { QDesktopServices::unsetUrlHandler(QStringLiteral("https")); });
        auto click = [dialog](const QString &name) {
            auto *button = dialog->findChild<QQuickItem *>(name);
            QVERIFY(button && button->isVisible() && button->isEnabled());
            QTest::mouseClick(dialog, Qt::LeftButton, Qt::NoModifier,
                              button->mapToScene(button->boundingRect().center()).toPoint());
        };
        click(QStringLiteral("continueWithChatGpt"));
        QTRY_VERIFY(connection.signInLinkReady());
        QVERIFY(link_.isEmpty());
        click(QStringLiteral("openChatGptSignInLink"));
        QTRY_VERIFY(!link_.isEmpty());
        const QUrlQuery query(link_);
        const auto state = query.queryItemValue(QStringLiteral("state"));
        QVERIFY(!state.isEmpty());
        QUrl callback(query.queryItemValue(QStringLiteral("redirect_uri"), QUrl::FullyDecoded));
        QVERIFY(callback.scheme() == u"http" && callback.host() == u"127.0.0.1" && callback.port() > 0);
        QVERIFY(callback.path() == u"/auth/callback");
        QUrlQuery failure;
        failure.addQueryItem(QStringLiteral("state"), state);
        failure.addQueryItem(QStringLiteral("error"), QStringLiteral("access_denied"));
        failure.addQueryItem(QStringLiteral("error_reason"), QStringLiteral("3p_login_workspace_scope_denied"));
        callback.setQuery(failure);
        QNetworkAccessManager network;
        network.setProxy(QNetworkProxy::NoProxy);
        QNetworkRequest request(callback);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        auto *reply = network.get(request);
        QTRY_VERIFY(reply->isFinished());
        QCOMPARE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 200);
        QTRY_VERIFY(!connection.busy());
        QVERIFY(!connection.connected() && !connection.signInLinkReady());
        QVERIFY(connection.status().contains(QStringLiteral("ワークスペース")));
        click(QStringLiteral("addChatGptAccount"));
        QTRY_VERIFY(connection.signInLinkReady());
        connection.cancelSignIn();
        QTRY_VERIFY(!connection.busy());
        QVERIFY(!connection.signInLinkReady());
        QCOMPARE(connection.accountNames().size(), 1);
        QVERIFY(!connection.privateChatTranslationEnabled());
    }
};

QTEST_MAIN(WindowsAuthTest)
#include "windows_auth_test.moc"
