#include "batchcomparepage.h"

#include "applog.h"
#include "batchimagesettingsdialog.h"
#include "comparisonlog.h"
#include "comparisonnotifier.h"
#include "formatutils.h"
#include "imageio.h"
#include "keeppolicydialog.h"
#include "pathmemory.h"

#include <QAction>
#include <QApplication>
#include <QBrush>
#include <QClipboard>
#include <QColor>
#include <QDesktopServices>
#include <QDirIterator>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <QThread>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace {

constexpr int kRecordIdRole = Qt::UserRole + 1;
constexpr int kGroupBaseRole = Qt::UserRole + 2;
constexpr int kThumbnailImageRole = Qt::UserRole + 3;
constexpr int kGroupDuplicateRole = Qt::UserRole + 4;

// Padding kept between the thumbnail column edges and the thumbnail itself.
constexpr int kThumbnailPadding = 8;
// Tree indent for the group/child hierarchy. Kept small because the rows are
// already grouped visually; the wide default would leave a large empty gap
// between the 选中 column edge and the checkbox.
constexpr int kTreeIndentation = 6;
// Fallback minimum before any row exists to measure the real cell start. Once
// rows are loaded the exact value is recomputed from the tree layout.
constexpr int kFallbackMinColumnWidth = 24;
// The thumbnail column stays readable even when dragged narrow.
constexpr int kMinThumbnailColumnWidth = 72;
// Batch rows keep only this small preview. Storing the full decoded image per
// row was tens of gigabytes for a large photo batch; the delegate scales this
// copy to the column width instead.
constexpr int kMaxThumbnailSize = 64;

const QStringList& supportedImageSuffixes()
{
    // QImageReader's plugin list and the OpenCV-only additions are both fixed
    // after the application has loaded its image plugins, so cache them once.
    static const QStringList suffixes = imageio::supportedSuffixes();
    return suffixes;
}

bool isSupportedImageFile(const QString& path)
{
    return supportedImageSuffixes().contains(QFileInfo(path).suffix().toLower());
}

QString imageFileFilter()
{
    QStringList patterns;
    for (const QString& suffix : supportedImageSuffixes()) {
        patterns.append(QStringLiteral("*.") + suffix);
    }
    return BatchComparePage::tr("Images (%1);;All files (*)")
        .arg(patterns.join(QLatin1Char(' ')));
}

QString humanSize(qint64 bytes)
{
    if (bytes < 1024) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    const double kb = static_cast<double>(bytes) / 1024.0;
    if (kb < 1024.0) {
        return QStringLiteral("%1 KB").arg(kb, 0, 'f', 1);
    }
    const double mb = kb / 1024.0;
    if (mb < 1024.0) {
        return QStringLiteral("%1 MB").arg(mb, 0, 'f', 2);
    }
    return QStringLiteral("%1 GB").arg(mb / 1024.0, 0, 'f', 2);
}

QString fileTypeName(const QString& suffix)
{
    const QString upper = suffix.toUpper();
    if (upper == QStringLiteral("JPG") || upper == QStringLiteral("JPEG")
        || upper == QStringLiteral("JPE") || upper == QStringLiteral("JFIF")) {
        return QStringLiteral("JPEG");
    }
    if (upper == QStringLiteral("TIF") || upper == QStringLiteral("TIFF")) {
        return QStringLiteral("TIFF");
    }
    return upper.isEmpty() ? BatchComparePage::tr("Unknown") : upper;
}

} // namespace

// Rect the checkbox indicator occupies inside the check column. The indicator
// is left-aligned right after the cell start (the tree indent and the
// expand/collapse branch already sit to its left), which keeps it hugging the
// 选中 header instead of drifting to the middle when the column is widened.
static QRect checkBoxRect(const QStyleOptionViewItem& option)
{
    QStyleOptionButton indicator;
    indicator.state = QStyle::State_Enabled;
    indicator.rect = option.rect;
    indicator.direction = option.direction;
    indicator.fontMetrics = option.fontMetrics;
    const QRect indicatorRect =
        option.widget->style()->subElementRect(QStyle::SE_ItemViewItemCheckIndicator,
                                               &indicator, option.widget);
    const QSize size = indicatorRect.size();
    const int maxX = option.rect.right() - size.width() + 1;
    const int x = std::min(option.rect.x(), maxX);
    return QRect(x, option.rect.y() + (option.rect.height() - size.height()) / 2,
                 size.width(), size.height());
}

// Keeps the checkbox centred in the check column and the thumbnail fitted to
// the current thumbnail column width, so resizing a column really moves or
// scales what that column draws.
class BatchComparePage::BatchItemDelegate : public QStyledItemDelegate
{
public:
    explicit BatchItemDelegate(QObject* parent = nullptr)
        : QStyledItemDelegate(parent)
    {
    }

    void setThumbnailColumnWidth(int width) { m_thumbnailColumnWidth = std::max(1, width); }

    QSize sizeHint(const QStyleOptionViewItem& option,
                   const QModelIndex& index) const override
    {
        // Group rows span the whole row, so their height must not follow the
        // thumbnail column width. Only real records carry a record id.
        const bool isRecord =
            index.sibling(index.row(), CheckColumn).data(kRecordIdRole).toInt() > 0;
        if (isRecord && index.column() == ThumbnailColumn) {
            return QSize(m_thumbnailColumnWidth,
                         thumbnailHeight(index, m_thumbnailColumnWidth)
                             + 2 * kThumbnailPadding);
        }
        return QStyledItemDelegate::sizeHint(option, index);
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        if (index.column() == CheckColumn) {
            paintCheckColumn(painter, option, index);
            return;
        }
        if (index.column() == ThumbnailColumn) {
            paintThumbnailColumn(painter, option, index);
            return;
        }
        QStyledItemDelegate::paint(painter, option, index);
    }

    // Height the thumbnail occupies when its column is columnWidth wide.
    static int thumbnailHeight(const QModelIndex& index, int columnWidth)
    {
        const int available = std::max(1, columnWidth - 2 * kThumbnailPadding);
        const QImage image = index.data(kThumbnailImageRole).value<QImage>();
        if (image.isNull() || image.width() <= 0 || image.height() <= 0) {
            return available / 2;
        }
        return std::max(1, image.height() * available / image.width());
    }

private:
    void paintCheckColumn(QPainter* painter, const QStyleOptionViewItem& option,
                          const QModelIndex& index) const
    {
        if (!(index.flags() & Qt::ItemIsUserCheckable)) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }

        QStyleOptionViewItem adjusted(option);
        initStyleOption(&adjusted, index);
        adjusted.features &= ~QStyleOptionViewItem::HasCheckIndicator;
        adjusted.text.clear();
        adjusted.icon = QIcon();

        QStyle* style = option.widget->style();
        style->drawPrimitive(QStyle::PE_PanelItemViewItem, &adjusted,
                             painter, option.widget);

        QStyleOptionButton indicator;
        indicator.state = QStyle::State_Enabled;
        if (option.state & QStyle::State_MouseOver) {
            indicator.state |= QStyle::State_MouseOver;
        }
        indicator.rect = checkBoxRect(option);
        indicator.direction = option.direction;
        indicator.fontMetrics = option.fontMetrics;
        switch (index.data(Qt::CheckStateRole).toInt()) {
            case Qt::Checked:
                indicator.state |= QStyle::State_On;
                break;
            case Qt::PartiallyChecked:
                indicator.state |= QStyle::State_NoChange;
                break;
            default:
                indicator.state |= QStyle::State_Off;
                break;
        }
        style->drawPrimitive(QStyle::PE_IndicatorItemViewItemCheck, &indicator,
                             painter, option.widget);
    }

    void paintThumbnailColumn(QPainter* painter,
                              const QStyleOptionViewItem& option,
                              const QModelIndex& index) const
    {
        QStyleOptionViewItem adjusted(option);
        initStyleOption(&adjusted, index);
        adjusted.text.clear();
        adjusted.icon = QIcon();

        QStyle* style = option.widget->style();
        style->drawPrimitive(QStyle::PE_PanelItemViewItem, &adjusted,
                             painter, option.widget);

        const QImage image = index.data(kThumbnailImageRole).value<QImage>();
        if (image.isNull()) {
            return;
        }
        const QRect target = option.rect.adjusted(kThumbnailPadding, 0,
                                                  -kThumbnailPadding, 0);
        if (target.width() <= 0) {
            return;
        }
        const QSize scaled =
            image.size().scaled(target.size(), Qt::KeepAspectRatio);
        const QRect box(target.x() + (target.width() - scaled.width()) / 2,
                        target.y() + (target.height() - scaled.height()) / 2,
                        scaled.width(), scaled.height());
        painter->drawImage(box, image);
    }

    int m_thumbnailColumnWidth = 82;
};

