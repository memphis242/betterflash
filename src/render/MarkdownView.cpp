#include "MarkdownView.h"
#include "CodeRendering.h"
#include "core/cardmodel.h"

#include <QAbstractTextDocumentLayout>
#include <QCache>
#include <QCryptographicHash>
#include <QClipboard>
#include <QCursor>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QImage>
#include <QImageReader>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMouseEvent>
#include <QBuffer>
#include <QPainter>
#include <QRegularExpression>
#include <QStringList>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocumentFragment>
#include <QTextImageFormat>
#include <QTextList>
#include <QTextLayout>
#include <QTextFrame>
#include <QBitArray>
#include <QUuid>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <memory>

#include <latex.h>
#include <platform/qt/graphic_qt.h>

static void initializeMathResource() { Q_INIT_RESOURCE(math_assets); }

namespace {
bool touchMouseEvent(const QMouseEvent &event) {
    const QPointingDevice *const device = event.pointingDevice();
    return (device && device->type() == QInputDevice::DeviceType::TouchScreen)
        || event.source() != Qt::MouseEventNotSynthesized;
}

QString initializeMath() {
    Q_ASSERT(QThread::currentThread() == qApp->thread());
    static QString result;
    static bool initialized = false;
    if (initialized)
        return result;
    initializeMathResource();
    const QString directory = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
        + QStringLiteral("/tex/0e3707f6");
    QDirIterator files(QStringLiteral(":/tex"), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (files.hasNext()) {
        const QString resource = files.next();
        const QString output = directory + QLatin1Char('/') + resource.mid(QStringLiteral(":/tex/").size());
        if (QFile::exists(output))
            continue;
        if (!QDir().mkpath(QFileInfo(output).absolutePath()))
            return QStringLiteral("MATH_STORAGE: Cannot prepare formula fonts in %1.").arg(directory);
        QFile source(resource);
        QSaveFile destination(output);
        if (!source.open(QIODevice::ReadOnly) || !destination.open(QIODevice::WriteOnly)
            || destination.write(source.readAll()) < 0 || !destination.commit())
            return QStringLiteral("MATH_STORAGE: Cannot write formula resources in %1.").arg(directory);
    }
    try {
        tex::LaTeX::init(directory.toStdString());
        initialized = true;
    } catch (const std::exception &error) {
        result = QStringLiteral("MATH_INIT: %1").arg(QString::fromUtf8(error.what()));
    }
    return result;
}

QImage renderMath(const QString &formula, const QColor &foreground, const qreal size, const int width) {
    Q_ASSERT(width > 0 && size > 0);
    static QCache<QString, QImage> cache(8 * 1024);
    const QString key = formula + QLatin1Char('|') + foreground.name(QColor::HexArgb)
        + QString::number(size) + QLatin1Char('|') + QString::number(width);
    if (const QImage *image = cache.object(key))
        return *image;
    const QString mathError = initializeMath();
    if (!mathError.isEmpty())
        throw std::runtime_error(mathError.toStdString());
    if (formula.size() > 8192)
        throw std::runtime_error("MATH_SIZE: A formula must be shorter than 8192 characters.");
    const std::unique_ptr<tex::TeXRender> render(tex::LaTeX::parse(formula.toStdWString(), width,
        static_cast<float>(size), 5.0F, foreground.rgba()));
    const int imageWidth = std::clamp(render->getWidth() + 8, 1, 4096);
    const int imageHeight = std::clamp(render->getHeight() + 8, 1, 4096);
    QImage image(imageWidth * 2, imageHeight * 2, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(2.0);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    tex::Graphics2D_qt graphics(&painter);
    render->draw(graphics, 4, 4);
    painter.end();
    cache.insert(key, new QImage(image), std::max(1, static_cast<int>(image.sizeInBytes() / 1024)));
    return image;
}


}

MarkdownView::MarkdownView(QQuickItem *parent) : QQuickPaintedItem(parent), m_document(this), m_selection(&m_document) {
    setAntialiasing(true);
    setAcceptedMouseButtons(Qt::NoButton);
    m_document.setUndoRedoEnabled(false);
    m_document.setDocumentMargin(0);
    connect(this, &QQuickItem::visibleChanged, this, [this] {
        m_requestedCodeKeys.clear();
        if (!isVisible()) CodeRendering::instance()->setVisibleSources(this, {});
        scheduleRender();
    });
    connect(this, &QQuickItem::windowChanged, this, &MarkdownView::scheduleRender);
    connect(CodeRendering::instance(), &CodeRendering::semanticCapacityAvailable, this, [this] {
        if (isVisible() && m_waitingForCodeCapacity) scheduleRender();
    });
    connect(CodeRendering::instance(), &CodeRendering::changed, this, [this] {
        m_requestedCodeKeys.clear();
        scheduleRender();
    });
    connect(CodeRendering::instance(), &CodeRendering::tokensReady, this, [this](const QString &key) {
        if (m_codeKeys.contains(key)) scheduleRender();
    });
}
void MarkdownView::setDarkMode(const bool dark) {
    if (m_darkMode == dark) return;
    m_darkMode = dark;
    emit styleChanged();
    scheduleRender();
}
void MarkdownView::setMarkdown(const QString &markdown) {
    if (m_markdown == markdown) return;
    m_markdown = markdown;
    clearSelection();
    m_requestedCodeKeys.clear();
    CodeRendering::instance()->setVisibleSources(this, {});
    m_imageErrors.clear();
    emit markdownChanged();
    scheduleRender();
}
void MarkdownView::setRecalledParts(const QVariantList &parts) {
    if (parts == m_recalledParts) return;
    const bool changedCount = parts.size() != m_recalledParts.size();
    m_recalledParts = parts;
    emit recalledPartsChanged();
    if (changedCount) scheduleRender();
    else update();
}

int MarkdownView::partAt(const QPointF &point) const {
    if (m_scheduled || m_recalledParts.isEmpty()) return -1;
    const int position = m_document.documentLayout()->hitTest(point, Qt::ExactHit);
    for (int index = 0; index < m_partRanges.size(); ++index) {
        const QTextCursor &range = m_partRanges.at(index);
        if (position >= range.selectionStart() && position < range.selectionEnd()) return index;
    }
    return -1;
}

void MarkdownView::setSelectable(const bool enabled) {
    if (m_selectable == enabled) return;
    m_selectable = enabled;
    m_selecting = false;
    setKeepMouseGrab(false);
    setAcceptedMouseButtons(enabled ? Qt::LeftButton | Qt::RightButton : Qt::NoButton);
    setActiveFocusOnTab(enabled);
    if (enabled) setCursor(QCursor(Qt::IBeamCursor));
    else { unsetCursor(); clearSelection(); }
    emit selectableChanged();
}
void MarkdownView::setSelectionBackground(const QColor &color) {
    if (m_selectionBackground == color) return;
    m_selectionBackground = color;
    emit styleChanged(); update();
}
void MarkdownView::setSelectionForeground(const QColor &color) {
    if (m_selectionForeground == color) return;
    m_selectionForeground = color;
    emit styleChanged(); update();
}
void MarkdownView::setSelection(const QTextCursor &cursor) {
    Q_ASSERT(cursor.document() == &m_document);
    if (m_selection.position() == cursor.position() && m_selection.anchor() == cursor.anchor()) return;
    m_selection = cursor;
    emit selectionChanged(); update();
}
void MarkdownView::clearSelection() {
    m_selecting = false;
    setKeepMouseGrab(false);
    setSelection(QTextCursor(&m_document));
}
int MarkdownView::textPosition(const QPointF &point) const {
    return std::clamp(m_document.documentLayout()->hitTest(point, Qt::FuzzyHit), 0, m_document.characterCount() - 1);
}
void MarkdownView::selectAll() {
    if (!m_selectable) return;
    forceActiveFocus(Qt::ShortcutFocusReason);
    QTextCursor cursor(&m_document);
    cursor.select(QTextCursor::Document);
    setSelection(cursor);
}
void MarkdownView::copySelection() const {
    if (!m_selectable || !m_selection.hasSelection()) return;
    class CopyDocument final : public QTextDocument {
    protected:
        QVariant loadResource(int, const QUrl &) override { return QImage(); }
    } document;
    document.setLayoutEnabled(false);
    QTextCursor copied(&document);
    copied.insertFragment(QTextDocumentFragment(m_selection));
    struct ImageText { int position = 0; int length = 0; QString alternative; };
    QList<struct ImageText> images;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (!fragment.charFormat().isImageFormat()) continue;
            const QString alternative = fragment.charFormat().property(QTextFormat::ImageAltText).toString();
            images.append({fragment.position(), fragment.length(), alternative.isEmpty() ? QStringLiteral("[image]") : alternative});
        }
    }
    for (auto it = images.crbegin(); it != images.crend(); ++it) {
        copied.setPosition(it->position);
        copied.setPosition(it->position + it->length, QTextCursor::KeepAnchor);
        copied.insertText(it->alternative.repeated(it->length), QTextCharFormat{});
    }
    QClipboard *const clipboard = QGuiApplication::clipboard();
    Q_ASSERT(clipboard);
    clipboard->setText(document.toPlainText());
}
void MarkdownView::mousePressEvent(QMouseEvent *event) {
    if (!m_selectable || touchMouseEvent(*event)) { event->ignore(); return; }
    forceActiveFocus(Qt::MouseFocusReason);
    if (event->button() == Qt::RightButton) {
        emit contextMenuRequested(event->position().x(), event->position().y());
        event->accept(); return;
    }
    if (event->button() != Qt::LeftButton) { event->ignore(); return; }
    QTextCursor cursor = m_selection;
    cursor.setPosition(textPosition(event->position()), event->modifiers().testFlag(Qt::ShiftModifier) ? QTextCursor::KeepAnchor : QTextCursor::MoveAnchor);
    setSelection(cursor);
    m_selecting = true;
    setKeepMouseGrab(true);
    event->accept();
}
void MarkdownView::mouseMoveEvent(QMouseEvent *event) {
    if (!m_selectable || !m_selecting || touchMouseEvent(*event)) { event->ignore(); return; }
    QTextCursor cursor = m_selection;
    cursor.setPosition(textPosition(event->position()), QTextCursor::KeepAnchor);
    setSelection(cursor);
    event->accept();
}
void MarkdownView::mouseReleaseEvent(QMouseEvent *event) {
    if (touchMouseEvent(*event)) { event->ignore(); return; }
    m_selecting = false;
    setKeepMouseGrab(false);
    event->setAccepted(m_selectable);
}
void MarkdownView::mouseDoubleClickEvent(QMouseEvent *event) {
    if (!m_selectable || event->button() != Qt::LeftButton || touchMouseEvent(*event)) { event->ignore(); return; }
    QTextCursor cursor(&m_document);
    cursor.setPosition(textPosition(event->position()));
    cursor.select(QTextCursor::WordUnderCursor);
    setSelection(cursor);
    event->accept();
}
void MarkdownView::mouseUngrabEvent() { m_selecting = false; setKeepMouseGrab(false); }
void MarkdownView::keyPressEvent(QKeyEvent *event) {
    if (!m_selectable) { event->ignore(); return; }
    if (event->matches(QKeySequence::Copy)) { copySelection(); event->accept(); return; }
    if (event->matches(QKeySequence::SelectAll)) { selectAll(); event->accept(); return; }
    QTextCursor::MoveOperation operation = QTextCursor::NoMove;
    const bool control = event->modifiers().testFlag(Qt::ControlModifier);
    switch (event->key()) {
    case Qt::Key_Left: operation = control ? QTextCursor::PreviousWord : QTextCursor::Left; break;
    case Qt::Key_Right: operation = control ? QTextCursor::NextWord : QTextCursor::Right; break;
    case Qt::Key_Up: operation = QTextCursor::Up; break;
    case Qt::Key_Down: operation = QTextCursor::Down; break;
    case Qt::Key_Home: operation = control ? QTextCursor::Start : QTextCursor::StartOfLine; break;
    case Qt::Key_End: operation = control ? QTextCursor::End : QTextCursor::EndOfLine; break;
    default: event->ignore(); return;
    }
    QTextCursor cursor = m_selection;
    const bool moved = cursor.movePosition(operation, event->modifiers().testFlag(Qt::ShiftModifier) ? QTextCursor::KeepAnchor : QTextCursor::MoveAnchor);
    if (moved) setSelection(cursor);
    event->accept();
}
void MarkdownView::setForeground(const QColor &color) {
    if (m_foreground == color) return;
    m_foreground = color;
    emit styleChanged(); scheduleRender();
}
void MarkdownView::setCodeBackground(const QColor &color) {
    if (m_codeBackground == color) return;
    m_codeBackground = color;
    emit styleChanged(); scheduleRender();
}
void MarkdownView::setAccent(const QColor &color) {
    if (m_accent == color) return;
    m_accent = color;
    emit styleChanged(); scheduleRender();
}
void MarkdownView::setBaseFontSize(const qreal size) {
    const qreal bounded = std::clamp(size, 12.0, 64.0);
    if (qFuzzyCompare(m_baseFontSize, bounded)) return;
    m_baseFontSize = bounded;
    emit styleChanged(); scheduleRender();
}
void MarkdownView::setMediaRoot(const QString &directory) {
    if (m_mediaRoot == directory) return;
    m_mediaRoot = directory;
    m_images.clear();
    m_imageErrors.clear();
    emit styleChanged(); scheduleRender();
}
void MarkdownView::setClozePreview(const bool enabled) {
    if (m_clozePreview == enabled) return;
    m_clozePreview = enabled;
    clearSelection();
    emit styleChanged(); scheduleRender();
}
void MarkdownView::reportImageError(const QString &message) {
    if (m_renderError == message) return;
    m_renderError = message;
    emit renderErrorChanged();
}
QVariant MarkdownView::loadImage(const QUrl &url) {
    const QString name = url.toString();
    if (const QImage *const image = m_images.object(name)) return *image;
    if (m_imageErrors.contains(name)) { reportImageError(m_imageErrors.value(name)); return {}; }
    const auto decode = [](const QByteArray &data) -> QImage {
        QBuffer buffer;
        buffer.setData(data);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer);
        reader.setDecideFormatFromContent(true);
        const QSize size = reader.size();
        if (!size.isValid() || static_cast<qint64>(size.width()) * size.height() > 32000000) return {};
        reader.setAutoTransform(true);
        if (size.width() > 1600 || size.height() > 1600)
            reader.setScaledSize(size.scaled(QSize(1600, 1600), Qt::KeepAspectRatio));
        return reader.read();
    };
    if (url.scheme() == QStringLiteral("media")) {
        const QString fileName = name.mid(6);
        static const QRegularExpression valid(QStringLiteral("^[a-f0-9]{64}\\.(png|jpg|jpeg|webp|gif)$"));
        const QString path = QDir(m_mediaRoot).filePath(fileName);
        if (m_mediaRoot.isEmpty() || !valid.match(fileName).hasMatch()
            || QFileInfo(m_mediaRoot).isSymLink() || QFileInfo(path).isSymLink()) {
            reportImageError(QStringLiteral("IMAGE_PATH: Attach an image using the editor's image control.")); return {};
        }
        QFile source(path);
        if (!QFileInfo(path).isFile() || !source.open(QIODevice::ReadOnly) || source.size() <= 0 || source.size() > 20 * 1024 * 1024) {
            reportImageError(QStringLiteral("IMAGE_MISSING: Sync or import the collection's images, then reopen the card.")); return {};
        }
        const QByteArray bytes = source.read(20 * 1024 * 1024 + 1);
        if (bytes.size() > 20 * 1024 * 1024
            || QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()) != fileName.left(64)) {
            reportImageError(QStringLiteral("IMAGE_INTEGRITY: The attached image does not match its filename. Restore it from a backup or sync the collection.")); return {};
        }
        const QImage image = decode(bytes);
        if (image.isNull()) { reportImageError(QStringLiteral("IMAGE_DECODE: Attach a readable PNG, JPEG, WebP, or GIF.")); return {}; }
        m_images.insert(name, new QImage(image), static_cast<int>(image.sizeInBytes()));
        return image;
    }
    reportImageError(QStringLiteral("IMAGE_SOURCE: Attach a local copy using the editor's image control. Only collection images are rendered."));
    return {};
}
void MarkdownView::geometryChange(const QRectF &current, const QRectF &previous) {
    QQuickPaintedItem::geometryChange(current, previous);
    if (!qFuzzyCompare(current.width(), previous.width())) scheduleRender();
}
void MarkdownView::scheduleRender() {
    if (m_scheduled) return;
    m_scheduled = true;
    QTimer::singleShot(0, this, [this] { m_scheduled = false; rebuild(); });
}
void MarkdownView::rebuild() {
    if (width() <= 0 || !m_foreground.isValid()) return;
    const int selectionAnchor = m_selection.anchor();
    const int selectionPosition = m_selection.position();
    if (!m_renderError.isEmpty()) { m_renderError.clear(); emit renderErrorChanged(); }
    const qreal documentWidth = std::max(1.0, width());
    QFont font(QStringLiteral("IBM Plex Mono"));
    font.setPixelSize(qRound(m_baseFontSize));
    m_document.setDefaultFont(font);
    QTextOption textOptions;
    textOptions.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    m_document.setDefaultTextOption(textOptions);
    m_document.setTextWidth(documentWidth);

    constexpr int codeFrameProperty = QTextFormat::UserProperty + 1;
    using CodeTheme = KSyntaxHighlighting::Theme;
    CodeRendering *const rendering = CodeRendering::instance();
    const CodeTheme codeTheme = rendering->theme(m_darkMode);
    const QColor codeSurface(codeTheme.editorColor(CodeTheme::BackgroundColor));
    const QColor codeInk = CodeRendering::readableColor(QColor(codeTheme.textColor(CodeTheme::Normal)), codeSurface);
    m_codeKeys.clear();
    struct Formula { QString marker; QString source; QList<int> clozeGroups; };
    struct ClozeRange { int start = 0; int length = 0; int group = 1; };
    struct Fence {
        QString marker;
        QString language;
        QString source;
        QList<struct ClozeRange> clozeRanges;
        QString markerBefore;
        QString markerAfter;
    };
    QList<struct Formula> formulas;
    QList<struct Fence> fences;
    QSet<QString> absorbedClozeMarkers;
    const QString markerPrefix = QStringLiteral("BF") + QUuid::createUuid().toString(QUuid::Id128);
    QString markdown;
    static const QRegularExpression mathPattern(QStringLiteral(R"((?<!\\)(\$\$[\s\S]+?\$\$|\$(?!\s|\$)[^\n$]+?\$|\\\[[\s\S]+?\\\]|\\\([^\n]+?\\\)))"));
    static const QRegularExpression inlinePattern(QStringLiteral(R"((?<!\\)(`+)(?!`)[\s\S]*?\1(?!`))"));
    static const QRegularExpression fencePattern(QStringLiteral(R"(^ {0,3}(`{3,}|~{3,})(.*)$)"));
    Q_ASSERT(mathPattern.isValid() && inlinePattern.isValid() && fencePattern.isValid());
    QString sourceMarkdown = m_markdown.left(256 * 1024);
    m_partRanges.clear();
    const QString partDelimiter = m_recalledParts.isEmpty() ? QString{} : markerPrefix + QStringLiteral("PART");
    sourceMarkdown = betterflash::model::parseAnswerParts(sourceMarkdown, partDelimiter).markdown;
    sourceMarkdown.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    sourceMarkdown.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    struct ClozeMarker { QString start; QString end; int group = 1; };
    QList<struct ClozeMarker> clozeMarkers;
    const QString clozeMarkerPrefix = QStringLiteral("BF") + QUuid::createUuid().toString(QUuid::Id128);
    QString error;
    if (m_clozePreview && !sourceMarkdown.trimmed().isEmpty()) {
        const auto parsedCloze = betterflash::model::parseCloze(sourceMarkdown);
        if (!parsedCloze) {
            error = QStringLiteral("CLOZE_PREVIEW: %1 Finish or correct the cloze marker to see its preview.")
                        .arg(parsedCloze.error());
        } else if (parsedCloze->size() > 256) {
            error = QStringLiteral("CLOZE_PREVIEW_LIMIT: This card has %1 cloze spans; a preview can highlight at most 256. Split the card into smaller notes to preview the hidden spans.")
                        .arg(parsedCloze->size());
        } else {
            clozeMarkers.reserve(parsedCloze->size());
            for (qsizetype index = parsedCloze->size(); index > 0; --index) {
                const struct betterflash::model::ClozePart &part = parsedCloze->at(index - 1);
                Q_ASSERT(part.start >= 0 && part.length > 0 && part.start + part.length <= sourceMarkdown.size());
                const QString startMarker = QStringLiteral("(.%1START%2.)").arg(clozeMarkerPrefix).arg(index - 1);
                const QString endMarker = QStringLiteral("(.%1END%2.)").arg(clozeMarkerPrefix).arg(index - 1);
                Q_ASSERT(part.answerStart >= part.start && part.answerLength > 0
                         && part.answerStart + part.answerLength <= part.start + part.length);
                const QString answer = sourceMarkdown.mid(part.answerStart, part.answerLength);
                const QString replacement = startMarker + answer + endMarker;
                sourceMarkdown.replace(part.start, part.length, replacement);
                clozeMarkers.prepend({startMarker, endMarker, part.group});
            }
        }
    }
    const QStringList lines = sourceMarkdown.split(QLatin1Char('\n'));
    QString prose;
    const auto flushProse = [&] {
        QBitArray codeCharacters(prose.size());
        auto inlineMatches = inlinePattern.globalMatch(prose);
        while (inlineMatches.hasNext()) {
            const auto match = inlineMatches.next();
            codeCharacters.fill(true, match.capturedStart(), match.capturedEnd());
        }
        qsizetype previous = 0;
        auto matches = mathPattern.globalMatch(prose);
        while (matches.hasNext() && formulas.size() < 200) {
            const auto match = matches.next();
            bool inCode = false;
            for (qsizetype position = match.capturedStart(); position < match.capturedEnd(); ++position) {
                if (codeCharacters.testBit(position)) { inCode = true; break; }
            }
            if (inCode) continue;
            const QString marker = markerPrefix + QStringLiteral("MATH%1TOKEN").arg(formulas.size());
            const qsizetype formulaStart = match.capturedStart();
            const qsizetype formulaEnd = match.capturedEnd();
            QStringList movedStarts;
            QStringList movedEnds;
            QList<int> clozeGroups;
            QString formulaSource = match.captured();
            for (const struct ClozeMarker &cloze : clozeMarkers) {
                const qsizetype startPosition = prose.indexOf(cloze.start);
                const qsizetype endPosition = prose.indexOf(cloze.end);
                const bool startInside = startPosition >= formulaStart && startPosition < formulaEnd;
                const bool endInside = endPosition >= formulaStart && endPosition < formulaEnd;
                const bool overlaps = startPosition >= 0 && endPosition >= 0
                    && startPosition < formulaEnd && endPosition + cloze.end.size() > formulaStart;
                if (overlaps && !clozeGroups.contains(cloze.group)) clozeGroups.append(cloze.group);
                if (startInside) {
                    formulaSource.remove(formulaSource.indexOf(cloze.start), cloze.start.size());
                    if (!endInside) movedStarts.append(cloze.start);
                }
                if (endInside) {
                    formulaSource.remove(formulaSource.indexOf(cloze.end), cloze.end.size());
                    if (!startInside) movedEnds.append(cloze.end);
                }
                if (startInside && endInside) {
                    absorbedClozeMarkers.insert(cloze.start);
                    absorbedClozeMarkers.insert(cloze.end);
                }
            }
            markdown += prose.mid(previous, formulaStart - previous) + movedStarts.join(QString{}) + marker
                + movedEnds.join(QString{});
            formulas.append({marker, formulaSource, clozeGroups});
            previous = match.capturedEnd();
        }
        markdown += prose.mid(previous);
        prose.clear();
    };
    for (qsizetype lineIndex = 0; lineIndex < lines.size(); ++lineIndex) {
        const QString &line = lines.at(lineIndex);
        const auto opening = fencePattern.match(line);
        if (!opening.hasMatch() || (opening.captured(1).startsWith(QLatin1Char('`')) && opening.captured(2).contains(QLatin1Char('`')))) {
            prose += line + QLatin1Char('\n');
            continue;
        }
        flushProse();
        const QString delimiter = opening.captured(1);
        const QString marker = markerPrefix + QStringLiteral("CODE%1TOKEN").arg(fences.size());
        QStringList source;
        while (++lineIndex < lines.size()) {
            const auto closing = fencePattern.match(lines.at(lineIndex));
            if (closing.hasMatch() && closing.captured(1).front() == delimiter.front()
                && closing.captured(1).size() >= delimiter.size() && closing.captured(2).trimmed().isEmpty()) break;
            source.append(lines.at(lineIndex));
        }
        QString fenceSource = source.join(QLatin1Char('\n'));
        QList<QPair<qsizetype, QString>> removals;
        QString markerBefore;
        QString markerAfter;
        QList<struct ClozeRange> clozeRanges;
        for (const struct ClozeMarker &cloze : clozeMarkers) {
            const qsizetype startPosition = fenceSource.indexOf(cloze.start);
            const qsizetype endPosition = fenceSource.indexOf(cloze.end);
            const bool startInside = startPosition >= 0;
            const bool endInside = endPosition >= 0;
            if (!startInside && !endInside) continue;
            if (startInside) removals.append({startPosition, cloze.start});
            if (endInside) removals.append({endPosition, cloze.end});
            const qsizetype rawStart = startInside ? startPosition + cloze.start.size() : 0;
            const qsizetype rawEnd = endInside ? endPosition : fenceSource.size();
            qsizetype cleanStart = rawStart;
            qsizetype cleanEnd = rawEnd;
            for (const auto &[position, token] : removals) {
                if (position < rawStart) cleanStart -= token.size();
                if (position < rawEnd) cleanEnd -= token.size();
            }
            if (cleanEnd > cleanStart)
                clozeRanges.append({static_cast<int>(cleanStart), static_cast<int>(cleanEnd - cleanStart), cloze.group});
            if (startInside && !endInside) markerBefore += cloze.start;
            if (endInside && !startInside) markerAfter += cloze.end;
            if (startInside && endInside) {
                absorbedClozeMarkers.insert(cloze.start);
                absorbedClozeMarkers.insert(cloze.end);
            }
        }
        std::sort(removals.begin(), removals.end(), [](const auto &left, const auto &right) {
            return left.first > right.first;
        });
        for (const auto &[position, token] : removals) fenceSource.remove(position, token.size());
        fences.append({marker, opening.captured(2).trimmed().section(QLatin1Char(' '), 0, 0),
                       fenceSource, clozeRanges, markerBefore, markerAfter});
        markdown += QLatin1Char('\n') + markerBefore + marker + markerAfter + QStringLiteral("\n\n");
    }
    flushProse();
    m_document.setMarkdown(markdown, QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub) | QTextDocument::MarkdownNoHTML);
    QTextCursor entire(&m_document);
    entire.select(QTextCursor::Document);
    QTextCharFormat normal;
    normal.setForeground(m_foreground);
    entire.mergeCharFormat(normal);
    for (const struct Formula &formula : formulas) {
        QTextCursor cursor = m_document.find(formula.marker);
        if (cursor.isNull()) continue;
        try {
            const QImage image = renderMath(formula.source, m_foreground, m_baseFontSize,
                std::max(1, qRound(documentWidth)));
            const QUrl resource(QStringLiteral("bfmath:/%1").arg(formula.marker));
            m_document.addResource(QTextDocument::ImageResource, resource, image);
            QTextImageFormat format;
            format.setName(resource.toString());
            format.setProperty(QTextFormat::ImageAltText, formula.source);
            const qreal imageWidth = image.width() / image.devicePixelRatio();
            const qreal imageHeight = image.height() / image.devicePixelRatio();
            const qreal scale = std::min(1.0, documentWidth / imageWidth);
            format.setWidth(imageWidth * scale);
            format.setHeight(imageHeight * scale);
            format.setVerticalAlignment(QTextCharFormat::AlignMiddle);
            if (!formula.clozeGroups.isEmpty()) {
                QStringList groups;
                for (const int group : formula.clozeGroups) groups.append(QString::number(group));
                format.setToolTip(QStringLiteral("Contains cloze group(s): %1").arg(groups.join(QStringLiteral(", "))));
                QColor highlightColor = m_accent;
                highlightColor.setAlphaF(0.24);
                format.setBackground(highlightColor);
            }
            const int imagePosition = cursor.selectionStart();
            cursor.insertImage(format);
            if (!formula.clozeGroups.isEmpty()) {
                QTextCursor formulaImage(&m_document);
                formulaImage.setPosition(imagePosition);
                formulaImage.setPosition(imagePosition + 1, QTextCursor::KeepAnchor);
                formulaImage.mergeCharFormat(format);
            }
        } catch (const std::exception &exception) {
            error = QStringLiteral("MATH_INVALID: %1").arg(QString::fromUtf8(exception.what()));
            cursor.insertText(formula.source);
        }
    }
    for (QTextBlock block = m_document.begin(); block.isValid(); block = block.next()) {
        for (auto fragment = block.begin(); !fragment.atEnd(); ++fragment) {
            const QTextFragment content = fragment.fragment();
            if (!content.isValid() || !content.charFormat().isImageFormat()) continue;
            QTextImageFormat imageFormat = content.charFormat().toImageFormat();
            if (imageFormat.name().startsWith(QStringLiteral("bfmath:"))) continue;
            const QImage image = loadImage(QUrl(imageFormat.name())).value<QImage>();
            if (image.isNull()) continue;
            const qreal scale = std::min({1.0, documentWidth / image.width(), 600.0 / image.height()});
            imageFormat.setWidth(image.width() * scale);
            imageFormat.setHeight(image.height() * scale);
            QTextCursor cursor(&m_document);
            cursor.setPosition(content.position());
            cursor.setPosition(content.position() + content.length(), QTextCursor::KeepAnchor);
            cursor.setCharFormat(imageFormat);
        }
    }
    QSet<QString> visibleCode;
    if (isVisible() && window()) {
        for (const struct Fence &fence : fences) visibleCode.insert(LspHighlighter::key(CodeRendering::normalizedLanguage(fence.language), fence.source));
    }
    m_waitingForCodeCapacity = false;
    rendering->setVisibleSources(this, visibleCode);
    for (const struct Fence &fence : fences) {
        QTextCursor marker = m_document.find(fence.marker);
        if (marker.isNull()) continue;
        marker.removeSelectedText();
        QTextFrameFormat frameFormat;
        frameFormat.setProperty(codeFrameProperty, true);
        frameFormat.setWidth(QTextLength(QTextLength::PercentageLength, 100));
        frameFormat.setPadding(0);
        frameFormat.setBorder(0);
        frameFormat.setBackground(codeSurface);
        QTextFrame *const frame = marker.insertFrame(frameFormat);
        QTextCursor code = frame->firstCursorPosition();
        QFont codeFont(QStringLiteral("IBM Plex Mono"));
        codeFont.setPixelSize(qRound(m_baseFontSize * .9));
        codeFont.setFixedPitch(true);
        QTextCharFormat codeFormat;
        codeFormat.setFont(codeFont);
        codeFormat.setForeground(codeInk);
        code.insertText(fence.source, codeFormat);
        const int sourceStart = frame->firstPosition();
        const QString language = CodeRendering::normalizedLanguage(fence.language);
        const QString key = LspHighlighter::key(language, fence.source);
        m_codeKeys.insert(key);
        const bool requestSemantic = isVisible() && window() && !m_requestedCodeKeys.contains(key);
        bool accepted = false;
        const QList<struct CodeSpan> spans = rendering->highlight(language, fence.source, m_darkMode, requestSemantic, accepted);
        if (requestSemantic && accepted) m_requestedCodeKeys.insert(key);
        if (requestSemantic && !accepted) m_waitingForCodeCapacity = true;
        for (const struct CodeSpan &span : spans) {
            Q_ASSERT(span.offset >= 0 && span.length >= 0 && span.offset + span.length <= fence.source.size());
            QTextCursor token(&m_document);
            token.setPosition(sourceStart + span.offset);
            token.setPosition(sourceStart + span.offset + span.length, QTextCursor::KeepAnchor);
            token.mergeCharFormat(span.format);
        }
        for (const struct ClozeRange &range : fence.clozeRanges) {
            Q_ASSERT(range.start >= 0 && range.length > 0 && range.start + range.length <= fence.source.size());
            QTextCursor answer(&m_document);
            answer.setPosition(sourceStart + range.start);
            answer.setPosition(sourceStart + range.start + range.length, QTextCursor::KeepAnchor);
            QColor highlightColor = m_accent;
            highlightColor.setAlphaF(0.24);
            QTextCharFormat highlight;
            highlight.setBackground(highlightColor);
            highlight.setFontItalic(true);
            highlight.setToolTip(QStringLiteral("Contains cloze group %1").arg(range.group));
            answer.mergeCharFormat(highlight);
        }
    }
    qreal listIndentWidth = 40.0;
    const auto isCodeFrameBlock = [codeFrameProperty](const QTextBlock &candidate) {
        if (!candidate.isValid()) return false;
        const QTextFrame *const frame = QTextCursor(candidate).currentFrame();
        return frame && frame->frameFormat().boolProperty(codeFrameProperty);
    };
    for (QTextBlock block = m_document.begin(); block.isValid(); block = block.next()) {
        QTextCursor cursor(block);
        QTextBlockFormat format = block.blockFormat();
        if (const QTextList *const list = block.textList()) {
            const QFontMetrics metrics(block.charFormat().font());
            qreal markerWidth = metrics.horizontalAdvance(list->itemText(block));
            switch (list->format().style()) {
            case QTextListFormat::ListDisc:
            case QTextListFormat::ListCircle:
            case QTextListFormat::ListSquare:
                markerWidth = metrics.lineSpacing() / 3;
                break;
            default:
                break;
            }
            if (format.marker() != QTextBlockFormat::MarkerType::NoMarker)
                markerWidth += 2 * (metrics.lineSpacing() / 6) + 1;
            // List markers are painted before their text, including a space between them.
            listIndentWidth = std::max(listIndentWidth, markerWidth + metrics.horizontalAdvance(u' ') + 1);
        }
        if (cursor.currentFrame() == m_document.rootFrame() && block.text().isEmpty()
            && (isCodeFrameBlock(block.previous()) || isCodeFrameBlock(block.next()))) {
            format.setTopMargin(0);
            format.setBottomMargin(0);
            if (isCodeFrameBlock(block.previous()))
                format.setLineHeight(m_baseFontSize * 0.55, QTextBlockFormat::FixedHeight);
            else
                format.setLineHeight(100, QTextBlockFormat::ProportionalHeight);
            cursor.setBlockFormat(format);
            QFont boundaryFont = font;
            boundaryFont.setPixelSize(1);
            QTextCharFormat boundaryFormat;
            boundaryFormat.setFont(boundaryFont);
            cursor.setBlockCharFormat(boundaryFormat);
            continue;
        }
        if (cursor.currentFrame()->frameFormat().boolProperty(codeFrameProperty)) {
            format.setTopMargin(0);
            format.setBottomMargin(0);
            format.setLeftMargin(14);
            format.setRightMargin(14);
            format.setLineHeight(118, QTextBlockFormat::ProportionalHeight);
            format.clearBackground();
            cursor.setBlockFormat(format);
            continue;
        }
        const bool code = format.hasProperty(QTextFormat::BlockCodeFence) || format.hasProperty(QTextFormat::BlockCodeLanguage);
        if (code) {
            // Nested Markdown fences and indented code retain the document parser's structure.
            format.setBackground(codeSurface);
            format.setTopMargin(0);
            format.setBottomMargin(0);
            format.setLeftMargin(14);
            format.setRightMargin(14);
            cursor.setBlockFormat(format);
            cursor.select(QTextCursor::BlockUnderCursor);
            QTextCharFormat codeFormat;
            codeFormat.setForeground(codeInk);
            codeFormat.setFontFixedPitch(true);
            cursor.mergeCharFormat(codeFormat);
        } else {
            format.setLineHeight(130, QTextBlockFormat::ProportionalHeight);
            format.setBottomMargin(m_baseFontSize * 0.45);
            cursor.setBlockFormat(format);
            QList<struct CodeSpan> inlineFormats;
            for (auto iterator = block.begin(); !iterator.atEnd(); ++iterator) {
                const QTextFragment fragment = iterator.fragment();
                if (!fragment.isValid() || !fragment.charFormat().fontFixedPitch() || fragment.charFormat().isImageFormat()) continue;
                QTextCharFormat inlineCode;
                inlineCode.setBackground(codeSurface);
                inlineCode.setForeground(codeInk);
                inlineCode.setFontWeight(QFont::DemiBold);
                inlineFormats.append({fragment.position(), fragment.length(), inlineCode});
            }
            for (const struct CodeSpan &span : inlineFormats) {
                QTextCursor token(&m_document);
                token.setPosition(span.offset);
                token.setPosition(span.offset + span.length, QTextCursor::KeepAnchor);
                token.mergeCharFormat(span.format);
            }
        }
    }
    for (const struct ClozeMarker &cloze : clozeMarkers) {
        if (absorbedClozeMarkers.contains(cloze.start) && absorbedClozeMarkers.contains(cloze.end))
            continue;
        QTextCursor start = m_document.find(cloze.start);
        QTextCursor end = m_document.find(cloze.end);
        if (start.isNull() || end.isNull() || end.selectionStart() < start.selectionEnd()) {
            if (error.isEmpty())
                error = QStringLiteral("CLOZE_PREVIEW: Could not locate a cloze answer in the rendered card.");
            continue;
        }
        const int answerStart = start.selectionStart();
        const int answerEndBeforeRemoval = end.selectionStart();
        end.removeSelectedText();
        start.removeSelectedText();
        const int answerEnd = answerEndBeforeRemoval - cloze.start.size();
        Q_ASSERT(answerEnd > answerStart);
        QTextCursor answer(&m_document);
        answer.setPosition(answerStart);
        answer.setPosition(answerEnd, QTextCursor::KeepAnchor);
        QColor highlightColor = m_accent;
        highlightColor.setAlphaF(0.24);
        QTextCharFormat highlight;
        highlight.setBackground(highlightColor);
        highlight.setFontItalic(true);
        answer.mergeCharFormat(highlight);
    }
    // Reserve an inline square for each accessible toggle. Its position follows
    // the actual text layout, including wrapped paragraphs and list indentation.
    QList<QPair<int,int>> offsets;
    if (!partDelimiter.isEmpty()) {
        int from = 0;
        while (offsets.size() < m_recalledParts.size()) {
            QTextCursor start = m_document.find(partDelimiter, from);
            if (start.isNull()) break;
            QTextCursor end = m_document.find(partDelimiter, start.selectionEnd());
            if (end.isNull()) break;
            const int first = start.selectionStart();
            const int last = end.selectionStart() - start.selectedText().size() + 2;
            end.removeSelectedText();
            start.insertText(QStringLiteral("\u00a0\u00a0"));
            offsets.append({first, last});
            from = last;
        }
        if (offsets.size() != m_recalledParts.size() || !m_document.find(partDelimiter, from).isNull()) {
            offsets.clear();
            error = QStringLiteral("ANSWER_PART_RENDER: Some marked phrases could not be displayed. Cancel and check the answer markers in the editor.");
            m_document.setPlainText(betterflash::model::parseAnswerParts(m_markdown.left(256 * 1024)).markdown);
        }
    }
    m_document.setIndentWidth(listIndentWidth);
    QVariantList targets;
    for (const auto &[first, last] : offsets) {
        QTextCursor range(&m_document);
        range.setPosition(first);
        range.setPosition(last, QTextCursor::KeepAnchor);
        m_partRanges.append(range);
        const QTextBlock block = m_document.findBlock(first);
        const QRectF bounds = m_document.documentLayout()->blockBoundingRect(block);
        const int offset = first - block.position();
        const QTextLine line = block.layout()->lineForTextPosition(offset);
        if (!line.isValid()) break;
        const qreal x = std::min(line.cursorToX(offset), line.cursorToX(offset + 1));
        targets.append(QVariantMap{{"x", bounds.x() + x}, {"y", bounds.y() + line.y() + line.height() * 0.5},
                                   {"label", range.selectedText().mid(2)}});
    }
    if (m_partTargets != targets) {
        m_partTargets = targets;
        emit partTargetsChanged();
    }
    if (!error.isEmpty() && error != m_renderError) {
        m_renderError = error;
        emit renderErrorChanged();
    } else if (error.isEmpty() && m_renderError.startsWith(QStringLiteral("CLOZE_PREVIEW:"))) {
        m_renderError.clear();
        emit renderErrorChanged();
    }
    setImplicitHeight(std::ceil(m_document.size().height()) + 2);
    QTextCursor selection(&m_document);
    const int lastPosition = m_document.characterCount() - 1;
    Q_ASSERT(lastPosition >= 0);
    selection.setPosition(std::clamp(selectionAnchor, 0, lastPosition));
    selection.setPosition(std::clamp(selectionPosition, 0, lastPosition), QTextCursor::KeepAnchor);
    m_selection = selection;
    emit selectionChanged();
    update();
}
void MarkdownView::paint(QPainter *painter) {
    if (!m_foreground.isValid()) return;
    QAbstractTextDocumentLayout::PaintContext context;
    context.palette.setColor(QPalette::Text, m_foreground);
    for (int index = 0; index < m_partRanges.size() && index < m_recalledParts.size(); ++index) {
        struct QAbstractTextDocumentLayout::Selection part{};
        part.cursor = m_partRanges.at(index);
        const bool recalled = m_recalledParts.at(index).toBool();
        QColor background = m_accent;
        background.setAlphaF(recalled ? 0.32 : 0.09);
        part.format.setBackground(background);
        part.format.setUnderlineStyle(recalled ? QTextCharFormat::SingleUnderline : QTextCharFormat::DotLine);
        part.format.setUnderlineColor(m_accent);
        context.selections.append(part);
    }
    if (m_selectable && m_selection.hasSelection()) {
        struct QAbstractTextDocumentLayout::Selection selection{};
        selection.cursor = m_selection;
        selection.format.setBackground(m_selectionBackground.isValid() ? m_selectionBackground : m_accent);
        selection.format.setForeground(m_selectionForeground.isValid() ? m_selectionForeground : m_foreground);
        context.selections.append(selection);
    }
    painter->setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    m_document.documentLayout()->draw(painter, context);
}
QString MarkdownView::plainText(const QString &markdown) {
    class PlainDocument final : public QTextDocument {
    protected:
        QVariant loadResource(int, const QUrl &) override { return QImage(); }
    };
    PlainDocument document;
    document.setLayoutEnabled(false);
    QString text = betterflash::model::parseAnswerParts(markdown).markdown;
    static const QRegularExpression images(QStringLiteral("!\\[([^\\]]*)\\]\\([^)]*\\)"));
    text.replace(images, QStringLiteral("[Image: \\1]"));
    document.setMarkdown(text, QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub) | QTextDocument::MarkdownNoHTML);
    return document.toPlainText();
}

QString MarkdownView::spokenText(const QString &markdown) {
    class SpokenDocument final : public QTextDocument {
    protected:
        QVariant loadResource(int, const QUrl &) override { return QImage(); }
    } document;
    QString source = betterflash::model::parseAnswerParts(markdown).markdown;
    static const QRegularExpression images(QStringLiteral("!\\[([^\\]]*)\\]\\([^)]*\\)"));
    source.replace(images, QStringLiteral("[Image: \\1]"));
    document.setMarkdown(source, QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub) | QTextDocument::MarkdownNoHTML);
    QStringList prose;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const QTextBlockFormat format = block.blockFormat();
        if (format.hasProperty(QTextFormat::BlockCodeFence) || format.hasProperty(QTextFormat::BlockCodeLanguage)) continue;
        prose.append(block.text());
    }
    return prose.join(QLatin1Char('\n')).simplified();
}
