#include "integrations/ApiKeyBinding.h"
#include "integrations/ApiKeyRegistry.h"
#include "integrations/ApiKeyTransfer.h"
#include "integrations/UsbKeyTls.h"
#include "integrations/SyncTokenTransfer.h"
#include "integrations/SyncController.h"
#include "core/appcontroller.h"

#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

class UsbKeyProtocolTest final : public QObject {
    Q_OBJECT
    QTemporaryDir m_dir{};
    std::unique_ptr<ApiKeyRegistry> m_registry;
    QString m_keyId;

    struct Phone {
        QTcpServer server{};
        QTcpSocket *peer = nullptr;
        UsbKeyTls tls{};
        QByteArray bytes{};
        QByteArray plaintext{};
        int commands = 0;
        bool token = false;
        void sendWire() {
            const QByteArray wire = tls.takeWire();
            if (wire.isEmpty()) return;
            QByteArray packet(4, Qt::Uninitialized);
            qToBigEndian<quint32>(quint32(wire.size()), packet.data());
            packet += wire;
            QCOMPARE(peer->write(packet), packet.size());
        }
        void reply(const QByteArray &message) {
            QVERIFY(tls.send(message + '\n'));
            sendWire();
        }
        void read() {
            bytes += peer->readAll();
            while (bytes.size() >= 4) {
                if (commands < 2) {
                    bool ok = false;
                    const int length = bytes.first(4).toInt(&ok, 16);
                    QVERIFY(ok);
                    if (bytes.size() < length + 4) return;
                    QCOMPARE(bytes.mid(4, length), commands == 0 ? "host:transport-usb" : token ? "localabstract:org.betterflash.sync-token.v1" : "localabstract:org.betterflash.keys.v1");
                    bytes.remove(0, 4 + length);
                    ++commands;
                    QCOMPARE(peer->write("OK"), 2);
                    QTimer::singleShot(10, peer, [this] { QCOMPARE(peer->write("AY"), 2); });
                    continue;
                }
                const quint32 size = qFromBigEndian<quint32>(bytes.constData());
                if (bytes.size() < 4 + qsizetype(size)) return;
                QVERIFY(tls.receive(bytes.mid(4, size)));
                bytes.remove(0, 4 + size);
                sendWire();
                plaintext += tls.takePlaintext();
            }
        }
        void start() {
            QVERIFY(server.listen(QHostAddress::LocalHost, 0));
            QVERIFY(tls.start(true));
            connect(&server, &QTcpServer::newConnection, &server, [this] {
                peer = server.nextPendingConnection();
                connect(peer, &QTcpSocket::readyRead, peer, [this] { read(); });
                read();
            });
        }
    };

private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        QFile helper(m_dir.filePath("secret-tool"));
        QVERIFY(helper.open(QIODevice::WriteOnly));
        const QByteArray script("#!/bin/sh\ncase $1 in store) /usr/bin/cat >/dev/null && test ! -e \"$0.fail\";; *) exit 1;; esac\n");
        QCOMPARE(helper.write(script), script.size());
        helper.close();
        QVERIFY(helper.setPermissions(QFileDevice::ReadOwner | QFileDevice::ExeOwner));
        QVERIFY(qputenv("PATH", m_dir.path().toUtf8()));
        QVERIFY(qputenv("XDG_CONFIG_HOME", m_dir.path().toUtf8()));
        QCoreApplication::setOrganizationName("BetterFlashProtocolTest");
        QCoreApplication::setApplicationName("Isolated");
        m_registry = std::make_unique<ApiKeyRegistry>();
        ApiKeyBinding *const binding = m_registry->binding("language-model", m_registry.get());
        binding->setEndpoint("https://example.invalid/v1");
        QTRY_VERIFY(!binding->ownKeyId().isEmpty());
        QVERIFY(binding->saveKey("test-only-secret"));
        QTRY_COMPARE(binding->storageState(), "saved");
        m_keyId = binding->ownKeyId();
    }
    void syncTokenStorage() {
        AppController app(m_dir.filePath("token-collection"));
        SyncController sync(&app, app.mediaPath());
        QVERIFY(sync.saveEndpoint("https://token-test.invalid"));
        QTRY_COMPARE(sync.keyStorageState(), "missing");
        const QString token(43, QLatin1Char('B'));
        const QString server = sync.endpoint();
        QVERIFY(!sync.storeTransferredToken("https://elsewhere.invalid", token).isEmpty());
        QVERIFY(!sync.storeTransferredToken(server, token + "!").isEmpty());
        QVERIFY(!sync.hasToken());
        QFile failure(m_dir.filePath("secret-tool.fail"));
        QVERIFY(failure.open(QIODevice::WriteOnly));
        failure.close();
        const QString error = sync.storeTransferredToken(server, token);
        QVERIFY(!error.isEmpty() && !error.contains(token));
        QVERIFY(!sync.hasToken());
        QVERIFY(failure.remove());
        QCOMPARE(sync.storeTransferredToken(server, token), QString{});
        QCOMPARE(sync.keyStorageState(), "saved");
        QVERIFY(sync.hasToken());
        QVERIFY(!sync.busy());
        QVERIFY(!sync.storeTransferredToken(server, QString(43, QLatin1Char('C'))).isEmpty());
    }
    void syncToken_data() {
        QTest::addColumn<QString>("operation");
        for (const char *name : {"invalid", "cancel", "early", "wrong-server", "disconnect", "success", "failure"})
            QTest::newRow(name) << QString::fromLatin1(name);
    }
    void syncToken() {
        QFETCH(QString, operation);
        struct Phone phone;
        phone.token = true;
        phone.start();
        SyncTokenTransfer session(nullptr);
        session.m_adbPort = phone.server.serverPort();
        const QByteArray token(43, 'A');
        session.startSender(operation == "invalid" ? token + '!' : token);
        if (operation == "invalid") {
            QCOMPARE(session.phase(), SyncTokenTransfer::Failed);
            QVERIFY(!phone.peer);
            return;
        }
        QTRY_VERIFY(phone.tls.ready());
        if (operation == "wrong-server") {
            phone.reply("BetterFlash|http://example.invalid/v1/sync");
            QTRY_COMPARE(session.phase(), SyncTokenTransfer::Failed);
            QVERIFY(phone.plaintext.isEmpty());
            return;
        }
        phone.reply("BetterFlash Preview|https://example.invalid/v1/sync");
        QTRY_COMPARE(session.phase(), SyncTokenTransfer::Compare);
        QCOMPARE(session.code(), phone.tls.code());
        QCOMPARE(session.target(), "BetterFlash Preview");
        QCOMPARE(session.endpoint(), "https://example.invalid/v1/sync");
        QVERIFY(phone.plaintext.isEmpty());
        if (operation == "cancel") {
            session.cancel();
            QTRY_COMPARE(phone.peer->state(), QAbstractSocket::UnconnectedState);
            QVERIFY(phone.plaintext.isEmpty());
            return;
        }
        if (operation == "early") {
            phone.reply("approved");
            QTRY_COMPARE(session.phase(), SyncTokenTransfer::Failed);
            QVERIFY(phone.plaintext.isEmpty());
            return;
        }
        session.confirm();
        QTRY_COMPARE(phone.plaintext, "request\n");
        phone.plaintext.clear();
        phone.reply("approved");
        QTRY_COMPARE(phone.plaintext, token + '\n');
        QCOMPARE(session.phase(), SyncTokenTransfer::Sending);
        if (operation == "disconnect") phone.peer->disconnectFromHost();
        else phone.reply(operation == "success" ? "saved" : "failed");
        QTRY_COMPARE(session.phase(), operation == "success" ? SyncTokenTransfer::Done : SyncTokenTransfer::Failed);
        QVERIFY(!session.status().contains(QString::fromLatin1(token)));
    }
    void approvals_data() {
        QTest::addColumn<QString>("operation");
        for (const char *name : {"cancel", "early", "conflict", "disconnect", "success", "probe"})
            QTest::newRow(name) << QString::fromLatin1(name);
    }
    void approvals() {
        QFETCH(QString, operation);
        struct Phone phone;
        phone.start();
        ApiKeyTransfer session(m_registry.get());
        session.m_adbPort = phone.server.serverPort();
        const bool probe = operation == "probe";
        session.connectUsb(probe ? QStringList{} : QStringList{m_keyId}, probe);
        QTRY_COMPARE(session.phase(), ApiKeyTransfer::Compare);
        QTRY_VERIFY(phone.tls.ready());
        QCOMPARE(session.code(), phone.tls.code());
        QVERIFY(phone.plaintext.isEmpty());
        if (operation == "cancel") {
            session.cancel();
            QTRY_COMPARE(phone.peer->state(), QAbstractSocket::UnconnectedState);
            QVERIFY(phone.plaintext.isEmpty());
            return;
        }
        if (operation == "early") {
            phone.reply("approved");
            QTRY_COMPARE(session.phase(), ApiKeyTransfer::Failed);
            QVERIFY(phone.plaintext.isEmpty());
            return;
        }
        session.confirm();
        QTRY_VERIFY(phone.plaintext.endsWith('\n'));
        QVERIFY(!phone.plaintext.contains("test-only-secret"));
        QVERIFY(probe ? phone.plaintext == "test\n" : phone.plaintext.contains("example.invalid"));
        phone.plaintext.clear();
        if (operation == "conflict") {
            phone.reply("blocked");
            QTRY_COMPARE(session.phase(), ApiKeyTransfer::Failed);
            QVERIFY(phone.plaintext.isEmpty());
            return;
        }
        phone.reply("approved");
        QTRY_VERIFY(phone.plaintext.endsWith('\n'));
        QVERIFY(probe ? phone.plaintext == "probe\n" : phone.plaintext.contains("test-only-secret"));
        QCOMPARE(session.phase(), ApiKeyTransfer::Sending);
        if (operation == "disconnect") {
            phone.peer->disconnectFromHost();
            QTRY_COMPARE(session.phase(), ApiKeyTransfer::Failed);
            return;
        }
        phone.reply("saved");
        QTRY_COMPARE(session.phase(), ApiKeyTransfer::Done);
    }
};
QTEST_MAIN(UsbKeyProtocolTest)
#include "usb_key_protocol_test.moc"