BatchComparePage::BatchComparePage(QWidget* parent)
    : QWidget(parent)
    , m_tree(new QTreeWidget(this))
    , m_progress(new QProgressBar(this))
    , m_policyButton(nullptr)
    , m_advancedButton(nullptr)
    , m_search(new QLineEdit(this))
    , m_invertButton(nullptr)
    , m_removeButton(nullptr)
    , m_deleteButton(nullptr)
    , m_compareButton(nullptr)
    , m_status(new QLabel(this))
    , m_log(new ComparisonLogWidget(this))
    , m_backButton(nullptr)
    , m_titleLabel(nullptr)
    , m_addFolderButton(nullptr)
    , m_addImagesButton(nullptr)
    , m_policyLabel(nullptr)
    , m_searchLabel(nullptr)
    , m_delegate(new BatchComparePage::BatchItemDelegate(this))
    , m_thumbnailRefresh(new QTimer(this))
    , m_thumbnailColumnWidth(82)
    , m_worker(nullptr)
    , m_nextRecordId(1)
    , m_hasCompared(false)
    , m_comparing(false)
    , m_lastElapsedMs(0)
{
    qRegisterMetaType<QVector<BatchCluster>>("QVector<BatchCluster>");

    // Column dragging emits sectionResized continuously, so the thumbnail
    // rescale and the row-height relayout run once the drag settles.
    m_thumbnailRefresh->setSingleShot(true);
    m_thumbnailRefresh->setInterval(40);
    connect(m_thumbnailRefresh, &QTimer::timeout, this, &BatchComparePage::updateThumbnails);

    setAcceptDrops(true);

    QVBoxLayout* root = new QVBoxLayout(this);
    root->setContentsMargins(24, 16, 24, 16);
    root->setSpacing(10);

    QHBoxLayout* header = new QHBoxLayout;
    m_backButton = new QPushButton(this);
    m_backButton->setObjectName(QStringLiteral("secondaryButton"));
    m_titleLabel = new QLabel(this);
    m_titleLabel->setStyleSheet(QStringLiteral("font-size:20px;font-weight:600;color:#1f2937;"));
    header->addWidget(m_backButton);
    header->addSpacing(10);
    header->addWidget(m_titleLabel);
    header->addStretch(1);
    root->addLayout(header);
    connect(m_backButton, &QPushButton::released, this, &BatchComparePage::backRequested);

    m_addFolderButton = new QPushButton(this);
    m_addFolderButton->setObjectName(QStringLiteral("secondaryButton"));
    m_addImagesButton = new QPushButton(this);
    m_addImagesButton->setObjectName(QStringLiteral("secondaryButton"));
    m_invertButton = new QPushButton(this);
    m_invertButton->setObjectName(QStringLiteral("secondaryButton"));
    m_removeButton = new QPushButton(this);
    m_removeButton->setObjectName(QStringLiteral("secondaryButton"));
    m_deleteButton = new QPushButton(this);
    m_deleteButton->setObjectName(QStringLiteral("secondaryButton"));
    m_compareButton = new QPushButton(this);
    m_compareButton->setObjectName(QStringLiteral("primaryButton"));

    connect(m_addFolderButton, &QPushButton::released, this, &BatchComparePage::chooseFolder);
    connect(m_addImagesButton, &QPushButton::released, this, &BatchComparePage::chooseImages);
    connect(m_invertButton, &QPushButton::released, this, &BatchComparePage::invertChecked);
    connect(m_removeButton, &QPushButton::released, this, &BatchComparePage::removeChecked);
    connect(m_deleteButton, &QPushButton::released, this, &BatchComparePage::deleteUncheckedFiles);
    connect(m_compareButton, &QPushButton::released, this, &BatchComparePage::startCompare);

    QHBoxLayout* controls = new QHBoxLayout;
    controls->addWidget(m_addFolderButton);
    controls->addWidget(m_addImagesButton);
    controls->addWidget(m_invertButton);
    controls->addSpacing(8);
    controls->addWidget(m_removeButton);
    controls->addWidget(m_deleteButton);
    controls->addStretch(1);
    controls->addWidget(m_compareButton);
    controls->addSpacing(12);
    m_policyLabel = new QLabel(this);
    controls->addWidget(m_policyLabel);
    m_policyButton = new QPushButton(this);
    m_policyButton->setObjectName(QStringLiteral("secondaryButton"));
    connect(m_policyButton, &QPushButton::released, this,
            &BatchComparePage::editKeepPolicy);
    controls->addWidget(m_policyButton);
    m_advancedButton = new QPushButton(this);
    m_advancedButton->setObjectName(QStringLiteral("secondaryButton"));
    connect(m_advancedButton, &QPushButton::released, this,
            &BatchComparePage::editCompareOptions);
    controls->addWidget(m_advancedButton);
    root->addLayout(controls);

    QSettings settings;
    m_keepRules = decodeKeepRules(settings.value(QStringLiteral("batchImage/keepRules"))
                                      .toStringList(),
                                  true);
    m_keepAll = settings.value(QStringLiteral("batchImage/keepAll"), false).toBool();
    for (const QString& path :
         settings.value(QStringLiteral("batchImage/uncheckedPaths")).toStringList()) {
        m_uncheckedMemory.insert(path.toLower());
    }
    updatePolicyButton();
    loadCompareOptions();

    QHBoxLayout* searchRow = new QHBoxLayout;
    m_searchLabel = new QLabel(this);
    searchRow->addWidget(m_searchLabel);
    m_search->setClearButtonEnabled(true);
    m_search->setMaximumWidth(280);
    m_search->hide();
    searchRow->addWidget(m_search);
    searchRow->addSpacing(18);
    searchRow->addWidget(m_progress, 1);
    m_progress->setRange(0, 1);
    m_progress->setValue(0);
    root->addLayout(searchRow);
    connect(m_search, &QLineEdit::textChanged, this, &BatchComparePage::searchChanged);

    m_tree->setColumnCount(ColumnCount);
    m_tree->setRootIsDecorated(true);
    m_tree->setItemsExpandable(true);
    m_tree->setExpandsOnDoubleClick(true);
    m_tree->setIndentation(kTreeIndentation);
    m_tree->setAlternatingRowColors(true);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setUniformRowHeights(false);
    m_tree->setItemDelegate(m_delegate);
    m_tree->header()->setSectionsClickable(true);
    m_tree->header()->setSectionsMovable(true);
    m_tree->header()->setSortIndicatorShown(false);
    m_tree->header()->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setMinimumSectionSize(kFallbackMinColumnWidth);
    m_tree->header()->resizeSection(CheckColumn, 42);
    m_tree->header()->resizeSection(ThumbnailColumn, m_thumbnailColumnWidth);
    m_tree->header()->resizeSection(NameColumn, 190);
    m_tree->header()->resizeSection(ResolutionColumn, 92);
    m_tree->header()->resizeSection(TypeColumn, 68);
    m_tree->header()->resizeSection(SizeColumn, 96);
    m_tree->header()->resizeSection(ModifiedColumn, 142);
    m_tree->header()->resizeSection(PathColumn, 310);
    m_tree->header()->resizeSection(DepthColumn, 72);
    m_delegate->setThumbnailColumnWidth(m_thumbnailColumnWidth);

    connect(m_tree, &QTreeWidget::customContextMenuRequested,
            this, &BatchComparePage::showTreeContextMenu);
    connect(m_tree->header(), &QHeaderView::customContextMenuRequested,
            this, &BatchComparePage::showHeaderContextMenu);
    connect(m_tree->header(), &QHeaderView::sectionClicked,
            this, &BatchComparePage::handleHeaderClicked);
    connect(m_tree->header(), &QHeaderView::sectionResized,
            this, &BatchComparePage::onSectionResized);
    connect(m_tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem*, int) {
        updateStatus();
    });
    connect(m_tree, &QTreeWidget::itemDoubleClicked,
            this, &BatchComparePage::openItem);

    m_tree->setAcceptDrops(true);
    m_tree->viewport()->setAcceptDrops(true);
    m_tree->installEventFilter(this);
    m_tree->viewport()->installEventFilter(this);
    root->addWidget(m_tree, 1);
    root->addWidget(m_log);

    m_status->setStyleSheet(QStringLiteral("color:#64748b;"));
    root->addWidget(m_status);

    QShortcut* findShortcut = new QShortcut(QKeySequence::Find, this);
    findShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(findShortcut, &QShortcut::activated, this, [this]() {
        m_search->show();
        m_search->setFocus();
        m_search->selectAll();
    });

    retranslate();
    updateMinimumColumnWidth();
}

