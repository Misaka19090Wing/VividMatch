#include "imagecomparepage.h"

#include "comparisonlog.h"
#include "comparisonnotifier.h"
#include "formatutils.h"
#include "pathmemory.h"

#include <opencv2/imgcodecs.hpp>

#include "visual_fingerprint.hpp"

#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QResizeEvent>
#include <QStringList>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <vector>

namespace {

constexpr int kPreviewWidth = 340;
constexpr int kPreviewHeight = 230;

bool decodeImage(const QString& path, cv::Mat& output)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray data = file.readAll();
    std::vector<uchar> buffer(data.constData(), data.constData() + data.size());
    output = cv::imdecode(buffer, cv::IMREAD_COLOR);
    return !output.empty();
}

// The 16 block hashes as fixed-width hex, so the panel shows the actual
// fingerprint rather than only the score derived from it.
QString fingerprintHex(const vividmatch::Fingerprint& fingerprint)
{
    QStringList blocks;
    blocks.reserve(vividmatch::kBlockCount);
    for (int i = 0; i < vividmatch::kBlockCount; ++i) {
        blocks << QString::number(static_cast<qulonglong>(fingerprint.blocks[i]), 16)
                      .rightJustified(16, QLatin1Char('0'));
    }
    return blocks.join(QLatin1Char(' '));
}

QString blockDistanceText(const vividmatch::BlockComparison& comparison)
{
    QStringList values;
    values.reserve(vividmatch::kBlockCount);
    for (int i = 0; i < vividmatch::kBlockCount; ++i) {
        values << QStringLiteral("%1:%2").arg(i).arg(comparison.distances[i]);
    }
    return values.join(QLatin1Char(' '));
}

QString discardedBlockText(const vividmatch::BlockComparison& comparison)
{
    QStringList values;
    for (int i = 0; i < vividmatch::kBlockCount; ++i) {
        if (comparison.discarded[i]) {
            values << QStringLiteral("%1(%2)").arg(i).arg(comparison.distances[i]);
        }
    }
    return values.join(QStringLiteral(", "));
}

QString elidedPath(const QLabel* label, const QString& path)
{
    return label->fontMetrics().elidedText(path, Qt::ElideMiddle, 360);
}

bool isSupportedImageFile(const QString& path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    static const QStringList supported = {
        QStringLiteral("png"),  QStringLiteral("jpg"), QStringLiteral("jpeg"),
        QStringLiteral("bmp"),  QStringLiteral("webp"),
    };
    return supported.contains(suffix);
}

QString firstDroppedImage(const QDropEvent* event)
{
    const QMimeData* mime = event->mimeData();
    if (!mime || !mime->hasUrls()) {
        return QString();
    }
    const QList<QUrl> urls = mime->urls();
    for (const QUrl& url : urls) {
        if (url.isLocalFile() && isSupportedImageFile(url.toLocalFile())) {
            return url.toLocalFile();
        }
    }
    return QString();
}

} // namespace

