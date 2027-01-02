#include "integrations/SyncTokenTransfer.h"

#include <QCoreApplication>
#include <QSocketNotifier>
#include <QString>
#include <QRegularExpression>

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace {

constexpr std::size_t tokenLength = 43;
constexpr std::size_t tokenInputCapacity = tokenLength + 2;

bool writeAll(const int fd, const char* data, std::size_t size)
{
    while (size > 0) {
        const ssize_t written = ::write(fd, data, size);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        data += written;
        size -= static_cast<std::size_t>(written);
    }
    return true;
}

bool printLine(const int fd, const QString& line)
{
    const QByteArray bytes = line.toUtf8();
    return writeAll(fd, bytes.constData(), static_cast<std::size_t>(bytes.size()))
        && writeAll(fd, "\n", 1);
}

template<std::size_t Size>
bool printLiteral(const int fd, const char (&line)[Size])
{
    return writeAll(fd, line, Size - 1);
}

QString terminalSafe(QString value, const qsizetype maxLength = 240)
{
    static const QRegularExpression controls(QStringLiteral("[\\x00-\\x1f\\x7f]"));
    static const QRegularExpression whitespace(QStringLiteral("\\s+"));
    value.replace(controls, QStringLiteral(" "));
    value.replace(whitespace, QStringLiteral(" "));
    value = value.trimmed();
    return maxLength == 0 ? value : value.left(maxLength);
}

bool readToken(QByteArray& token)
{
    std::array<char, tokenInputCapacity> input{};
    std::size_t used = 0;
    bool sawNewline = false;
    while (used < input.size()) {
        char byte = '\0';
        const ssize_t count = ::read(STDIN_FILENO, &byte, 1);
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count != 1) {
            break;
        }
        if (byte == '\n') {
            sawNewline = true;
            break;
        }
        input[used++] = byte;
    }

    bool valid = sawNewline && used == tokenLength;
    for (std::size_t index = 0; valid && index < used; ++index) {
        const unsigned char byte = static_cast<unsigned char>(input[index]);
        valid = (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z')
            || (byte >= '0' && byte <= '9') || byte == '-' || byte == '_';
    }
    if (valid) {
        token = QByteArray(input.data(), static_cast<qsizetype>(used));
    }
    volatile char* wipe = input.data();
    for (std::size_t index = 0; index < input.size(); ++index) {
        wipe[index] = '\0';
    }
    return valid;
}

void wipe(QByteArray& value)
{
    volatile char* data = value.data();
    for (qsizetype index = 0; index < value.size(); ++index) {
        data[index] = '\0';
    }
    value.clear();
}

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication application(argc, argv);
    if (argc != 1) {
        (void)printLiteral(STDERR_FILENO,
            "This utility accepts the token through its masked prompt only.\n");
        return 2;
    }

    const int terminalFd = ::open("/dev/tty", O_RDWR | O_CLOEXEC | O_NOCTTY);
    if (terminalFd < 0) {
        (void)printLiteral(STDERR_FILENO,
            "Cannot open /dev/tty for confirmation; run this utility from a terminal.\n");
        return 2;
    }
    if (::isatty(STDIN_FILENO) != 0) {
        (void)printLine(terminalFd,
            QStringLiteral("Refusing to read a token from an interactive input stream. Run scripts/send-sync-token.sh for masked entry."));
        (void)::close(terminalFd);
        return 2;
    }

    QByteArray token;
    if (!readToken(token)) {
        (void)printLine(terminalFd, QStringLiteral("Invalid token input. Paste the 43-character generated sync token and try again."));
        (void)::close(terminalFd);
        return 2;
    }

    SyncTokenTransfer transfer(nullptr);
    bool finished = false;
    int exitCode = 1;
    QSocketNotifier confirmationNotifier(terminalFd, QSocketNotifier::Read, &application);
    confirmationNotifier.setEnabled(false);
    QByteArray confirmationInput;
    bool compareShown = false;
    QString lastStatus;

    const auto showStatus = [&] {
        const QString status = terminalSafe(transfer.status());
        if (!status.isEmpty() && status != lastStatus) {
            (void)printLine(terminalFd, status);
            lastStatus = status;
        }
    };

    QObject::connect(&confirmationNotifier, &QSocketNotifier::activated,
        &application, [&] {
            std::array<char, 128> buffer{};
            const ssize_t count = ::read(terminalFd, buffer.data(), buffer.size());
            if (count < 0 && errno == EINTR) {
                return;
            }
            if (count <= 0) {
                confirmationNotifier.setEnabled(false);
                transfer.cancel();
                return;
            }
            for (ssize_t index = 0; index < count; ++index) {
                const char byte = buffer[static_cast<std::size_t>(index)];
                if (byte == '\n' || byte == '\r') {
                    const QByteArray answer = confirmationInput.trimmed();
                    confirmationInput.clear();
                    confirmationNotifier.setEnabled(false);
                    if (answer == QByteArrayLiteral("SEND")) {
                        transfer.confirm();
                    } else {
                        transfer.cancel();
                    }
                    return;
                }
                if (confirmationInput.size() < 64 && byte >= 0x20 && byte <= 0x7e) {
                    confirmationInput.append(byte);
                }
            }
        });

    QObject::connect(&transfer, &SyncTokenTransfer::changed, &application, [&] {
        showStatus();
        switch (transfer.phase()) {
        case SyncTokenTransfer::Compare:
            if (!compareShown) {
                compareShown = true;
                (void)printLine(terminalFd, QStringLiteral("Phone: ") + terminalSafe(transfer.target()));
                (void)printLine(terminalFd,
                    QStringLiteral("Server: ") + terminalSafe(transfer.endpoint(), 0));
                (void)printLine(terminalFd, QStringLiteral("Verification code: ") + terminalSafe(transfer.code()));
                (void)printLine(terminalFd,
                    QStringLiteral("Compare the code with the phone. Type SEND and press Enter to approve the transfer. Any other input cancels."));
                confirmationNotifier.setEnabled(true);
            }
            break;
        case SyncTokenTransfer::Done:
            (void)printLine(terminalFd, QStringLiteral("Token transfer completed."));
            finished = true;
            exitCode = 0;
            application.quit();
            break;
        case SyncTokenTransfer::Failed:
            finished = true;
            exitCode = 1;
            application.quit();
            break;
        case SyncTokenTransfer::Idle:
            if (compareShown) {
                (void)printLine(terminalFd, QStringLiteral("Token transfer cancelled."));
                finished = true;
                exitCode = 130;
                application.quit();
            }
            break;
        default:
            break;
        }
    });

    (void)printLine(terminalFd, QStringLiteral("Starting one-time USB token transfer..."));
    transfer.startSender(token);
    wipe(token);
    if (!finished) {
        application.exec();
    }
    wipe(confirmationInput);
    (void)::close(terminalFd);
    return exitCode;
}