void BatchComparePage::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::LanguageChange) {
        retranslate();
    }
    QWidget::changeEvent(event);
}

void BatchComparePage::retranslate()
{
    m_backButton->setText(tr("Back to mode selection"));
    m_titleLabel->setText(tr("Batch image comparison"));
    m_addFolderButton->setText(tr("Choose folder"));
    m_addImagesButton->setText(tr("Choose images"));
    m_invertButton->setText(tr("Invert"));
    m_removeButton->setText(tr("Remove checked"));
    m_deleteButton->setText(tr("Move unchecked to Recycle Bin"));
    m_compareButton->setText(tr("Start comparison"));
    m_policyLabel->setText(tr("Selection policy"));
    m_policyButton->setText(tr("Edit priorities..."));
    m_advancedButton->setText(tr("Advanced..."));
    updatePolicyButton();
    m_searchLabel->setText(tr("Locate"));
    m_search->setPlaceholderText(tr("Ctrl+F to search name or path"));

    // Column headers. The user can hide and reorder columns, so the header keeps
    // its layout and only the labels change.
    m_baseHeaders = {
        tr("Selected"),   tr("Thumbnail"), tr("Name"),     tr("Resolution"), tr("Type"),
        tr("Size"),       tr("Modified"),  tr("Location"), tr("Bit depth"),
    };
    if (m_tree->headerItem() == nullptr) {
        m_tree->setHeaderLabels(m_baseHeaders);
    } else {
        for (int i = 0; i < m_baseHeaders.size() && i < m_tree->columnCount(); ++i) {
            m_tree->headerItem()->setText(i, m_baseHeaders.at(i));
        }
    }
    m_tree->header()->setToolTip(
        tr("Click: ascending / descending / unsorted\n"
           "Ctrl+click: add a secondary sort field\n"
           "Right-click: show or hide columns; drag headers to reorder"));

    // Group headings and the status line are derived from state, so they are
    // regenerated rather than stored.
    refreshGroupLabels();
    updateStatus();
    if (m_hasCompared) {
        // Same message as compareFinished(), rebuilt for the new language.
        m_progress->setFormat(tr("Comparison finished - %1 images - %2")
                                  .arg(m_records.size())
                                  .arg(formatutils::durationLabel(m_lastElapsedMs)));
    } else if (m_progress->value() == m_progress->minimum()) {
        m_progress->setFormat(tr("Waiting to compare"));
    }
}

void BatchComparePage::chooseFolder()
{
    const QString folder = QFileDialog::getExistingDirectory(
        this, tr("Choose an image folder"),
        pathmemory::startFolder(QStringLiteral("batchImageFolder"),
                                pathmemory::imagesDirectory()));
    if (folder.isEmpty()) {
        return;
    }
    pathmemory::remember(QStringLiteral("batchImageFolder"), folder);

    QApplication::setOverrideCursor(Qt::WaitCursor);
    QStringList paths;
    QDirIterator iterator(folder, QDir::Files, QDirIterator::Subdirectories);
    while (iterator.hasNext()) {
        const QString path = iterator.next();
        if (isSupportedImageFile(path)) {
            paths.append(path);
        }
    }
    addImagePaths(paths);
    QApplication::restoreOverrideCursor();
}

void BatchComparePage::chooseImages()
{
    const QStringList paths = QFileDialog::getOpenFileNames(
        this, tr("Choose images"),
        pathmemory::startFile(QStringLiteral("batchImageFiles"),
                              pathmemory::imagesDirectory()),
        imageFileFilter());
    if (!paths.isEmpty()) {
        pathmemory::remember(QStringLiteral("batchImageFiles"), paths.first());
    }
    addImagePaths(paths);
}

void BatchComparePage::invertChecked()
{
    const QVector<QTreeWidgetItem*> items = allChildItems();
    for (QTreeWidgetItem* item : items) {
        item->setCheckState(CheckColumn,
                            item->checkState(CheckColumn) == Qt::Checked ? Qt::Unchecked
                                                                         : Qt::Checked);
    }
    updateStatus();
}

void BatchComparePage::removeChecked()
{
    removeItems(checkedItems());
}

void BatchComparePage::deleteUncheckedFiles()
{
    const QVector<QTreeWidgetItem*> unchecked = uncheckedItems();
    applog::info(QStringLiteral("Batch image: moving %1 unchecked images to the "
                                "Recycle Bin (requested)")
                     .arg(unchecked.size()));
    if (unchecked.isEmpty()) {
        QMessageBox::information(
            this, tr("Move unchecked to Recycle Bin"),
            tr("All images are checked; there is nothing unchecked to move."));
        return;
    }
    deleteFiles(unchecked);
}

void BatchComparePage::startCompare()
{
    if (m_comparing) {
        return;
    }
    if (m_thread && m_thread->isRunning()) {
        return;
    }

    const QVector<QTreeWidgetItem*> checked = checkedItems();
    if (checked.size() < 2) {
        QMessageBox::information(
            this, tr("Start comparison"), tr("Select at least two images to compare."));
        return;
    }

    m_compareRecordIds.clear();
    QVector<QString> paths;
    QStringList uncheckedPaths;
    for (QTreeWidgetItem* item : allChildItems()) {
        const RowData* row = recordForItem(item);
        if (row != nullptr && item->checkState(CheckColumn) == Qt::Unchecked) {
            uncheckedPaths << row->path.toLower();
        }
    }
    QSettings().setValue(QStringLiteral("batchImage/uncheckedPaths"), uncheckedPaths);
    for (QTreeWidgetItem* item : checked) {
        const int id = item->data(CheckColumn, kRecordIdRole).toInt();
        if (m_records.contains(id)) {
            m_compareRecordIds.append(id);
            paths.append(m_records.value(id).path);
        }
    }
    if (paths.size() < 2) {
        return;
    }

    m_comparing = true;
    m_compareButton->setEnabled(false);
    m_invertButton->setEnabled(false);
    m_removeButton->setEnabled(false);
    m_deleteButton->setEnabled(false);
    m_search->setEnabled(false);
    m_policyButton->setEnabled(false);
    m_advancedButton->setEnabled(false);

    m_log->clear();
    m_log->info(tr("Keep policy: %1")
                    .arg(keepPrioritySummary(m_keepRules, m_keepAll)));

    m_worker = new BatchCompareWorker(paths, m_compareOptions);
    m_thread = new QThread(this);
    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::started, m_worker, &BatchCompareWorker::run);
    connect(m_worker, &BatchCompareWorker::progressChanged,
            this, &BatchComparePage::onProgressChanged, Qt::QueuedConnection);
    connect(m_worker, &BatchCompareWorker::logMessage, this,
            &BatchComparePage::onWorkerLog, Qt::QueuedConnection);
    connect(m_worker, &BatchCompareWorker::finished,
            this, &BatchComparePage::compareFinished, Qt::QueuedConnection);
    connect(m_worker, &BatchCompareWorker::failed,
            this, &BatchComparePage::compareFailed, Qt::QueuedConnection);
    connect(m_thread, &QThread::finished,
            this, &BatchComparePage::onCompareThreadFinished, Qt::QueuedConnection);
    connect(m_worker, &BatchCompareWorker::finished, m_thread, &QThread::quit);
    connect(m_worker, &BatchCompareWorker::failed, m_thread, &QThread::quit);
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_thread, &QThread::finished, m_thread, &QObject::deleteLater);

    m_progress->setRange(0, 1);
    m_progress->setValue(0);
    m_progress->setFormat(tr("Comparing..."));
    m_thread->start();
    if (m_minimizeToTray) {
        comparisonnotifier::minimizeToTray();
    }
}