ImageComparePage::ImageComparePage(QWidget* parent)
    : QWidget(parent)
    , m_firstPreview(nullptr)
    , m_secondPreview(nullptr)
    , m_firstPathLabel(nullptr)
    , m_secondPathLabel(nullptr)
    , m_resultVerdict(nullptr)
    , m_resultScore(nullptr)
    , m_resultSource(nullptr)
    , m_threshold(nullptr)
    , m_compareButton(nullptr)
    , m_log(new ComparisonLogWidget(this))
{
    QVBoxLayout* root = new QVBoxLayout(this);
    root->setContentsMargins(28, 18, 28, 18);
    root->setSpacing(14);

    QHBoxLayout* header = new QHBoxLayout;
    m_backButton = new QPushButton(this);
    m_backButton->setObjectName(QStringLiteral("secondaryButton"));
    connect(m_backButton, &QPushButton::released, this, &ImageComparePage::backRequested);
    m_titleLabel = new QLabel(this);
    m_titleLabel->setStyleSheet(QStringLiteral("font-size:20px;font-weight:600;color:#1f2937;"));
    header->addWidget(m_backButton);
    header->addSpacing(10);
    header->addWidget(m_titleLabel);
    header->addStretch(1);
    root->addLayout(header);

    auto makePreview = [this]() -> QLabel* {
        QLabel* label = new QLabel(this);
        label->setAlignment(Qt::AlignCenter);
        label->setMinimumSize(kPreviewWidth, kPreviewHeight);
        label->setMaximumSize(kPreviewWidth * 2, kPreviewHeight * 2);
        label->setStyleSheet(QStringLiteral(
            "background:#ffffff;border:1px solid #d7dce2;border-radius:6px;color:#9ca3af;"));
        return label;
    };

    m_firstPreview = makePreview();
    m_secondPreview = makePreview();
    m_firstPreview->setAcceptDrops(true);
    m_secondPreview->setAcceptDrops(true);
    m_firstPreview->installEventFilter(this);
    m_secondPreview->installEventFilter(this);
    setAcceptDrops(true);
    installEventFilter(this);

    auto makePathLabel = [this]() -> QLabel* {
        QLabel* label = new QLabel(this);
        label->setMinimumWidth(340);
        label->setMaximumWidth(440);
        label->setAlignment(Qt::AlignCenter);
        label->setStyleSheet(QStringLiteral("color:#6b7280;"));
        return label;
    };

    m_firstPathLabel = makePathLabel();
    m_secondPathLabel = makePathLabel();

    auto makeColumn = [this](QLabel* side, QLabel* preview, QLabel* pathLabel,
                             QPushButton* chooseButton) {
        QWidget* column = new QWidget(this);
        QVBoxLayout* layout = new QVBoxLayout(column);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(8);
        side->setParent(column);
        side->setStyleSheet(QStringLiteral("font-weight:600;color:#334155;"));
        layout->addWidget(side);
        layout->addWidget(preview, 0, Qt::AlignHCenter);
        layout->addWidget(pathLabel, 0, Qt::AlignHCenter);
        layout->addWidget(chooseButton, 0, Qt::AlignHCenter);
        return column;
    };

    m_firstSideLabel = new QLabel(this);
    m_secondSideLabel = new QLabel(this);
    m_firstButton = new QPushButton(this);
    m_firstButton->setObjectName(QStringLiteral("secondaryButton"));
    m_secondButton = new QPushButton(this);
    m_secondButton->setObjectName(QStringLiteral("secondaryButton"));
    connect(m_firstButton, &QPushButton::released, this, &ImageComparePage::chooseFirstImage);
    connect(m_secondButton, &QPushButton::released, this, &ImageComparePage::chooseSecondImage);

    QHBoxLayout* imageRow = new QHBoxLayout;
    imageRow->setSpacing(22);
    imageRow->addStretch(1);
    imageRow->addWidget(makeColumn(m_firstSideLabel, m_firstPreview, m_firstPathLabel,
                                   m_firstButton));
    imageRow->addWidget(makeColumn(m_secondSideLabel, m_secondPreview, m_secondPathLabel,
                                   m_secondButton));
    imageRow->addStretch(1);
    root->addLayout(imageRow);

    QHBoxLayout* compareRow = new QHBoxLayout;
    compareRow->addStretch(1);
    m_thresholdLabel = new QLabel(this);
    compareRow->addWidget(m_thresholdLabel);
    m_threshold = new QDoubleSpinBox(this);
    m_threshold->setRange(0.50, 0.99);
    m_threshold->setDecimals(2);
    m_threshold->setSingleStep(0.01);
    m_threshold->setValue(0.78);
    compareRow->addWidget(m_threshold);
    compareRow->addSpacing(18);
    m_compareButton = new QPushButton(this);
    m_compareButton->setObjectName(QStringLiteral("primaryButton"));
    m_compareButton->setEnabled(false);
    connect(m_compareButton, &QPushButton::released, this,
            &ImageComparePage::compareSelectedImages);
    compareRow->addWidget(m_compareButton);
    compareRow->addStretch(1);
    root->addLayout(compareRow);

    QFrame* resultPanel = new QFrame(this);
    resultPanel->setFrameShape(QFrame::StyledPanel);
    resultPanel->setStyleSheet(QStringLiteral(
        "QFrame { background:#ffffff; border:1px solid #d7dce2; border-radius:8px; }"
        "QLabel { color:#334155; }"
        "QLabel#verdict { font-size:18px; font-weight:700; }"
        "QLabel#score { font-size:26px; font-weight:700; color:#2563eb; }"));
    QHBoxLayout* resultLayout = new QHBoxLayout(resultPanel);
    resultLayout->setContentsMargins(18, 14, 18, 14);
    resultLayout->setSpacing(24);

    QVBoxLayout* verdictLayout = new QVBoxLayout;
    m_resultVerdict = new QLabel(resultPanel);
    m_resultVerdict->setObjectName(QStringLiteral("verdict"));
    m_resultSource = new QLabel(QString(), resultPanel);
    verdictLayout->addWidget(m_resultVerdict);
    verdictLayout->addWidget(m_resultSource);
    resultLayout->addLayout(verdictLayout);
    resultLayout->addStretch(1);
    m_resultScore = new QLabel(QStringLiteral("--"), resultPanel);
    m_resultScore->setObjectName(QStringLiteral("score"));
    m_resultScore->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    resultLayout->addWidget(m_resultScore);
    root->addWidget(resultPanel);
    root->addWidget(m_log, 1);

    retranslate();
}

