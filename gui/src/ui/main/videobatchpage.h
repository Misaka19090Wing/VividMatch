#ifndef VIDEOBATCHPAGE_H
#define VIDEOBATCHPAGE_H

#include <QDateTime>
#include <QHash>
#include <QImage>
#include <QMetaType>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include "video_batch.hpp"
#include "keeppolicy.h"

class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QStyledItemDelegate;
class QThread;
class QTreeWidget;
class QTreeWidgetItem;
class ComparisonLogWidget;

// Ranks a group under the ordered rules, returning the index to keep or -1 for
// "keep everything". Free of page state so it is safe to call from a worker
// thread.
int rankVideoGroup(const QVector<KeepRule>& rules, bool keepAll,
                   const std::vector<int>& members,
                   const std::vector<vividmatch::VideoBatchItem>& items);

// One row of the batch result, flattened for the list. `row` is the index into
// the batch's item vector, which is how a row maps back to its clip.
struct VideoBatchRow {
    int row = -1;
    QString path;
    QString name;
    QString resolution;
    QString durationText;
    QString sizeText;
    QString modifiedText;
    int width = 0;
    int height = 0;
    double duration = 0.0;
    qint64 fileSize = 0;
    QDateTime modified;
    bool preferred = false;
};

struct VideoBatchGroupInfo {
    QString label;
    bool duplicate = false;
    bool montage = false;
    bool audioDiffers = false;
    double similarity = 0.0;
    QVector<VideoBatchRow> rows;
};

struct VideoBatchOutcome {
    QVector<VideoBatchGroupInfo> groups;
    int clipCount = 0;
    int failedCount = 0;
    QStringList failures;
    qint64 extractMs = 0;
    qint64 compareMs = 0;
    int pairsCompared = 0;
    int pairsPossible = 0;
};

Q_DECLARE_METATYPE(VideoBatchOutcome)

struct VideoBatchOptions {
    double frameThreshold = vividmatch::kDefaultFrameThreshold;
    double signatureThreshold = vividmatch::kDefaultSignatureThreshold;
    unsigned workers = vividmatch::kDefaultBatchWorkers;
    double samplesPerSecond = vividmatch::kDefaultSamplesPerSecond;
    bool audioEnabled = true;
    bool lowPriority = false;
    int method = 0; // 0 standard, 1 fast, 2 custom (persisted UI choice)
};

// Fingerprints and groups a folder of clips off the UI thread. Each clip is
// decoded once; the comparing stage is a small fraction of the time.
class VideoBatchWorker : public QObject
{
    Q_OBJECT

public:
    // `paths` and the rules are snapshots: the worker runs on its own thread and
    // must not read page state.
    VideoBatchWorker(QStringList paths, QVector<KeepRule> rules, bool keepAll);
    VideoBatchWorker(QStringList paths, QVector<KeepRule> rules, bool keepAll,
                     const VideoBatchOptions& options);

public slots:
    void run();

signals:
    void progress(int done, int total, const QString& stage);
    // Detailed log line; the level is a ComparisonLogLevel value. Emitted from
    // the worker thread and delivered through the page's event queue.
    void logMessage(int level, const QString& message);
    void finished(VideoBatchOutcome outcome);
    void failed(const QString& message);

private:
    QStringList m_paths;
    QVector<KeepRule> m_rules;
    bool m_keepAll = false;
    VideoBatchOptions m_options;
};

class VideoBatchPage : public QWidget
{
    Q_OBJECT

public:
    explicit VideoBatchPage(QWidget* parent = nullptr);

signals:
    void backRequested();
    // Emitted when a background frame grab finishes. An empty image means the
    // clip could not be read as a picture. The size and duration come from the
    // same clip opening, so the resolution and duration columns can be filled in
    // without a second pass over the file.
    void thumbnailReady(const QString& path, const QImage& image, int width, int height,
                        double duration);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    // Qt sends LanguageChange when a translator is installed or removed.
    void changeEvent(QEvent* event) override;

private slots:
    void chooseFolder();
    void chooseVideos();
    void clearList();
    void invertChecked();
    void removeChecked();
    void deleteUncheckedFiles();
    void selectAllChecked();
    void startCompare();
    void editCompareOptions();
    void onWorkerProgress(int done, int total, const QString& stage);
    void onWorkerLog(int level, const QString& message);
    void onCompareFinished(VideoBatchOutcome outcome);
    void onCompareFailed(const QString& message);
    void onThreadFinished();
    void onItemChanged(QTreeWidgetItem* item, int column);
    void onItemDoubleClicked(QTreeWidgetItem* item, int column);
    void showTreeContextMenu(const QPoint& position);
    void showGroupContextMenu(QTreeWidgetItem* group, const QPoint& position);
    void searchChanged(const QString& text);

private:
#ifdef VIVIDMATCH_TEST_HOOKS
    // Only compiled for a test harness: the file dialog is native, and SendKeys
    // cannot type CJK paths, so an automated run cannot select clips otherwise.
    friend class VideoBatchPageTestHook;
#endif

    // Columns of the list.
    enum Column {
        CheckColumn = 0,
        PreviewColumn,
        NameColumn,
        ResolutionColumn,
        DurationColumn,
        SizeColumn,
        ModifiedColumn,
        ColumnCount,
    };

