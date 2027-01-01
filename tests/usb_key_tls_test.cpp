#include "integrations/UsbKeyTls.h"

#include <QByteArray>
#include <QRegularExpression>
#include <QtTest>

class UsbKeyTlsTest final : public QObject {
    Q_OBJECT
private:
    static bool pump(UsbKeyTls &from, UsbKeyTls &to) {
        const QByteArray wire = from.takeWire();
        if (wire.isEmpty()) return from.error().isEmpty();
        // Deliver fragments to exercise TLS record boundaries independently of transport frames.
        for (qsizetype offset = 0; offset < wire.size(); offset += 197)
            if (!to.receive(wire.mid(offset, 197))) return false;
        return true;
    }

    static bool handshake(UsbKeyTls &client, UsbKeyTls &server) {
        if (!client.start(false) || !server.start(true)) return false;
        for (int step = 0; step < 16 && (!client.ready() || !server.ready()); ++step)
            if (!pump(client, server) || !pump(server, client)) return false;
        return client.ready() && server.ready();
    }

private slots:
    void exchangesDataWithMatchingSessionCode() {
        UsbKeyTls client;
        UsbKeyTls server;
        QVERIFY2(handshake(client, server), qPrintable(client.error() + server.error()));
        QCOMPARE(client.code(), server.code());
        QVERIFY(QRegularExpression(QStringLiteral("^[0-9A-F]{4}(-[0-9A-F]{4}){3}$")).match(client.code()).hasMatch());

        const QByteArray message(448 * 1024, 'a');
        QVERIFY(client.send(message));
        const QByteArray encrypted = client.takeWire();
        QVERIFY(!encrypted.contains(message.left(64)));
        QVERIFY(server.receive(encrypted));
        QCOMPARE(server.takePlaintext(), message);
        QVERIFY(server.send(QByteArrayLiteral("receipt")));
        QVERIFY(pump(server, client));
        QCOMPARE(client.takePlaintext(), QByteArrayLiteral("receipt"));
    }

    void sessionsHaveDistinctCodes() {
        UsbKeyTls firstClient;
        UsbKeyTls firstServer;
        UsbKeyTls secondClient;
        UsbKeyTls secondServer;
        QVERIFY(handshake(firstClient, firstServer));
        QVERIFY(handshake(secondClient, secondServer));
        QVERIFY(firstClient.code() != secondClient.code());
    }

    void rejectsTamperedApplicationData() {
        UsbKeyTls client;
        UsbKeyTls server;
        QVERIFY(handshake(client, server));
        QVERIFY(client.send(QByteArrayLiteral("example credential")));
        QByteArray wire = client.takeWire();
        QVERIFY(wire.size() > 16);
        wire[wire.size() - 1] = static_cast<char>(wire.back() ^ 1);
        QVERIFY(!server.receive(wire));
        QVERIFY(server.takePlaintext().isEmpty());
    }

    void rejectsUnconsumedPlaintextBeyondLimit() {
        UsbKeyTls client;
        UsbKeyTls server;
        QVERIFY(handshake(client, server));
        const QByteArray part(256 * 1024, 'x');
        QVERIFY(client.send(part));
        QVERIFY(pump(client, server));
        QVERIFY(client.send(part));
        QVERIFY(!pump(client, server));
        QVERIFY(!server.error().isEmpty());
    }

    void rejectsInvalidDataAndMisuse() {
        UsbKeyTls early;
        QVERIFY(!early.send(QByteArrayLiteral("data")));
        QVERIFY(!early.error().isEmpty());

        UsbKeyTls oversized;
        QVERIFY(oversized.start(true));
        QVERIFY(!oversized.receive(QByteArray(512 * 1024 + 1, 'x')));
        QVERIFY(!oversized.error().isEmpty());

        UsbKeyTls badClient;
        UsbKeyTls badServer;
        QVERIFY(badClient.start(false));
        QVERIFY(badServer.start(true));
        QByteArray record = badClient.takeWire();
        QVERIFY(record.size() > 5);
        record[0] = '\x00';
        QVERIFY(!badServer.receive(record));
        QVERIFY(!badServer.error().isEmpty());

        UsbKeyTls client;
        UsbKeyTls server;
        QVERIFY(handshake(client, server));
        QVERIFY(!client.send(QByteArray(448 * 1024 + 1, 'x')));
        QVERIFY(!client.error().isEmpty());
    }
};

QTEST_GUILESS_MAIN(UsbKeyTlsTest)
#include "usb_key_tls_test.moc"