void ImageComparePage::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::LanguageChange) {
        retranslate();
    }
    QWidget::changeEvent(event);
}

void ImageComparePage::retranslate()
{
    m_backButton->setText(tr("Back to mode selection"));
    m_titleLabel->setText(tr("Image comparison mode"));

    m_firstSideLabel->setText(tr("Image one"));
    m_secondSideLabel->setText(tr("Image two"));
    m_firstButton->setText(tr("Choose image one"));
    m_secondButton->setText(tr("Choose image two"));
    m_thresholdLabel->setText(tr("Match threshold"));
    m_compareButton->setText(tr("Start comparison"));

    // The preview placeholders double as the drop hint, so they follow the
    // language too. A chosen image has its own picture and no text.
    if (m_firstImage.isNull()) {
        m_firstPreview->setText(tr("No image one chosen"));
    }
    if (m_secondImage.isNull()) {
        m_secondPreview->setText(tr("No image two chosen"));
    }
    refreshResultText();
}

void ImageComparePage::chooseFirstImage()
{
    chooseImage(0);
}

void ImageComparePage::chooseSecondImage()
{
    chooseImage(1);
}

void ImageComparePage::chooseImage(int slot)
{
    const QString key = slot == 0 ? QStringLiteral("imageFirst")
                                  : QStringLiteral("imageSecond");
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Choose an image"),
        pathmemory::startFile(key, pathmemory::imagesDirectory()),
        tr("Images (*.png *.jpg *.jpeg *.bmp *.webp);;All files (*)"));
    if (path.isEmpty()) {
        return;
    }
    pathmemory::remember(key, path);
    setImagePath(slot, path);
}

void ImageComparePage::setImagePath(int slot, const QString& path)
{
    QImage image(path);
    if (image.isNull()) {
        showError(tr("Cannot read the image: %1").arg(path));
        return;
    }

    if (slot == 0) {
        m_firstPath = path;
        m_firstImage = image;
        m_firstPathLabel->setText(elidedPath(m_firstPathLabel, path));
        m_firstPathLabel->setToolTip(path);
    } else {
        m_secondPath = path;
        m_secondImage = image;
        m_secondPathLabel->setText(elidedPath(m_secondPathLabel, path));
        m_secondPathLabel->setToolTip(path);
    }
    refreshPreview(slot);
    m_compareButton->setEnabled(!m_firstPath.isEmpty() && !m_secondPath.isEmpty());
    m_log->detail(tr("Image %1 selected: %2 (%3x%4)")
                      .arg(slot + 1)
                      .arg(path)
                      .arg(image.width())
                      .arg(image.height()));
    // A new image invalidates the previous result.
    m_hasResult = false;
    m_resultVerdict->setText(tr("Waiting to compare"));
    m_resultScore->setText(QStringLiteral("--"));
    m_resultSource->clear();
}

