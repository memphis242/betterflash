#include "UsbKeyTls.h"

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <array>
#include <cassert>
#include <climits>
#include <memory>
#include <utility>

namespace {
constexpr qsizetype WireLimit = 512 * 1024;
constexpr qsizetype PlaintextLimit = 448 * 1024;
constexpr char ExportLabel[] = "EXPORTER-BetterFlash-USB-Key-Transfer-v1";
static_assert(WireLimit < INT_MAX);
static_assert(PlaintextLimit < WireLimit);

using ContextPtr = std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)>;
using SslPtr = std::unique_ptr<SSL, decltype(&SSL_free)>;
using KeyPtr = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using CertificatePtr = std::unique_ptr<X509, decltype(&X509_free)>;

bool installEphemeralIdentity(SSL_CTX *const context) {
    assert(context);
    KeyPtr key(EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "prime256v1"), EVP_PKEY_free);
    CertificatePtr certificate(X509_new(), X509_free);
    if (!key || !certificate) return false;
    X509_NAME *const subject = X509_get_subject_name(certificate.get());
    if (!subject
        || X509_set_version(certificate.get(), 2) != 1
        || ASN1_INTEGER_set(X509_get_serialNumber(certificate.get()), 1) != 1
        || !X509_gmtime_adj(X509_getm_notBefore(certificate.get()), -60)
        || !X509_gmtime_adj(X509_getm_notAfter(certificate.get()), 600)
        || X509_set_pubkey(certificate.get(), key.get()) != 1
        || X509_NAME_add_entry_by_txt(subject, "CN", MBSTRING_ASC,
                                      reinterpret_cast<const unsigned char *>("BetterFlash USB"), -1, -1, 0) != 1
        || X509_set_issuer_name(certificate.get(), subject) != 1
        || X509_sign(certificate.get(), key.get(), EVP_sha256()) <= 0
        || SSL_CTX_use_certificate(context, certificate.get()) != 1
        || SSL_CTX_use_PrivateKey(context, key.get()) != 1
        || SSL_CTX_check_private_key(context) != 1) return false;
    return true;
}
}

struct UsbKeyTls::Private {
    ContextPtr context{nullptr, SSL_CTX_free};
    SslPtr ssl{nullptr, SSL_free};
    BIO *input = nullptr;
    BIO *output = nullptr;
    QByteArray plaintext{};
    QString error{};
    QString code{};
    bool started = false;
    bool handshakeComplete = false;

    bool fail(const QString &message) {
        error = message;
        return false;
    }
    bool pendingIsBounded() {
        assert(input && output);
        if (BIO_ctrl_pending(input) > static_cast<size_t>(WireLimit)
            || BIO_ctrl_pending(output) > static_cast<size_t>(WireLimit))
            return fail(QStringLiteral("USB_TLS_LIMIT: Encrypted transfer data exceeded its size limit. Cancel and try again."));
        return true;
    }
    bool progress() {
        assert(ssl && input && output);
        if (!handshakeComplete) {
            ERR_clear_error();
            const int result = SSL_do_handshake(ssl.get());
            if (result != 1) {
                const int reason = SSL_get_error(ssl.get(), result);
                if (reason != SSL_ERROR_WANT_READ && reason != SSL_ERROR_WANT_WRITE)
                    return fail(QStringLiteral("USB_TLS_HANDSHAKE: Secure connection failed. Check both devices and retry."));
            } else {
                std::array<unsigned char, 8> exported{};
                if (SSL_export_keying_material(ssl.get(), exported.data(), exported.size(),
                                               ExportLabel, sizeof(ExportLabel) - 1,
                                               nullptr, 0, 0) != 1)
                    return fail(QStringLiteral("USB_TLS_VERIFY: Could not create the verification code. Retry the transfer."));
                const QByteArray hex = QByteArray(reinterpret_cast<const char *>(exported.data()),
                                                  static_cast<qsizetype>(exported.size())).toHex().toUpper();
                code = QString::fromLatin1(hex.mid(0, 4) + '-' + hex.mid(4, 4) + '-'
                                           + hex.mid(8, 4) + '-' + hex.mid(12, 4));
                handshakeComplete = true;
            }
        }
        if (handshakeComplete) {
            for (;;) {
                std::array<char, 16384> buffer{};
                size_t read = 0;
                ERR_clear_error();
                const int result = SSL_read_ex(ssl.get(), buffer.data(), buffer.size(), &read);
                if (result == 1) {
                    if (read > static_cast<size_t>(PlaintextLimit - plaintext.size()))
                        return fail(QStringLiteral("USB_TLS_LIMIT: Received transfer data exceeded its size limit. Cancel and try again."));
                    plaintext.append(buffer.data(), static_cast<qsizetype>(read));
                    continue;
                }
                const int reason = SSL_get_error(ssl.get(), result);
                if (reason == SSL_ERROR_WANT_READ || reason == SSL_ERROR_WANT_WRITE) break;
                return fail(QStringLiteral("USB_TLS_READ: Secure transfer ended unexpectedly. Retry the transfer."));
            }
        }
        return pendingIsBounded();
    }
};