void BatchComparePage::onWorkerLog(int level, const QString& message)
{
    m_log->append(static_cast<ComparisonLogLevel>(level), message);
}

void BatchComparePage::compareFinished(QVector<BatchCluster> clusters, qint64 elapsedMs)
{
    int compared = 0;
    int duplicateGroups = 0;
    for (const BatchCluster& cluster : clusters) {
        compared += cluster.rows.size();
        if (cluster.duplicate) {
            ++duplicateGroups;
        }
    }
    rebuildGroupedTree(std::move(clusters));
    m_compareRecordIds.clear();
    m_hasCompared = true;
    m_progress->setRange(0, 1);
    m_progress->setValue(1);
    // The comparison time is part of the completion message, next to the count
    // of images it covered.
    m_lastElapsedMs = elapsedMs;
    m_progress->setFormat(tr("Comparison finished - %1 images - %2")
                              .arg(m_records.size())
                              .arg(formatutils::durationLabel(elapsedMs)));
    comparisonnotifier::notify(
        tr("Batch image comparison finished"),
        tr("%1 images compared, %2 duplicate groups, %3")
            .arg(compared)
            .arg(duplicateGroups)
            .arg(formatutils::durationValue(elapsedMs)));
}

void BatchComparePage::compareFailed(const QString& message)
{
    m_progress->setFormat(tr("Comparison failed"));
    QMessageBox::warning(this, tr("Comparison failed"), message);
}

void BatchComparePage::onProgressChanged(int done, int total)
{
    if (total <= 0) {
        return;
    }
    m_progress->setRange(0, total);
    m_progress->setValue(done);
    m_progress->setFormat(QStringLiteral("%p%"));
}

void BatchComparePage::onCompareThreadFinished()
{
    m_comparing = false;
    m_invertButton->setEnabled(true);
    m_removeButton->setEnabled(true);
    m_deleteButton->setEnabled(true);
    m_compareButton->setEnabled(true);
    m_search->setEnabled(true);
    m_policyButton->setEnabled(true);
    m_advancedButton->setEnabled(true);
    updateStatus();
}

void BatchComparePage::onSectionResized(int column, int oldSize, int newSize)
{
    Q_UNUSED(oldSize);
    if (column != ThumbnailColumn) {
        return;
    }

    // Keep the thumbnail column wide enough to be readable; every other column
    // may shrink down to the header's minimum section size.
    if (newSize < kMinThumbnailColumnWidth) {
        m_tree->header()->resizeSection(column, kMinThumbnailColumnWidth);
        return;
    }
    if (newSize == m_thumbnailColumnWidth) {
        return;
    }

    m_thumbnailColumnWidth = newSize;
    m_delegate->setThumbnailColumnWidth(newSize);

    // Re-querying the size hints updates every row height, and the repaint
    // redraws the thumbnails at the new width. Both are coalesced so that a
    // continuous column drag does not rescale the images on every pixel.
    m_thumbnailRefresh->start();
}

void BatchComparePage::updateThumbnails()
{
    if (m_records.isEmpty()) {
        return;
    }
    m_tree->doItemsLayout();
    m_tree->viewport()->update();
    updateMinimumColumnWidth();
}

// The left-aligned checkbox sits at the start of the first column's cell. That
// cell begins after the tree's own offset, which is two indentation steps (the
// item level plus the expand/collapse branch) — matching what the view reports
// for a laid-out row. The first column therefore only has to reach past that
// offset by the checkbox width plus a small margin.
void BatchComparePage::updateMinimumColumnWidth()
{
    QStyleOptionButton indicator;
    indicator.state = QStyle::State_Enabled;
    indicator.rect = QRect(0, 0, 100, 100);
    const int boxWidth =
        std::max(1, m_tree->style()
                         ->subElementRect(QStyle::SE_ItemViewItemCheckIndicator,
                                          &indicator, m_tree)
                         .width());

    const int offset = m_tree->indentation() * 2;
    const int needed = offset + boxWidth + 2;
    if (needed != m_tree->header()->minimumSectionSize()) {
        m_tree->header()->setMinimumSectionSize(needed);
    }
    enforceCheckColumnMinimum();
}

// Shrinking must never clip the checkbox; a resize that lands below the minimum
// is pushed back up.
void BatchComparePage::enforceCheckColumnMinimum()
{
    QHeaderView* header = m_tree->header();
    if (header->sectionSize(CheckColumn) < header->minimumSectionSize()) {
        header->resizeSection(CheckColumn, header->minimumSectionSize());
    }
}

void BatchComparePage::addImagePaths(const QStringList& paths)
{
    int added = 0;
    for (const QString& path : paths) {
        int recordId = -1;
        if (isSupportedImageFile(path) && addImagePath(path, recordId)) {
            addRecordToDisplay(recordId);
            ++added;
        }
    }

    if (added > 0) {
        applog::info(QStringLiteral("Batch image: added %1 images, %2 in list")
                         .arg(added)
                         .arg(m_records.size()));
        m_progress->setRange(0, 1);
        m_progress->setValue(0);
        m_progress->setFormat(tr("Added %1, waiting to compare").arg(added));
        applySort();
        refreshGroupLabels();
        // The new rows have no geometry yet, so the minimum is measured once
        // the tree has laid them out.
        QTimer::singleShot(0, this, &BatchComparePage::updateMinimumColumnWidth);
    }
    updateStatus();
}

