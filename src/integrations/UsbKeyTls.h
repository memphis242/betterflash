#pragma once

#include <QByteArray>
#include <QString>

#include <memory>

// A single TLS session transported over a byte-oriented local channel.
class UsbKeyTls final {
public:
    UsbKeyTls();
    ~UsbKeyTls();
    UsbKeyTls(const UsbKeyTls &) = delete;
    UsbKeyTls &operator=(const UsbKeyTls &) = delete;

    bool start(bool server);
    bool receive(const QByteArray &wire);
    bool send(const QByteArray &plaintext);
    QByteArray takeWire();
    QByteArray takePlaintext();
    bool ready() const;
    QString code() const;
    QString error() const;

private:
    struct Private;
    std::unique_ptr<Private> d;
};