UsbKeyTls::UsbKeyTls() : d(std::make_unique<Private>()) {}
UsbKeyTls::~UsbKeyTls() = default;

bool UsbKeyTls::start(const bool server) {
    if (d->started) return d->fail(QStringLiteral("USB_TLS_STATE: This transfer session was already started. Start a new transfer."));
    d->started = true;
    d->context.reset(SSL_CTX_new(TLS_method()));
    if (!d->context
        || SSL_CTX_set_min_proto_version(d->context.get(), TLS1_3_VERSION) != 1
        || SSL_CTX_set_max_proto_version(d->context.get(), TLS1_3_VERSION) != 1
        || SSL_CTX_set_num_tickets(d->context.get(), 0) != 1)
        return d->fail(QStringLiteral("USB_TLS_SETUP: Could not initialize a secure connection. Check the OpenSSL installation."));
    SSL_CTX_set_verify(d->context.get(), SSL_VERIFY_NONE, nullptr);
    if (server && !installEphemeralIdentity(d->context.get()))
        return d->fail(QStringLiteral("USB_TLS_IDENTITY: Could not create an ephemeral connection identity. Retry the transfer."));
    d->ssl.reset(SSL_new(d->context.get()));
    if (!d->ssl) return d->fail(QStringLiteral("USB_TLS_SETUP: Could not create a secure connection. Retry the transfer."));
    BIO *const input = BIO_new(BIO_s_mem());
    BIO *const output = BIO_new(BIO_s_mem());
    if (!input || !output) {
        BIO_free(input);
        BIO_free(output);
        return d->fail(QStringLiteral("USB_TLS_SETUP: Could not allocate connection buffers. Retry the transfer."));
    }
    BIO_set_mem_eof_return(input, -1);
    BIO_set_mem_eof_return(output, -1);
    SSL_set_bio(d->ssl.get(), input, output);
    d->input = input;
    d->output = output;
    if (server) SSL_set_accept_state(d->ssl.get());
    else SSL_set_connect_state(d->ssl.get());
    return d->progress();
}

bool UsbKeyTls::receive(const QByteArray &wire) {
    if (!d->error.isEmpty()) return false;
    if (!d->ssl) return d->fail(QStringLiteral("USB_TLS_STATE: The secure connection has not been started."));
    if (wire.size() > WireLimit || BIO_ctrl_pending(d->input) > static_cast<size_t>(WireLimit - wire.size()))
        return d->fail(QStringLiteral("USB_TLS_LIMIT: Encrypted transfer data exceeded its size limit. Cancel and try again."));
    if (!wire.isEmpty() && BIO_write(d->input, wire.constData(), static_cast<int>(wire.size())) != wire.size())
        return d->fail(QStringLiteral("USB_TLS_BUFFER: Could not buffer incoming transfer data. Retry the transfer."));
    return d->progress();
}

bool UsbKeyTls::send(const QByteArray &plaintext) {
    if (!d->error.isEmpty()) return false;
    if (!d->handshakeComplete)
        return d->fail(QStringLiteral("USB_TLS_STATE: The secure connection is not ready. Retry the transfer."));
    if (plaintext.size() > PlaintextLimit)
        return d->fail(QStringLiteral("USB_TLS_LIMIT: Transfer data exceeded its size limit. Select fewer keys and retry."));
    if (plaintext.isEmpty()) return true;
    size_t written = 0;
    ERR_clear_error();
    if (SSL_write_ex(d->ssl.get(), plaintext.constData(), static_cast<size_t>(plaintext.size()), &written) != 1
        || written != static_cast<size_t>(plaintext.size()))
        return d->fail(QStringLiteral("USB_TLS_WRITE: Could not encrypt transfer data. Retry the transfer."));
    return d->pendingIsBounded();
}

QByteArray UsbKeyTls::takeWire() {
    if (!d->output) return {};
    const size_t pending = BIO_ctrl_pending(d->output);
    if (pending > static_cast<size_t>(WireLimit)) {
        d->fail(QStringLiteral("USB_TLS_LIMIT: Encrypted transfer data exceeded its size limit. Cancel and try again."));
        return {};
    }
    assert(pending <= static_cast<size_t>(WireLimit));
    QByteArray result(static_cast<qsizetype>(pending), Qt::Uninitialized);
    if (pending > 0 && BIO_read(d->output, result.data(), static_cast<int>(pending)) != static_cast<int>(pending)) {
        d->fail(QStringLiteral("USB_TLS_BUFFER: Could not read encrypted transfer data. Retry the transfer."));
        return {};
    }
    return result;
}

QByteArray UsbKeyTls::takePlaintext() { return std::exchange(d->plaintext, {}); }
bool UsbKeyTls::ready() const { return d->handshakeComplete && d->error.isEmpty(); }
QString UsbKeyTls::code() const { return ready() ? d->code : QString(); }
QString UsbKeyTls::error() const { return d->error; }