void ImageComparePage::refreshPreview(int slot)
{
    QLabel* preview = slot == 0 ? m_firstPreview : m_secondPreview;
    const QImage& image = slot == 0 ? m_firstImage : m_secondImage;
    if (image.isNull() || preview->width() <= 0 || preview->height() <= 0) {
        return;
    }

    const int usableWidth = std::max(40, preview->width() - 8);
    const int usableHeight = std::max(40, preview->height() - 8);
    const QPixmap scaled = QPixmap::fromImage(image)
                               .scaled(usableWidth, usableHeight, Qt::KeepAspectRatio,
                                       Qt::SmoothTransformation);
    preview->setPixmap(scaled);
    preview->setText(QString());
}

void ImageComparePage::refreshPreviews()
{
    refreshPreview(0);
    refreshPreview(1);
}

void ImageComparePage::compareSelectedImages()
{
    if (m_firstPath.isEmpty() || m_secondPath.isEmpty()) {
        return;
    }

    m_log->clear();
    const double threshold = m_threshold->value();
    m_log->info(tr("Starting image comparison (threshold %1)")
                    .arg(threshold, 0, 'f', 2));
    m_log->detail(tr("Image one: %1").arg(m_firstPath));
    m_log->detail(tr("Image two: %1").arg(m_secondPath));

    // Times the whole operation, decoding included: what the user waits for is
    // "click to result", not just the hashing.
    QElapsedTimer timer;
    timer.start();
    QElapsedTimer step;
    step.start();

    cv::Mat first;
    cv::Mat second;
    const bool firstDecoded = decodeImage(m_firstPath, first);
    const qint64 firstDecodeMs = step.restart();
    const bool secondDecoded = decodeImage(m_secondPath, second);
    const qint64 secondDecodeMs = step.elapsed();
    if (!firstDecoded) {
        showError(tr("Could not decode image one: %1").arg(m_firstPath));
        return;
    }
    if (!secondDecoded) {
        showError(tr("Could not decode image two: %1").arg(m_secondPath));
        return;
    }
    m_log->detail(tr("Decoded image one in %1")
                      .arg(formatutils::durationValue(firstDecodeMs)));
    m_log->detail(tr("Decoded image two in %1")
                      .arg(formatutils::durationValue(secondDecodeMs)));

    try {
        step.restart();
        const vividmatch::Fingerprint left = vividmatch::makeFingerprint(first);
        const qint64 leftHashMs = step.restart();
        const vividmatch::Fingerprint right = vividmatch::makeFingerprint(second);
        const qint64 rightHashMs = step.elapsed();

        m_log->detail(tr("Hashed image one in %1")
                          .arg(formatutils::durationValue(leftHashMs)));
        m_log->detail(tr("Hashed image two in %1")
                          .arg(formatutils::durationValue(rightHashMs)));
        m_log->detail(tr("Canvas: 64x64 grayscale, 16 blocks x 64 bits"));
        m_log->detail(tr("Image one block hashes: %1").arg(fingerprintHex(left)));
        m_log->detail(tr("Image two block hashes: %1").arg(fingerprintHex(right)));

        step.restart();
        const vividmatch::BlockComparison blocks =
            vividmatch::compareFingerprintBlocks(left, right);
        const qint64 compareMs = step.elapsed();
        m_log->detail(tr("Block Hamming distances: %1").arg(blockDistanceText(blocks)));
        m_log->detail(tr("Discarded blocks (worst %1): %2")
                          .arg(vividmatch::kDiscardBlocks)
                          .arg(discardedBlockText(blocks)));
        m_log->detail(
            tr("Kept %1 blocks: mean Hamming distance %2 / 64 -> similarity %3%")
                .arg(blocks.keptBlocks)
                .arg((1.0 - blocks.score) * vividmatch::kHashBits, 0, 'f', 2)
                .arg(blocks.score * 100.0, 0, 'f', 2));
        m_log->detail(tr("Comparison step took %1")
                          .arg(formatutils::durationValue(compareMs)));

        const bool matched = blocks.score >= threshold;
        m_log->append(matched ? ComparisonLogLevel::Success
                              : ComparisonLogLevel::Warning,
                      tr("Similarity %1% vs threshold %2 -> %3")
                          .arg(blocks.score * 100.0, 0, 'f', 2)
                          .arg(threshold, 0, 'f', 2)
                          .arg(matched ? tr("Verdict: the same picture")
                                       : tr("Verdict: different pictures")));
        m_log->info(tr("Finished in %1")
                        .arg(formatutils::durationValue(timer.elapsed())));

        setResult(blocks.score, threshold, left.width, left.height, right.width,
                  right.height, timer.elapsed());
        comparisonnotifier::notify(
            tr("Image comparison finished"),
            matched ? tr("The same picture - similarity %1%")
                          .arg(blocks.score * 100.0, 0, 'f', 2)
                    : tr("Different pictures - similarity %1%")
                          .arg(blocks.score * 100.0, 0, 'f', 2));
    } catch (const std::exception& error) {
        showError(QString::fromUtf8(error.what()));
    }
}

