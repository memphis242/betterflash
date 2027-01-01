#include "integrations/ApiKeyBinding.h"
#include "integrations/ApiKeyRegistry.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

class ApiKeyTransferTest final : public QObject {
    Q_OBJECT
private:
    QTemporaryDir m_directory{};

private slots:
    void initTestCase() {
        QVERIFY(m_directory.isValid());
        QFile helper(m_directory.filePath(QStringLiteral("secret-tool")));
        QVERIFY(helper.open(QIODevice::WriteOnly));
        const QByteArray script = QByteArrayLiteral(
            "#!/bin/sh\n"
            "operation=$1; shift\n"
            "while [ $# -gt 0 ]; do if [ \"$1\" = service ]; then shift; service=$1; fi; shift; done\n"
            "case $operation in\n"
            "lookup) [ -f \"$BF_TEST_KEYRING/$service\" ] && /usr/bin/cat \"$BF_TEST_KEYRING/$service\" ;;\n"
            "store) if [ \"$BF_TEST_FAIL_STORE\" = 1 ]; then exit 1; fi; /usr/bin/cat > \"$BF_TEST_KEYRING/$service\" ;;\n"
            "*) exit 1 ;;\n"
            "esac\n");
        QCOMPARE(helper.write(script), script.size());
        helper.close();
        QVERIFY(helper.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        QVERIFY(qputenv("PATH", m_directory.path().toUtf8() + ':' + qgetenv("PATH")));
        QVERIFY(qputenv("XDG_CONFIG_HOME", m_directory.filePath(QStringLiteral("config")).toUtf8()));
        QVERIFY(qunsetenv("GROQ_API_KEY"));
        QVERIFY(qunsetenv("GROQ_TTS_API_KEY"));
        QVERIFY(qunsetenv("BETTERFLASH_LLM_API_KEY"));
        QCoreApplication::setOrganizationName(QStringLiteral("BetterFlashTransferTest"));
        QCoreApplication::setApplicationName(QStringLiteral("Sender"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
    }

    void savedKeysTransferWithoutOverwriting() {
        const QString senderStore = m_directory.filePath(QStringLiteral("sender"));
        const QString receiverStore = m_directory.filePath(QStringLiteral("receiver"));
        QVERIFY(QDir().mkpath(senderStore));
        QVERIFY(QDir().mkpath(receiverStore));
        QVERIFY(qputenv("BF_TEST_KEYRING", senderStore.toUtf8()));
        ApiKeyRegistry sender;
        ApiKeyBinding *const source = sender.binding(QStringLiteral("language-model"), &sender);
        QVERIFY(source);
        source->setEndpoint(QStringLiteral("https://transfer-test.invalid/v1"));
        QTRY_VERIFY_WITH_TIMEOUT(!source->ownKeyId().isEmpty(), 5000);
        QVERIFY(source->saveKey(QStringLiteral("example-dummy-key")));
        QTRY_COMPARE_WITH_TIMEOUT(source->storageState(), QStringLiteral("saved"), 5000);
        const QVariantList choices = sender.transferableKeys();
        QCOMPARE(choices.size(), 1);
        const QVariantMap choice = choices.first().toMap();
        const QString id = choice.value(QStringLiteral("id")).toString();
        QString error;
        const QByteArray payload = sender.exportKeys({id}, &error);
        QVERIFY2(!payload.isEmpty(), qPrintable(error));
        QVERIFY(sender.exportKeys({id, id}, &error).isEmpty());
        QVERIFY(!error.isEmpty());

        const QVariantMap description{{QStringLiteral("source"), choice.value(QStringLiteral("source"))},
                                      {QStringLiteral("origin"), choice.value(QStringLiteral("origin"))}};
        const QVariantList approved{description};
        QCoreApplication::setApplicationName(QStringLiteral("Receiver"));
        QVERIFY(qputenv("BF_TEST_KEYRING", receiverStore.toUtf8()));
        ApiKeyRegistry receiver;
        QString state;
        QTRY_VERIFY_WITH_TIMEOUT(!(state = receiver.checkImport(approved)).startsWith(QStringLiteral("KEY_LOADING")), 5000);
        QVERIFY2(state.isEmpty(), qPrintable(state));
        const qsizetype originalCount = receiver.keyChoices().size();
        receiver.cancelImport();
        QCOMPARE(receiver.keyChoices().size(), originalCount);
        QTRY_VERIFY_WITH_TIMEOUT(!(state = receiver.checkImport(approved)).startsWith(QStringLiteral("KEY_LOADING")), 5000);
        QVERIFY2(state.isEmpty(), qPrintable(state));
        QCOMPARE(receiver.keyChoices().size(), originalCount);
        QVERIFY(!receiver.checkImport({description, description}).isEmpty());

        QJsonArray altered = QJsonDocument::fromJson(payload).array();
        QJsonObject record = altered.first().toObject();
        record.insert(QStringLiteral("origin"), QStringLiteral("https://other.invalid:443"));
        altered[0] = record;
        QVERIFY(receiver.importKeys(QJsonDocument(altered).toJson(QJsonDocument::Compact), approved, &error).isEmpty());
        QVERIFY(!error.isEmpty());
        QVERIFY(receiver.checkImport(approved).isEmpty());

        QVERIFY(qputenv("BF_TEST_FAIL_STORE", "1"));
        QVERIFY(receiver.importKeys(payload, approved, &error).isEmpty());
        QVERIFY(error.startsWith(QStringLiteral("KEY_TRANSFER_WRITE")));
        QVERIFY(!error.contains(QStringLiteral("example-dummy-key")));
        QCOMPARE(receiver.keyChoices().size(), originalCount);
        QVERIFY(qunsetenv("BF_TEST_FAIL_STORE"));
        QTRY_VERIFY_WITH_TIMEOUT(!(state = receiver.checkImport(approved)).startsWith(QStringLiteral("KEY_LOADING")), 5000);
        QVERIFY2(state.isEmpty(), qPrintable(state));

        const QStringList completed = receiver.importKeys(payload, approved, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(completed.size(), 1);
        QVERIFY(receiver.checkImport(approved).startsWith(QStringLiteral("KEY_TRANSFER_CONFLICT")));
        ApiKeyBinding *const destination = receiver.binding(QStringLiteral("language-model"), &receiver);
        QVERIFY(destination);
        destination->setEndpoint(QStringLiteral("https://transfer-test.invalid/v1"));
        QCOMPARE(destination->key(), QStringLiteral("example-dummy-key"));
        QCOMPARE(destination->storageState(), QStringLiteral("saved"));

        ApiKeyBinding *const empty = receiver.binding(QStringLiteral("web-search"), &receiver);
        QVERIFY(empty);
        empty->setEndpoint(QStringLiteral("https://second-transfer.invalid/v1"));
        QTRY_COMPARE_WITH_TIMEOUT(empty->storageState(), QStringLiteral("missing"), 5000);
        const QVariantMap second{{QStringLiteral("source"), QStringLiteral("web-search")},
                                 {QStringLiteral("origin"), QStringLiteral("https://second-transfer.invalid:443")}};
        const QByteArray secondPayload = QJsonDocument(QJsonArray{QJsonObject{
            {QStringLiteral("source"), QStringLiteral("web-search")},
            {QStringLiteral("origin"), QStringLiteral("https://second-transfer.invalid:443")},
            {QStringLiteral("key"), QStringLiteral("second-dummy-key")}}}).toJson(QJsonDocument::Compact);
        QVERIFY(receiver.checkImport({second}).isEmpty());
        QVERIFY(qputenv("BF_TEST_FAIL_STORE", "1"));
        QVERIFY(receiver.importKeys(secondPayload, {second}, &error).isEmpty());
        QVERIFY(error.startsWith(QStringLiteral("KEY_TRANSFER_WRITE")));
        QVERIFY(!empty->hasKey());
        QCOMPARE(empty->storageState(), QStringLiteral("missing"));
        QVERIFY(qunsetenv("BF_TEST_FAIL_STORE"));
    }
};

QTEST_GUILESS_MAIN(ApiKeyTransferTest)
#include "api_key_transfer_test.moc"