bool BatchComparePage::addImagePath(const QString& path, int& recordId)
{
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) {
        return false;
    }
    const QString canonical = info.canonicalFilePath();
    if (canonical.isEmpty()) {
        return false;
    }
    const QString pathKey = canonical.toLower();
    if (m_canonicalPaths.contains(pathKey)) {
        return false;
    }

    QImage image;
    if (!imageio::readImage(path, image)) {
        return false;
    }

    RowData row;
    row.id = m_nextRecordId++;
    row.path = canonical;
    row.name = info.fileName();
    row.type = fileTypeName(info.suffix());
    row.resolution = QStringLiteral("%1x%2").arg(image.width()).arg(image.height());
    row.fileSize = info.size();
    row.sizeText = humanSize(row.fileSize);
    row.modified = info.lastModified();
    row.modifiedText = row.modified.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    row.bitDepth = tr("%1 bit").arg(image.depth());
    row.width = image.width();
    row.height = image.height();
    row.depth = image.depth();
    QImage thumbnail = image;
    if (thumbnail.width() > kMaxThumbnailSize || thumbnail.height() > kMaxThumbnailSize) {
        thumbnail = thumbnail.scaled(kMaxThumbnailSize, kMaxThumbnailSize,
                                     Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    row.thumbnail = thumbnail.convertToFormat(QImage::Format_RGB888);

    recordId = row.id;
    m_records.insert(recordId, row);
    m_canonicalPaths.insert(pathKey);
    return true;
}

QTreeWidgetItem* BatchComparePage::createChildItem(int recordId, bool checked)
{
    const auto iterator = m_records.constFind(recordId);
    if (iterator == m_records.constEnd()) {
        return nullptr;
    }
    const RowData& row = iterator.value();

    QTreeWidgetItem* item = new QTreeWidgetItem;
    item->setData(CheckColumn, kRecordIdRole, recordId);
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
    item->setCheckState(CheckColumn, checked ? Qt::Checked : Qt::Unchecked);
    if (!row.thumbnail.isNull()) {
        item->setData(ThumbnailColumn, kThumbnailImageRole, row.thumbnail);
    }
    item->setText(NameColumn, row.name);
    item->setText(ResolutionColumn, row.resolution);
    item->setText(TypeColumn, row.type);
    item->setText(SizeColumn, row.sizeText);
    item->setText(ModifiedColumn, row.modifiedText);
    item->setText(PathColumn, row.path);
    item->setText(DepthColumn, row.bitDepth);
    item->setTextAlignment(SizeColumn, Qt::AlignRight | Qt::AlignVCenter);
    item->setTextAlignment(DepthColumn, Qt::AlignRight | Qt::AlignVCenter);
    item->setToolTip(PathColumn, row.path);
    return item;
}

QTreeWidgetItem* BatchComparePage::createGroup(const QString& baseLabel)
{
    QTreeWidgetItem* group = new QTreeWidgetItem(m_tree);
    group->setData(CheckColumn, kGroupBaseRole, baseLabel);
    group->setFirstColumnSpanned(true);
    group->setFlags(Qt::ItemIsEnabled);
    group->setText(CheckColumn, baseLabel);
    group->setExpanded(true);
    group->setBackground(CheckColumn, QBrush(QColor(232, 237, 243)));
    group->setForeground(CheckColumn, QBrush(QColor(51, 65, 85)));
    QFont font = group->font(CheckColumn);
    font.setBold(true);
    group->setFont(CheckColumn, font);
    return group;
}

QTreeWidgetItem* BatchComparePage::ensureAddGroup()
{
    const QString wanted = m_hasCompared ? tr("Newly added") : tr("Waiting to compare");
    for (int i = m_tree->topLevelItemCount() - 1; i >= 0; --i) {
        QTreeWidgetItem* group = m_tree->topLevelItem(i);
        if (group->data(CheckColumn, kGroupBaseRole).toString() == wanted) {
            return group;
        }
    }
    return createGroup(wanted);
}

void BatchComparePage::addRecordToDisplay(int recordId)
{
    QTreeWidgetItem* group = ensureAddGroup();
    const RowData& row = m_records.value(recordId);
    group->addChild(createChildItem(recordId,
                                    !m_uncheckedMemory.contains(row.path.toLower())));
    sortGroupChildren(group);
}

void BatchComparePage::rebuildGroupedTree(QVector<BatchCluster> clusters)
{
    m_tree->clear();
    QVector<int> singles;

    for (const BatchCluster& cluster : clusters) {
        QVector<int> ids;
        for (const int localRow : cluster.rows) {
            if (localRow >= 0 && localRow < m_compareRecordIds.size()) {
                ids.append(m_compareRecordIds.at(localRow));
            }
        }
        if (ids.isEmpty()) {
            continue;
        }
        if (!cluster.duplicate) {
            singles += ids;
            continue;
        }

        const int winner = m_keepAll ? -1 : chooseWinnerId(ids);
        QTreeWidgetItem* group = createGroup(
            tr("Similar group - similarity %1%").arg(cluster.similarity * 100.0, 0, 'f', 1));
        group->setData(CheckColumn, kGroupDuplicateRole, true);
        for (const int id : ids) {
            group->addChild(createChildItem(id, m_keepAll || id == winner));
        }
        sortGroupChildren(group);
    }

    if (!singles.isEmpty()) {
        QTreeWidgetItem* group = createGroup(tr("No duplicates"));
        for (const int id : singles) {
            group->addChild(createChildItem(id, true));
        }
        sortGroupChildren(group);
    }

    m_hasCompared = true;
    refreshGroupLabels();
    updateHeaderLabels();
    applySort();
    updateStatus();
}

void BatchComparePage::refreshGroupLabels()
{
    for (int i = m_tree->topLevelItemCount() - 1; i >= 0; --i) {
        QTreeWidgetItem* group = m_tree->topLevelItem(i);
        const int count = group->childCount();
        if (count == 0) {
            delete m_tree->takeTopLevelItem(i);
            continue;
        }
        const QString base = group->data(CheckColumn, kGroupBaseRole).toString();
        group->setText(CheckColumn, tr("%1 - %2 images").arg(base).arg(count));
    }
}

QVector<QTreeWidgetItem*> BatchComparePage::allChildItems() const
{
    QVector<QTreeWidgetItem*> items;
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* group = m_tree->topLevelItem(i);
        for (int j = 0; j < group->childCount(); ++j) {
            items.append(group->child(j));
        }
    }
    return items;
}

bool BatchComparePage::isGroupItem(const QTreeWidgetItem* item) const
{
    return item && item->parent() == nullptr && item->data(CheckColumn, kRecordIdRole).toInt() <= 0;
}

QVector<QTreeWidgetItem*> BatchComparePage::groupChildren(
    const QTreeWidgetItem* group) const
{
    QVector<QTreeWidgetItem*> items;
    if (!isGroupItem(group) || !group->childCount()) {
        return items;
    }
    // QTreeWidgetItem::child() is non-const; the items themselves are only read
    // by the callers that use this vector for checking state.
    QTreeWidgetItem* mutableGroup = const_cast<QTreeWidgetItem*>(group);
    for (int i = 0; i < mutableGroup->childCount(); ++i) {
        items.append(mutableGroup->child(i));
    }
    return items;
}

QVector<QTreeWidgetItem*> BatchComparePage::checkedItems() const
{
    QVector<QTreeWidgetItem*> items;
    for (QTreeWidgetItem* item : allChildItems()) {
        if (item->checkState(CheckColumn) == Qt::Checked) {
            items.append(item);
        }
    }
    return items;
}

QVector<QTreeWidgetItem*> BatchComparePage::uncheckedItems() const
{
    QVector<QTreeWidgetItem*> items;
    for (QTreeWidgetItem* item : allChildItems()) {
        if (item->checkState(CheckColumn) == Qt::Unchecked) {
            items.append(item);
        }
    }
    return items;
}

QVector<QTreeWidgetItem*> BatchComparePage::selectedChildItems() const
{
    QVector<QTreeWidgetItem*> items;
    for (QTreeWidgetItem* item : m_tree->selectedItems()) {
        if (recordForItem(item)) {
            items.append(item);
        }
    }
    return items;
}

QVector<QTreeWidgetItem*> BatchComparePage::contextTargetItems(
    QTreeWidgetItem* clicked) const
{
    QVector<QTreeWidgetItem*> items = selectedChildItems();
    if (!items.isEmpty()) {
        return items;
    }
    items = checkedItems();
    if (!items.isEmpty()) {
        return items;
    }
    if (clicked && recordForItem(clicked)) {
        items.append(clicked);
    }
    return items;
}

void BatchComparePage::removeItems(const QVector<QTreeWidgetItem*>& items)
{
    for (QTreeWidgetItem* item : items) {
        const int id = item->data(CheckColumn, kRecordIdRole).toInt();
        if (id > 0) {
            const auto record = m_records.constFind(id);
            if (record != m_records.constEnd()) {
                m_canonicalPaths.remove(record.value().path.toLower());
            }
            m_records.remove(id);
        }
        delete item;
    }
    refreshGroupLabels();
    applySort();
    updateStatus();
}

void BatchComparePage::setItemsChecked(const QVector<QTreeWidgetItem*>& items, bool checked)
{
    for (QTreeWidgetItem* item : items) {
        item->setCheckState(CheckColumn, checked ? Qt::Checked : Qt::Unchecked);
    }
    updateStatus();
}

void BatchComparePage::deleteFiles(const QVector<QTreeWidgetItem*>& items)
{
    if (items.isEmpty()) {
        QMessageBox::information(
            this, tr("Move to Recycle Bin"),
            tr("Select or check the images to move to the Recycle Bin first."));
        return;
    }

    if (QMessageBox::question(
            this, tr("Move to Recycle Bin"),
            tr("Move %1 image files to the Recycle Bin?\n\nThe files can be "
               "restored from there.")
                .arg(items.size()))
        != QMessageBox::Yes) {
        return;
    }

    QVector<QTreeWidgetItem*> moved;
    QStringList errors;
    for (QTreeWidgetItem* item : items) {
        const RowData* row = recordForItem(item);
        if (row && QFile::moveToTrash(row->path)) {
            moved.append(item);
        } else if (row) {
            errors.append(row->path);
        }
    }
    removeItems(moved);
    if (!errors.isEmpty()) {
        QMessageBox::warning(
            this, tr("Move to Recycle Bin"),
            tr("These %1 files could not be moved to the Recycle Bin:\n%2")
                .arg(errors.size())
                .arg(errors.join(QLatin1Char('\n'))));
    }
}

int BatchComparePage::chooseWinnerId(const QVector<int>& recordIds) const
{
    if (recordIds.isEmpty() || m_keepAll) {
        return -1;
    }

    int winner = recordIds.first();
    for (const int id : recordIds) {
        if (id != winner
            && betterByRules(m_records.value(id), m_records.value(winner))) {
            winner = id;
        }
    }
    return winner;
}

qint64 BatchComparePage::ruleValue(const RowData& row, KeepCriterion criterion) const
{
    switch (criterion) {
        case KeepCriterion::Resolution:
            return static_cast<qint64>(row.width) * row.height;
        case KeepCriterion::FileSize:
            return row.fileSize;
        case KeepCriterion::Modified:
            return row.modified.toMSecsSinceEpoch();
        case KeepCriterion::BitDepth:
            return row.depth;
    }
    return 0;
}