    // Keeps the checkbox hugging the left of its column and scales the preview
    // frame to whatever width that column currently has, so dragging the column
    // edge really resizes the picture and the row grows to fit it.
    class VideoBatchItemDelegate;

    // A clip in the list. Rows are created as soon as a clip is added, so the
    // list is never empty while a comparison is pending.
    struct RowData {
        int id = -1;
        QString path;
        QString name;
        qint64 fileSize = 0;
        QDateTime modified;
        QString modifiedText;
        // Preview frame, grabbed in the background after the clip is added.
        QImage thumbnail;
        // Filled in by the comparison; a dash is shown until then because these
        // two need the clip to be read.
        bool measured = false;
        int width = 0;
        int height = 0;
        double duration = 0.0;
    };

    void addPaths(const QStringList& paths);
    // Re-applies every visible string; called on a language switch and whenever a
    // group is created, so headings and menus follow the language too.
    void retranslate();
    // Starts background frame grabs for clips that do not have a preview yet.
    void requestThumbnails();
    void applyThumbnail(const QString& path, const QImage& image, int width, int height,
                        double duration);
    // Drops every stored preview and grabs them again, used after the capture
    // position changes so the column shows frames from the new position.
    void regrabThumbnails();
    // Where in the clip the preview is taken from, as a percentage of its length.
    int capturePositionPercent() const;
    void updateCompareButton();
    // Rebuilds the result groups from an outcome.
    void rebuildTree(const VideoBatchOutcome& outcome);
    // Rebuilds only the clips that are not shown yet, leaving result groups in
    // place, so adding clips extends the list instead of wiping results.
    void rebuildPendingTree();
    QTreeWidgetItem* createRowItem(int recordId) const;
    QTreeWidgetItem* ensurePendingGroup();
    void refreshGroupLabels();
    int unlistedPathCount() const;
    void applyPolicyToChecks();
    QVector<QTreeWidgetItem*> allRowItems() const;
    QVector<QTreeWidgetItem*> checkedItems() const;
    QVector<QTreeWidgetItem*> uncheckedItems() const;
    QVector<QTreeWidgetItem*> selectedRowItems() const;
    QVector<QTreeWidgetItem*> contextTargetItems(QTreeWidgetItem* clicked) const;
    void removeItems(const QVector<QTreeWidgetItem*>& items);
    void setItemsChecked(const QVector<QTreeWidgetItem*>& items, bool checked);
    void deleteFiles(const QVector<QTreeWidgetItem*>& items);
    void showProperties(const QVector<QTreeWidgetItem*>& items);
    void copyPaths(const QVector<QTreeWidgetItem*>& items);
    void openContainingFolder(const QVector<QTreeWidgetItem*>& items);
    const RowData* recordForItem(const QTreeWidgetItem* item) const;
    RowData* recordForItem(QTreeWidgetItem* item);
    // Record id whose path matches, or -1. Used to keep rows stable across
    // rebuilds, since the comparison reports clips by path.
    int recordIdForPath(const QString& path) const;
    void updateStatus();
    void setBusy(bool busy);
    void editKeepPolicy();
    void updatePolicyButton();
    void loadCompareOptions();
    void saveCompareOptions();
    qint64 ruleValue(const RowData& row, KeepCriterion criterion) const;

    QTreeWidget* m_tree;
    QPushButton* m_policyButton;
    QPushButton* m_advancedButton;
    QLineEdit* m_search;
    QSpinBox* m_capturePosition;
    QProgressBar* m_progress;
    QPushButton* m_compareButton;
    QPushButton* m_clearButton;
    QPushButton* m_invertButton;
    QPushButton* m_selectAllButton;
    QPushButton* m_removeButton;
    QPushButton* m_deleteButton;
    QLabel* m_status;
    ComparisonLogWidget* m_log;

    VideoBatchItemDelegate* m_delegate;
    // Clips whose preview has been requested but not delivered yet, so a rebuild
    // never queues the same grab twice.
    QSet<QString> m_pendingThumbnails;

    // Kept so a language switch can rewrite them.
    QPushButton* m_backButton;
    QLabel* m_titleLabel;
    QPushButton* m_addFolderButton;
    QPushButton* m_addVideosButton;
    QLabel* m_policyLabel;
    QLabel* m_searchLabel;
    QLabel* m_captureLabel;
    QPushButton* m_regrabButton;

    QHash<int, RowData> m_records;
    QSet<QString> m_uncheckedMemory;
    QVector<KeepRule> m_keepRules;
    bool m_keepAll = false;
    VideoBatchOptions m_compareOptions;
    bool m_minimizeToTray = false;
    QStringList m_listedPaths;  // clips already shown in the tree
    int m_nextRecordId;
    int m_lastClipCount;
    int m_lastDuplicateGroups;
    int m_lastFailedCount;
    // Last measured run time, so the completion message can be rebuilt in the
    // other language.
    qint64 m_lastTotalMs;
    QPointer<QThread> m_thread;
    VideoBatchWorker* m_worker;
    bool m_busy;
};

#endif  // VIDEOBATCHPAGE_H
