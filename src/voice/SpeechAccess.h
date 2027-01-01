#pragma once

#include <QJsonObject>

namespace SpeechAccess {
inline bool networkDenied(const QJsonObject &error) {
    return error.value(QStringLiteral("message")).toString().contains(
        QStringLiteral("check your network settings"), Qt::CaseInsensitive);
}

inline QString networkRecovery() {
    return QStringLiteral("The speech provider denied access from this network (HTTP 403). Check your VPN or proxy settings, or try another trusted network.");
}

inline QString permissionRecovery() {
    return QStringLiteral("The speech provider denied access (HTTP 403). Check model permissions, account restrictions and network settings.");
}
}