bool BatchComparePage::betterByRules(const RowData& left, const RowData& right) const
{
    for (const KeepRule& rule : m_keepRules) {
        const qint64 leftValue = ruleValue(left, rule.criterion);
        const qint64 rightValue = ruleValue(right, rule.criterion);
        if (leftValue == rightValue) {
            continue;
        }
        return rule.direction == KeepDirection::Higher ? leftValue > rightValue
                                                       : leftValue < rightValue;
    }
    return false;
}

void BatchComparePage::editCompareOptions()
{
    BatchImageSettingsDialog dialog(m_compareOptions, m_minimizeToTray, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    m_compareOptions = dialog.options();
    m_minimizeToTray = dialog.minimizeToTray();
    saveCompareOptions();
    applog::info(QStringLiteral("Batch image options changed: method=%1 threshold=%2 "
                                "discard=%3 fast=%4 prefilter=%5 lowPriority=%6 "
                                "minimizeToTray=%7")
                     .arg(m_compareOptions.method)
                     .arg(m_compareOptions.threshold)
                     .arg(m_compareOptions.discardBlocks)
                     .arg(m_compareOptions.fastMode)
                     .arg(m_compareOptions.fastPrefilter)
                     .arg(m_compareOptions.lowPriority)
                     .arg(m_minimizeToTray));
}

void BatchComparePage::loadCompareOptions()
{
    QSettings settings;
    m_compareOptions.method =
        qBound(0, settings.value(QStringLiteral("batchImage/method"), 0).toInt(), 2);
    m_compareOptions.threshold =
        qBound(0.50, settings.value(QStringLiteral("batchImage/threshold"), 0.78).toDouble(),
               0.99);
    m_compareOptions.discardBlocks =
        qBound(0, settings.value(QStringLiteral("batchImage/discardBlocks"), 4).toInt(), 15);
    m_compareOptions.fastMode =
        settings.value(QStringLiteral("batchImage/fastMode"), false).toBool();
    m_compareOptions.fastPrefilter =
        qBound(0.50,
               settings.value(QStringLiteral("batchImage/fastPrefilter"), 0.80).toDouble(),
               0.99);
    m_compareOptions.lowPriority =
        settings.value(QStringLiteral("batchImage/lowPriority"), false).toBool();
    m_minimizeToTray =
        settings.value(QStringLiteral("batchImage/minimizeToTray"), false).toBool();

    if (m_compareOptions.method == 0) {
        m_compareOptions.discardBlocks = 4;
        m_compareOptions.fastMode = false;
        m_compareOptions.fastPrefilter = 0.80;
    } else if (m_compareOptions.method == 1) {
        m_compareOptions.discardBlocks = 4;
        m_compareOptions.fastMode = true;
        m_compareOptions.fastPrefilter = 0.80;
    }
}

void BatchComparePage::saveCompareOptions()
{
    QSettings settings;
    settings.setValue(QStringLiteral("batchImage/method"), m_compareOptions.method);
    settings.setValue(QStringLiteral("batchImage/threshold"), m_compareOptions.threshold);
    settings.setValue(QStringLiteral("batchImage/discardBlocks"),
                      m_compareOptions.discardBlocks);
    settings.setValue(QStringLiteral("batchImage/fastMode"), m_compareOptions.fastMode);
    settings.setValue(QStringLiteral("batchImage/fastPrefilter"),
                      m_compareOptions.fastPrefilter);
    settings.setValue(QStringLiteral("batchImage/lowPriority"), m_compareOptions.lowPriority);
    settings.setValue(QStringLiteral("batchImage/minimizeToTray"), m_minimizeToTray);
}

void BatchComparePage::editKeepPolicy()
{
    KeepPolicyDialog dialog(m_keepRules, true, m_keepAll, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    m_keepRules = dialog.rules();
    m_keepAll = dialog.keepAll();

    QSettings settings;
    settings.setValue(QStringLiteral("batchImage/keepRules"), encodeKeepRules(m_keepRules));
    settings.setValue(QStringLiteral("batchImage/keepAll"), m_keepAll);

    updatePolicyButton();
    applyPolicyToChecks();
    updateStatus();
}

void BatchComparePage::updatePolicyButton()
{
    m_policyButton->setToolTip(keepPrioritySummary(m_keepRules, m_keepAll));
}

void BatchComparePage::applyPolicyToChecks()
{
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* group = m_tree->topLevelItem(i);
        // Only duplicate groups have a choice to make. Unmatched images stay
        // checked, otherwise applying a policy would uncheck all but one of them.
        if (!group->data(CheckColumn, kGroupDuplicateRole).toBool()) {
            continue;
        }
        const QVector<QTreeWidgetItem*> members = groupChildren(group);
        if (members.isEmpty()) {
            continue;
        }
        if (m_keepAll) {
            setItemsChecked(members, true);
            continue;
        }

        QVector<int> ids;
        ids.reserve(members.size());
        for (QTreeWidgetItem* item : members) {
            ids.append(item->data(CheckColumn, kRecordIdRole).toInt());
        }
        const int winner = chooseWinnerId(ids);
        for (QTreeWidgetItem* item : members) {
            item->setCheckState(CheckColumn,
                                item->data(CheckColumn, kRecordIdRole).toInt() == winner
                                    ? Qt::Checked
                                    : Qt::Unchecked);
        }
    }
    updateStatus();
}

const BatchComparePage::RowData* BatchComparePage::recordForItem(
    const QTreeWidgetItem* item) const
{
    if (!item) {
        return nullptr;
    }
    const int id = item->data(CheckColumn, kRecordIdRole).toInt();
    const auto iterator = m_records.constFind(id);
    return iterator == m_records.constEnd() ? nullptr : &iterator.value();
}

BatchComparePage::RowData* BatchComparePage::recordForItem(QTreeWidgetItem* item)
{
    return const_cast<RowData*>(
        static_cast<const BatchComparePage*>(this)->recordForItem(item));
}

bool BatchComparePage::matchesSearch(const RowData& row, const QString& text) const
{
    return row.name.contains(text, Qt::CaseInsensitive)
           || row.path.contains(text, Qt::CaseInsensitive);
}

void BatchComparePage::showTreeContextMenu(const QPoint& position)
{
    QTreeWidgetItem* clicked = m_tree->itemAt(position);
    if (isGroupItem(clicked)) {
        showGroupContextMenu(clicked, position);
        return;
    }
    if (clicked && recordForItem(clicked) && !clicked->isSelected()) {
        m_tree->clearSelection();
        clicked->setSelected(true);
        m_tree->setCurrentItem(clicked);
    }

    const QVector<QTreeWidgetItem*> target = contextTargetItems(clicked);
    if (target.isEmpty()) {
        return;
    }

    QMenu menu(this);
    QAction* toggleAction = menu.addAction(tr("Check / uncheck"));
    QAction* invertAction = menu.addAction(tr("Invert"));
    menu.addSeparator();
    QAction* removeAction = menu.addAction(tr("Remove from list"));
    QAction* deleteAction = menu.addAction(tr("Move to Recycle Bin"));
    menu.addSeparator();
    QAction* copyAction = menu.addAction(tr("Copy"));
    QAction* propertyAction = menu.addAction(tr("Properties"));
    QAction* folderAction = menu.addAction(tr("Open containing folder"));
    menu.addSeparator();
    QAction* compareAction = menu.addAction(tr("Compare the checked images"));

    QAction* chosen = menu.exec(m_tree->viewport()->mapToGlobal(position));
    if (chosen == toggleAction) {
        bool anyChecked = false;
        for (QTreeWidgetItem* item : target) {
            anyChecked = anyChecked || item->checkState(CheckColumn) == Qt::Checked;
        }
        setItemsChecked(target, !anyChecked);
    } else if (chosen == invertAction) {
        invertChecked();
    } else if (chosen == removeAction) {
        removeItems(target);
    } else if (chosen == deleteAction) {
        deleteFiles(target);
    } else if (chosen == copyAction) {
        copyPaths(target);
    } else if (chosen == propertyAction) {
        showProperties(target);
    } else if (chosen == folderAction) {
        openContainingFolder(target);
    } else if (chosen == compareAction) {
        startCompare();
    }
}

void BatchComparePage::buildGroupMenu(QMenu& menu, const QTreeWidgetItem* group) const
{
    auto add = [&menu](GroupAction id, const QString& text) {
        QAction* action = menu.addAction(text);
        action->setData(static_cast<int>(id));
        return action;
    };

    add(GroupAction::ToggleExpand,
        group->isExpanded() ? tr("Collapse this group") : tr("Expand this group"));
    add(GroupAction::ExpandAll, tr("Expand all"));
    add(GroupAction::CollapseAll, tr("Collapse all"));
    menu.addSeparator();
    add(GroupAction::CheckAll, tr("Check every image in the group"));
    add(GroupAction::UncheckAll, tr("Uncheck every image in the group"));
    add(GroupAction::InvertChecked, tr("Invert the group"));
    add(GroupAction::KeepOnlyBest, tr("Keep only the policy-best image"));
    menu.addSeparator();
    add(GroupAction::OpenAll, tr("Open every image in the group"));
    add(GroupAction::OpenFolder, tr("Open containing folder"));
    menu.addSeparator();
    add(GroupAction::RemoveGroup, tr("Remove this group"));
    add(GroupAction::RemoveChecked, tr("Remove the checked images in the group"));
    add(GroupAction::DeleteChecked,
        tr("Move the checked files in the group to the Recycle Bin"));
    menu.addSeparator();
    add(GroupAction::Compare, tr("Compare the checked images"));

    // A group with no pictures left has nothing to act on, and "keep only the
    // best" is meaningless while the policy is "keep everything".
    const bool hasMembers = groupChildren(group).size() > 0;
    for (QAction* action : menu.actions()) {
        if (!action->isSeparator() && action->data().isValid()) {
            action->setEnabled(hasMembers);
        }
    }
    for (QAction* action : menu.actions()) {
        if (action->data().toInt() == static_cast<int>(GroupAction::KeepOnlyBest)) {
            action->setEnabled(hasMembers && !m_keepAll
                               && group->data(CheckColumn, kGroupDuplicateRole).toBool());
        }
    }
}

void BatchComparePage::applyGroupAction(QTreeWidgetItem* group, int actionId)
{
    if (!isGroupItem(group)) {
        return;
    }
    const QVector<QTreeWidgetItem*> members = groupChildren(group);
    const GroupAction action = static_cast<GroupAction>(actionId);

    auto checkedMembers = [&members]() {
        QVector<QTreeWidgetItem*> checked;
        for (QTreeWidgetItem* item : members) {
            if (item->checkState(CheckColumn) == Qt::Checked) {
                checked.append(item);
            }
        }
        return checked;
    };

    switch (action) {
        case GroupAction::ToggleExpand:
            group->setExpanded(!group->isExpanded());
            break;
        case GroupAction::ExpandAll:
            setAllGroupsExpanded(true);
            break;
        case GroupAction::CollapseAll:
            setAllGroupsExpanded(false);
            break;
        case GroupAction::CheckAll:
            setItemsChecked(members, true);
            break;
        case GroupAction::UncheckAll:
            setItemsChecked(members, false);
            break;
        case GroupAction::InvertChecked:
            for (QTreeWidgetItem* item : members) {
                item->setCheckState(CheckColumn,
                                    item->checkState(CheckColumn) == Qt::Checked
                                        ? Qt::Unchecked
                                        : Qt::Checked);
            }
            updateStatus();
            break;
        case GroupAction::KeepOnlyBest:
            keepOnlyBest(group);
            break;
        case GroupAction::OpenAll:
            for (QTreeWidgetItem* item : members) {
                const RowData* row = recordForItem(item);
                if (row) {
                    QDesktopServices::openUrl(QUrl::fromLocalFile(row->path));
                }
            }
            break;
        case GroupAction::OpenFolder:
            openContainingFolder(members);
            break;
        case GroupAction::RemoveGroup:
            removeItems(members);
            break;
        case GroupAction::RemoveChecked:
            removeItems(checkedMembers());
            break;
        case GroupAction::DeleteChecked:
            deleteFiles(checkedMembers());
            break;
        case GroupAction::Compare:
            startCompare();
            break;
    }
}

void BatchComparePage::showGroupContextMenu(QTreeWidgetItem* group, const QPoint& position)
{
    QMenu menu(this);
    buildGroupMenu(menu, group);
    QAction* chosen = menu.exec(m_tree->viewport()->mapToGlobal(position));
    if (chosen && chosen->data().isValid()) {
        applyGroupAction(group, chosen->data().toInt());
    }
}

void BatchComparePage::setAllGroupsExpanded(bool expanded)
{
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        m_tree->topLevelItem(i)->setExpanded(expanded);
    }
}