void ImageComparePage::setResult(double score, double threshold, int firstWidth,
                                 int firstHeight, int secondWidth, int secondHeight,
                                 qint64 elapsedMs)
{
    // Remember the inputs: the verdict text embeds numbers, so a language switch
    // recomputes it from these rather than trying to re-translate a finished
    // sentence.
    m_hasResult = true;
    m_score = score;
    m_resultThreshold = threshold;
    m_firstWidth = firstWidth;
    m_firstHeight = firstHeight;
    m_secondWidth = secondWidth;
    m_secondHeight = secondHeight;
    m_elapsedMs = elapsedMs;
    refreshResultText();
}

void ImageComparePage::refreshResultText()
{
    if (!m_hasResult) {
        m_resultVerdict->setText(tr("Waiting to compare"));
        m_resultVerdict->setStyleSheet(QString());
        m_resultScore->setText(QStringLiteral("--"));
        m_resultSource->clear();
        return;
    }

    const bool matched = m_score >= m_resultThreshold;
    m_resultVerdict->setText(matched ? tr("Verdict: the same picture")
                                     : tr("Verdict: different pictures"));
    m_resultVerdict->setStyleSheet(
        matched ? QStringLiteral("color:#15803d;font-size:18px;font-weight:700;")
                : QStringLiteral("color:#b91c1c;font-size:18px;font-weight:700;"));
    m_resultScore->setText(QStringLiteral("%1%").arg(m_score * 100.0, 0, 'f', 2));
    m_resultSource->setText(
        tr("Image one %1x%2   vs   image two %3x%4   threshold %5   %6")
            .arg(m_firstWidth)
            .arg(m_firstHeight)
            .arg(m_secondWidth)
            .arg(m_secondHeight)
            .arg(m_resultThreshold, 0, 'f', 2)
            .arg(formatutils::durationLabel(m_elapsedMs)));
}

void ImageComparePage::showError(const QString& message)
{
    m_log->error(message);
    QMessageBox::warning(this, tr("Comparison failed"), message);
}

bool ImageComparePage::eventFilter(QObject* watched, QEvent* event)
{
    const bool overFirst = watched == m_firstPreview;
    const bool overSecond = watched == m_secondPreview;
    const bool overPage = watched == this;

    if (!overFirst && !overSecond && !overPage) {
        return QWidget::eventFilter(watched, event);
    }

    if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove) {
        auto* dragEvent = static_cast<QDragEnterEvent*>(event);
        if (!firstDroppedImage(dragEvent).isEmpty()) {
            dragEvent->acceptProposedAction();
            return true;
        }
    } else if (event->type() == QEvent::Drop) {
        auto* dropEvent = static_cast<QDropEvent*>(event);
        const QString path = firstDroppedImage(dropEvent);
        if (!path.isEmpty()) {
            int slot = 0;
            if (overSecond) {
                slot = 1;
            } else if (overPage) {
                const QPoint position = dropEvent->position().toPoint();
                slot = position.x() < width() / 2 ? 0 : 1;
            }
            setImagePath(slot, path);
            dropEvent->acceptProposedAction();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ImageComparePage::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    refreshPreviews();
}
