#include "render/MarkdownView.h"

#include <QCryptographicHash>
#include <QBuffer>
#include <QDir>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QtTest>

class RenderTest final : public QObject {
    Q_OBJECT
private:
    void style(MarkdownView &view) {
        view.setWidth(640);
        view.setForeground(QColor(QStringLiteral("#f7eee8")));
        view.setCodeBackground(QColor(QStringLiteral("#211722")));
        view.setAccent(QColor(QStringLiteral("#e7a17d")));
    }
private slots:
    void touchSwipeScrollsSelectableMarkdown() {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nFlickable { width: 320; height: 240; clip: true }", QUrl());
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        QQuickWindow window;
        window.resize(320, 240);
        auto *const flickable = qobject_cast<QQuickItem *>(component.create());
        QVERIFY(flickable);
        flickable->setParentItem(window.contentItem());
        flickable->setParent(&window);
        auto *const content = flickable->property("contentItem").value<QQuickItem *>();
        QVERIFY(content);
        MarkdownView view(content);
        style(view);
        view.setWidth(320);
        view.setSelectable(true);
        view.setMarkdown(QStringLiteral("Long readable card details with enough words to scroll.\n\n").repeated(30));
        QTRY_VERIFY(view.implicitHeight() > 480);
        view.setHeight(view.implicitHeight());
        QVERIFY(flickable->setProperty("contentHeight", view.height()));
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QPointingDevice *const touchscreen = QTest::createTouchDevice();
        QTest::touchEvent(&window, touchscreen).press(0, QPoint(140, 180), &window);
        QTest::qWait(30);
        QTest::touchEvent(&window, touchscreen).move(0, QPoint(140, 140), &window);
        QTest::qWait(30);
        QTest::touchEvent(&window, touchscreen).move(0, QPoint(140, 80), &window);
        QTest::qWait(30);
        QTest::touchEvent(&window, touchscreen).release(0, QPoint(140, 80), &window);
        QTRY_VERIFY(flickable->property("contentY").toReal() > 0);
        QVERIFY(!view.hasSelection());
        QVERIFY(QMetaObject::invokeMethod(flickable, "cancelFlick"));
        QVERIFY(flickable->setProperty("contentY", 0));
        QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
        QTest::mouseMove(&window, QPoint(240, 100), 30);
        QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, QPoint(240, 100));
        QVERIFY(view.hasSelection());
        QCOMPARE(flickable->property("contentY").toReal(), 0);
    }
    void rendersMarkdownCodeAndMath() {
        QTest::failOnWarning(QRegularExpression(QStringLiteral("render glyph failed.*")));
        MarkdownView view;
        style(view);
        view.setMarkdown(QStringLiteral("# Formula\n\n$\\frac{a+b}{2}$\n\n$$\\sum_{i=1}^{n} i=\\frac{n(n+1)}{2}$$\n\n```cpp\nconst int count = 4;\n```"));
        QTRY_VERIFY_WITH_TIMEOUT(view.implicitHeight() > 80, 10000);
        QVERIFY2(view.renderError().isEmpty(), qPrintable(view.renderError()));
        QImage output(640, qCeil(view.implicitHeight()), QImage::Format_ARGB32_Premultiplied);
        output.fill(Qt::transparent);
        QPainter painter(&output);
        view.paint(&painter);
        painter.end();
        const QString artifactDirectory = qEnvironmentVariable("BETTERFLASH_TEST_ARTIFACT_DIR");
        if (!artifactDirectory.isEmpty()) {
            QDir().mkpath(artifactDirectory);
            QVERIFY(output.save(artifactDirectory + QStringLiteral("/markdown-render.png")));
        }
        bool painted = false;
        for (int y = 0; y < output.height() && !painted; ++y)
            for (int x = 0; x < output.width(); ++x)
                if (qAlpha(output.pixel(x, y)) > 0) { painted = true; break; }
        QVERIFY(painted);
    }
    void fencesDoNotInterpretMath() {
        MarkdownView view;
        style(view);
        view.setMarkdown(QStringLiteral("```python\nprice = '$\\frac{$'\n```"));
        QTRY_VERIFY(view.implicitHeight() > 0);
        QVERIFY(view.renderError().isEmpty());
    }
    void clozePreviewIsOptInAndFormatsAnswers() {
        MarkdownView view;
        style(view);
        const QString source = QStringLiteral("A [cloze1:first answer] and [cloze2:numbered answer|hint].");
        view.setMarkdown(source);
        QTRY_VERIFY_WITH_TIMEOUT(view.implicitHeight() > 0, 10000);
        QVERIFY(!view.clozePreview());
        QVERIFY(view.renderError().isEmpty());
        const auto render = [&view] {
            QImage image(640, qCeil(view.implicitHeight()), QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            view.paint(&painter);
            painter.end();
            return image;
        };
        const QImage ordinary = render();

        view.setClozePreview(true);
        QTRY_VERIFY_WITH_TIMEOUT(ordinary != render(), 10000);
        QVERIFY(view.renderError().isEmpty());
        const QImage preview = render();
        QVERIFY(ordinary.size() == preview.size());
        QVERIFY(ordinary != preview);
    }
    void clozePreviewPreservesMarkdownLinksEscapesCodeAndMath() {
        MarkdownView view;
        style(view);
        view.setClozePreview(true);
        view.setMarkdown(QStringLiteral(
            "**[cloze1:bold answer]**\n\n"
            "Escaped [cloze2:literal \\[and\\] brackets]\n\n"
            "`[cloze3:inline code]`\n\n"
            "[before link](https://example.com) [cloze4:hidden] after\n\n"
            "$[cloze5:a]+[cloze6:b]$\n\n"
            "$$\\frac{[cloze7:a]}{[cloze8:b]}$$\n\n"
            "```cpp\nconst auto value = [cloze9:answer];\n```"));
        QTRY_VERIFY_WITH_TIMEOUT(view.implicitHeight() > 100, 10000);
        QVERIFY2(view.renderError().isEmpty(), qPrintable(view.renderError()));
        QImage output(640, qCeil(view.implicitHeight()), QImage::Format_ARGB32_Premultiplied);
        output.fill(Qt::transparent);
        QPainter painter(&output);
        view.paint(&painter);
        painter.end();
        bool painted = false;
        for (int y = 0; y < output.height() && !painted; ++y)
            for (int x = 0; x < output.width(); ++x)
                if (qAlpha(output.pixel(x, y)) != 0) { painted = true; break; }
        QVERIFY(painted);
    }
    void largeClozePreviewReportsHighlightLimitWithoutBlockingRendering() {
        MarkdownView view;
        style(view);
        view.setClozePreview(true);
        view.setMarkdown(QStringLiteral("[cloze1:answer] ").repeated(1000));
        QTRY_VERIFY_WITH_TIMEOUT(view.implicitHeight() > 0, 10000);
        QVERIFY(view.renderError().startsWith(QStringLiteral("CLOZE_PREVIEW_LIMIT:")));
    }
    void invalidClozePreviewLeavesDraftRenderableAndReportsCause() {
        MarkdownView view;
        style(view);
        view.setClozePreview(true);
        view.setMarkdown(QStringLiteral("Draft [cloze1:unfinished"));
        QTRY_VERIFY_WITH_TIMEOUT(view.renderError().startsWith(QStringLiteral("CLOZE_PREVIEW:")), 10000);
        QImage output(640, qCeil(view.implicitHeight()), QImage::Format_ARGB32_Premultiplied);
        output.fill(Qt::transparent);
        QPainter painter(&output);
        view.paint(&painter);
        painter.end();
        bool painted = false;
        for (int y = 0; y < output.height() && !painted; ++y)
            for (int x = 0; x < output.width(); ++x)
                if (qAlpha(output.pixel(x, y)) != 0) { painted = true; break; }
        QVERIFY(painted);

        view.setMarkdown(QStringLiteral("Draft [cloze1:finished]."));
        QTRY_VERIFY_WITH_TIMEOUT(view.renderError().isEmpty(), 10000);
    }
    void formulaGlyphsAreVisible() {
        QTest::failOnWarning(QRegularExpression(QStringLiteral("render glyph failed.*")));
        MarkdownView view; style(view);
        view.setMarkdown(QStringLiteral("$\\frac{a+b}{2}$"));
        QTRY_VERIFY(view.implicitHeight() > 0);
        QVERIFY(view.renderError().isEmpty());
        QImage output(640, qCeil(view.implicitHeight()), QImage::Format_ARGB32_Premultiplied);
        output.fill(Qt::transparent);
        QPainter painter(&output); view.paint(&painter); painter.end();
        int pixels = 0;
        for (int y = 0; y < output.height(); ++y)
            for (int x = 0; x < output.width(); ++x) pixels += qAlpha(output.pixel(x, y)) > 0 ? 1 : 0;
        QVERIFY(pixels > 50);
    }
    void rejectsCorruptImagesAndLinkedMediaRoots() {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        const QString name = QStringLiteral("a").repeated(64) + QStringLiteral(".png");
        QImage image(40, 20, QImage::Format_RGB32); image.fill(Qt::green);
        QVERIFY(image.save(directory.filePath(name)));
        MarkdownView view; style(view); view.setMediaRoot(directory.path());
        view.setMarkdown(QStringLiteral("![corrupted](media:%1)").arg(name));
        QTRY_VERIFY(view.renderError().startsWith(QStringLiteral("IMAGE_INTEGRITY")));
        const QString link = directory.filePath(QStringLiteral("linked"));
        QVERIFY(QFile::link(directory.path(), link));
        view.setMediaRoot(link);
        view.setMarkdown(QStringLiteral("![linked](media:%1)").arg(name));
        QTRY_VERIFY(view.renderError().startsWith(QStringLiteral("IMAGE_PATH")));
    }
    void rejectsExternalAndArbitraryLocalImageResources() {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        const QString path = directory.filePath(QStringLiteral("private.png"));
        QImage image(40, 20, QImage::Format_RGB32); image.fill(Qt::green);
        QVERIFY(image.save(path));
        for (const QString &url : {QUrl::fromLocalFile(path).toString(), QStringLiteral("https://127.0.0.1/private.png"),
                                 QStringLiteral("data:image/png;base64,AAAA")}) {
            MarkdownView view; style(view);
            view.setMarkdown(QStringLiteral("![external](%1)").arg(url));
            QTRY_VERIFY(view.renderError().startsWith(QStringLiteral("IMAGE_SOURCE")));
            QImage output(640, qCeil(view.implicitHeight()), QImage::Format_ARGB32_Premultiplied);
            output.fill(Qt::transparent);
            QPainter painter(&output); view.paint(&painter); painter.end();
            bool exposed = false;
            for (int y = 0; y < output.height() && !exposed; ++y)
                for (int x = 0; x < output.width(); ++x)
                    if (QColor::fromRgba(output.pixel(x, y)) == QColor(Qt::green)) { exposed = true; break; }
            QVERIFY(!exposed);
        }
    }
    void rendersStoredImagesAndRejectsTraversal() {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        QImage image(200, 120, QImage::Format_RGB32);
        image.fill(QColor(QStringLiteral("#4f925a")));
        QByteArray bytes;
        QBuffer buffer(&bytes);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QVERIFY(image.save(&buffer, "PNG"));
        const QString name = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()) + QStringLiteral(".png");
        QVERIFY(image.save(temporary.filePath(name)));
        MarkdownView view;
        style(view);
        view.setMediaRoot(temporary.path());
        view.setMarkdown(QStringLiteral("![diagram](media:%1)").arg(name));
        QTRY_VERIFY(view.implicitHeight() >= 120);
        QVERIFY2(view.renderError().isEmpty(), qPrintable(view.renderError()));
        view.setMarkdown(QStringLiteral("![invalid](media:../private.png)"));
        QTRY_VERIFY(view.renderError().startsWith(QStringLiteral("IMAGE_PATH")));
    }
    void longContentReflowsAtNarrowWidths() {
        MarkdownView view;
        style(view);
        view.setMarkdown(QStringLiteral("A short readable phrase with enough words to reflow.\n\n").repeated(15));
        QTRY_VERIFY(view.implicitHeight() > 100);
        const qreal wideHeight = view.implicitHeight();
        view.setWidth(200);
        QTRY_VERIFY(view.implicitHeight() > wideHeight);
    }
};

QTEST_MAIN(RenderTest)
#include "render_test.moc"