void BatchComparePage::keepOnlyBest(QTreeWidgetItem* group)
{
    if (m_keepAll || !group->data(CheckColumn, kGroupDuplicateRole).toBool()) {
        return;
    }
    QVector<QTreeWidgetItem*> members = groupChildren(group);
    if (members.isEmpty()) {
        return;
    }
    QVector<int> ids;
    for (QTreeWidgetItem* item : members) {
        ids.append(item->data(CheckColumn, kRecordIdRole).toInt());
    }
    const int winner = chooseWinnerId(ids);
    for (QTreeWidgetItem* item : members) {
        const int id = item->data(CheckColumn, kRecordIdRole).toInt();
        item->setCheckState(CheckColumn, id == winner ? Qt::Checked : Qt::Unchecked);
    }
    updateStatus();
}

void BatchComparePage::showHeaderContextMenu(const QPoint& position)
{
    QMenu menu(this);
    for (int column = ThumbnailColumn; column < ColumnCount; ++column) {
        QAction* action = menu.addAction(m_baseHeaders.at(column));
        action->setCheckable(true);
        action->setChecked(!m_tree->header()->isSectionHidden(column));
        connect(action, &QAction::triggered, this,
                [this, column, action]() {
                    const bool visible = action->isChecked();
                    m_tree->header()->setSectionHidden(column, !visible);
                    if (!visible) {
                        m_sortRules.erase(
                            std::remove_if(m_sortRules.begin(), m_sortRules.end(),
                                           [column](const SortRule& rule) {
                                               return rule.column == column;
                                           }),
                            m_sortRules.end());
                    }
                    updateHeaderLabels();
                    applySort();
                });
    }
    menu.exec(m_tree->header()->mapToGlobal(position));
}

void BatchComparePage::handleHeaderClicked(int column)
{
    if (column < NameColumn || column >= ColumnCount) {
        return;
    }
    const bool multiColumn = QApplication::keyboardModifiers().testFlag(Qt::ControlModifier);
    int index = -1;
    for (int i = 0; i < m_sortRules.size(); ++i) {
        if (m_sortRules.at(i).column == column) {
            index = i;
            break;
        }
    }

    if (index < 0) {
        if (!multiColumn) {
            m_sortRules.clear();
        }
        m_sortRules.append({column, Qt::AscendingOrder});
    } else if (m_sortRules.at(index).order == Qt::AscendingOrder) {
        if (multiColumn) {
            m_sortRules[index].order = Qt::DescendingOrder;
        } else {
            m_sortRules.clear();
            m_sortRules.append({column, Qt::DescendingOrder});
        }
    } else if (multiColumn) {
        m_sortRules.removeAt(index);
    } else {
        m_sortRules.clear();
    }

    updateHeaderLabels();
    applySort();
}

void BatchComparePage::openSelected()
{
    QVector<QTreeWidgetItem*> items = selectedChildItems();
    if (items.isEmpty()) {
        items = checkedItems();
    }
    if (!items.isEmpty()) {
        const RowData* row = recordForItem(items.first());
        if (row) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(row->path));
        }
    }
}

void BatchComparePage::openItem(QTreeWidgetItem* item, int column)
{
    Q_UNUSED(column);
    const RowData* row = recordForItem(item);
    if (row) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(row->path));
    }
}

void BatchComparePage::searchChanged(const QString& text)
{
    m_tree->clearSelection();
    const QString query = text.trimmed();
    if (query.isEmpty()) {
        return;
    }

    for (QTreeWidgetItem* item : allChildItems()) {
        const RowData* row = recordForItem(item);
        if (row && matchesSearch(*row, query)) {
            item->setSelected(true);
            m_tree->setCurrentItem(item);
            item->parent()->setExpanded(true);
            m_tree->scrollToItem(item);
            break;
        }
    }
}

