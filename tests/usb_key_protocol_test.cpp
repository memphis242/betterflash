#include "integrations/ApiKeyBinding.h"
#include "integrations/ApiKeyRegistry.h"
#include "integrations/ApiKeyTransfer.h"
#include "integrations/UsbKeyTls.h"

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
                    QCOMPARE(bytes.mid(4, length), commands == 0 ? "host:transport-usb" : "localabstract:org.betterflash.keys.v1");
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
        const QByteArray script("#!/bin/sh\ncase $1 in store) /usr/bin/cat >/dev/null;; *) exit 1;; esac\n");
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
QTEST_GUILESS_MAIN(UsbKeyProtocolTest)
#include "usb_key_protocol_test.moc"