void BatchComparePage::updateStatus()
{
    QStringList sortLabels;
    for (const SortRule& rule : m_sortRules) {
        sortLabels.append(QStringLiteral("%1 %2")
                              .arg(m_baseHeaders.value(rule.column))
                              .arg(rule.order == Qt::AscendingOrder ? QStringLiteral("↑")
                                                                    : QStringLiteral("↓")));
    }
    const QString sortText = sortLabels.isEmpty() ? tr("none") : sortLabels.join(QStringLiteral(" > "));
    m_status->setText(tr("%1 images, %2 checked, sorted by: %3, selection policy: %4")
                          .arg(m_records.size())
                          .arg(checkedItems().size())
                          .arg(sortText)
                          .arg(keepPrioritySummary(m_keepRules, m_keepAll)));
}

void BatchComparePage::updateHeaderLabels()
{
    for (int column = 0; column < ColumnCount; ++column) {
        QString label = m_baseHeaders.value(column);
        for (int i = 0; i < m_sortRules.size(); ++i) {
            if (m_sortRules.at(i).column == column) {
                label += QStringLiteral(" [%1%2]")
                             .arg(i + 1)
                             .arg(m_sortRules.at(i).order == Qt::AscendingOrder
                                      ? QStringLiteral("↑")
                                      : QStringLiteral("↓"));
                break;
            }
        }
        m_tree->headerItem()->setText(column, label);
    }

    if (m_sortRules.isEmpty()) {
        m_tree->header()->setSortIndicatorShown(false);
    } else {
        m_tree->header()->setSortIndicatorShown(true);
        m_tree->header()->setSortIndicator(m_sortRules.first().column,
                                           m_sortRules.first().order);
    }
}

void BatchComparePage::applySort()
{
    if (m_sortRules.isEmpty()) {
        return;
    }
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        sortGroupChildren(m_tree->topLevelItem(i));
    }
}

void BatchComparePage::sortGroupChildren(QTreeWidgetItem* group)
{
    if (!group || m_sortRules.isEmpty()) {
        return;
    }
    QList<QTreeWidgetItem*> children = group->takeChildren();
    std::stable_sort(children.begin(), children.end(),
                     [this](const QTreeWidgetItem* left, const QTreeWidgetItem* right) {
                         const RowData* leftData = recordForItem(left);
                         const RowData* rightData = recordForItem(right);
                         if (!leftData || !rightData) {
                             return false;
                         }
                         return compareRecords(*leftData, *rightData) < 0;
                     });
    group->addChildren(children);
}

int BatchComparePage::compareRecords(const RowData& left, const RowData& right) const
{
    for (const SortRule& rule : m_sortRules) {
        int result = 0;
        switch (rule.column) {
            case NameColumn:
                result = compareStrings(left.name, right.name, rule.order);
                break;
            case ResolutionColumn:
                result = compareValues(static_cast<qint64>(left.width) * left.height,
                                       static_cast<qint64>(right.width) * right.height,
                                       rule.order);
                if (result == 0) {
                    result = compareValues(left.width, right.width, rule.order);
                }
                break;
            case TypeColumn:
                result = compareStrings(left.type, right.type, rule.order);
                break;
            case SizeColumn:
                result = compareValues(left.fileSize, right.fileSize, rule.order);
                break;
            case ModifiedColumn:
                result = compareValues(left.modified.toMSecsSinceEpoch(),
                                       right.modified.toMSecsSinceEpoch(), rule.order);
                break;
            case PathColumn:
                result = compareStrings(left.path, right.path, rule.order);
                break;
            case DepthColumn:
                result = compareValues(left.depth, right.depth, rule.order);
                break;
            default:
                break;
        }
        if (result != 0) {
            return result;
        }
    }
    return 0;
}

int BatchComparePage::compareValues(qint64 left, qint64 right, Qt::SortOrder order) const
{
    if (left == right) {
        return 0;
    }
    return order == Qt::AscendingOrder ? (left < right ? -1 : 1) : (left > right ? -1 : 1);
}

int BatchComparePage::compareStrings(const QString& left, const QString& right,
                                     Qt::SortOrder order) const
{
    const int result = QString::compare(left, right, Qt::CaseInsensitive);
    if (result == 0) {
        return 0;
    }
    return order == Qt::AscendingOrder ? result : -result;
}

void BatchComparePage::copyPaths(const QVector<QTreeWidgetItem*>& items)
{
    QStringList paths;
    QList<QUrl> urls;
    for (QTreeWidgetItem* item : items) {
        const RowData* row = recordForItem(item);
        if (row) {
            paths.append(row->path);
            urls.append(QUrl::fromLocalFile(row->path));
        }
    }
    if (!urls.isEmpty()) {
        QMimeData* mime = new QMimeData;
        mime->setUrls(urls);
        mime->setText(paths.join('\n'));
        QApplication::clipboard()->setMimeData(mime);
    }
}

void BatchComparePage::showProperties(const QVector<QTreeWidgetItem*>& items)
{
    if (items.isEmpty()) {
        return;
    }
    const RowData* row = recordForItem(items.first());
    if (!row) {
        return;
    }
    const QString details =
        tr("Name: %1\nResolution: %2\nType: %3\nSize: %4\nModified: %5\nLocation: %6\n"
           "Bit depth: %7")
            .arg(row->name)
            .arg(row->resolution)
            .arg(row->type)
            .arg(row->sizeText)
            .arg(row->modifiedText)
            .arg(row->path)
            .arg(row->bitDepth);
    QMessageBox box(this);
    box.setWindowTitle(tr("Image properties"));
    box.setIcon(QMessageBox::NoIcon);
    box.setText(details);
    box.exec();
}

void BatchComparePage::openContainingFolder(const QVector<QTreeWidgetItem*>& items)
{
    if (items.isEmpty()) {
        return;
    }
    const RowData* row = recordForItem(items.first());
    if (row) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(row->path).absolutePath()));
    }
}

void BatchComparePage::dragEnterEvent(QDragEnterEvent* event)
{
    const QMimeData* mime = event->mimeData();
    if (mime && mime->hasUrls()) {
        for (const QUrl& url : mime->urls()) {
            if (!url.isLocalFile()) {
                continue;
            }
            const QString path = url.toLocalFile();
            if (QFileInfo(path).isDir() || isSupportedImageFile(path)) {
                event->acceptProposedAction();
                return;
            }
        }
    }
}

void BatchComparePage::dropEvent(QDropEvent* event)
{
    QStringList paths;
    const QMimeData* mime = event->mimeData();
    if (mime && mime->hasUrls()) {
        for (const QUrl& url : mime->urls()) {
            if (!url.isLocalFile()) {
                continue;
            }
            const QString path = url.toLocalFile();
            if (QFileInfo(path).isDir()) {
                QDirIterator iterator(path, QDir::Files, QDirIterator::Subdirectories);
                while (iterator.hasNext()) {
                    const QString candidate = iterator.next();
                    if (isSupportedImageFile(candidate)) {
                        paths.append(candidate);
                    }
                }
            } else if (isSupportedImageFile(path)) {
                paths.append(path);
            }
        }
    }
    if (!paths.isEmpty()) {
        addImagePaths(paths);
        event->acceptProposedAction();
    }
}

bool BatchComparePage::eventFilter(QObject* watched, QEvent* event)
{
    if (watched != m_tree && watched != m_tree->viewport()) {
        return QWidget::eventFilter(watched, event);
    }

    if (event->type() == QEvent::DragEnter) {
        auto* dragEvent = static_cast<QDragEnterEvent*>(event);
        dragEnterEvent(dragEvent);
        return dragEvent->isAccepted();
    }
    if (event->type() == QEvent::DragMove) {
        event->accept();
        return true;
    }
    if (event->type() == QEvent::Drop) {
        dropEvent(static_cast<QDropEvent*>(event));
        return true;
    }
    if (event->type() == QEvent::KeyPress) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (keyEvent->matches(QKeySequence::Find)) {
            m_search->show();
            m_search->setFocus();
            m_search->selectAll();
            return true;
        }
        if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            openSelected();
            return true;
        }
        if (keyEvent->key() == Qt::Key_Delete) {
            const QVector<QTreeWidgetItem*> selected = selectedChildItems();
            removeItems(selected.isEmpty() ? checkedItems() : selected);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
