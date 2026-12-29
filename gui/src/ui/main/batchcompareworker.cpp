#include "batchcompareworker.h"

#include <opencv2/imgcodecs.hpp>

#include "comparisonlog.h"
#include "fast_fingerprint.hpp"
#include "formatutils.h"
#include "imageio.h"
#include "visual_fingerprint.hpp"

#include <QFileInfo>
#include <QElapsedTimer>
#include <QImageReader>
#include <QStringList>
#include <QThread>

#include <algorithm>
#include <numeric>
#include <vector>

namespace {

// An upper bound on per-pair log lines. A thousand images have half a million
// pairs; logging every one would make the panel unusable and the text huge.
// The comparison itself still runs over every pair, and a warning marks where
// the per-pair view stops.
// shortcut: per-pair lines stop at 5000, raise it if a batch needs every pair visible.
constexpr int kMaxPairLogLines = 5000;

// Sampled frames of one GIF. A per-frame match is used rather than a single
// first-frame fingerprint or one majority fingerprint: a blank first frame or
// one changed frame must not decide the match, and two different animations
// with similar backgrounds must not collapse into one average fingerprint.
bool gifFingerprints(const QString& path, std::vector<vividmatch::Fingerprint>& output,
                     int& width, int& height, QString& error)
{
    QImageReader reader(path);
    reader.setDecideFormatFromContent(true);
    if (!reader.canRead()) {
        error = QStringLiteral("Qt cannot open this GIF");
        return false;
    }

    const int frameCount = reader.imageCount();
    constexpr int kMaxSamples = 12;
    const int step = frameCount > kMaxSamples ? frameCount / kMaxSamples : 1;
    int index = 0;
    bool first = true;
    for (;;) {
        QImage frame;
        if (!reader.read(&frame) || frame.isNull()) {
            break;
        }
        if (index % step == 0) {
            const cv::Mat mat = imageio::qimageToBgr(frame);
            if (!mat.empty()) {
                const vividmatch::Fingerprint fingerprint =
                    vividmatch::makeFingerprint(mat);
                if (first) {
                    width = fingerprint.width;
                    height = fingerprint.height;
                    first = false;
                }
                output.push_back(fingerprint);
                if (static_cast<int>(output.size()) >= kMaxSamples) {
                    break;
                }
            }
        }
        ++index;
        if (frameCount > 0 && index >= frameCount) {
            break;
        }
    }

    if (output.empty()) {
        error = QStringLiteral("no GIF frame could be decoded");
        return false;
    }
    return true;
}

// What one file contributes to the pairwise comparison. Non-GIF files use the
// single fingerprint; GIFs keep their sampled frames.
struct ImageEntry {
    bool gif = false;
    vividmatch::Fingerprint single;
    vividmatch::FastSignature fast{};
    std::vector<vividmatch::Fingerprint> gifFrames;
    int width = 0;
    int height = 0;
};

double imageSimilarity(const ImageEntry& left, const ImageEntry& right,
                       int discardBlocks)
{
    if (!left.gif || !right.gif) {
        return vividmatch::compareFingerprints(left.single, right.single, discardBlocks);
    }
    if (left.gifFrames.size() == 1 && right.gifFrames.size() == 1) {
        return vividmatch::compareFingerprints(left.gifFrames.front(),
                                               right.gifFrames.front(), discardBlocks);
    }

    const auto bestAverage = [discardBlocks](
                                 const std::vector<vividmatch::Fingerprint>& from,
                                 const std::vector<vividmatch::Fingerprint>& to) {
        if (from.empty()) {
            return 0.0;
        }
        double total = 0.0;
        for (const vividmatch::Fingerprint& frame : from) {
            double best = 0.0;
            for (const vividmatch::Fingerprint& other : to) {
                best = std::max(best, vividmatch::compareFingerprints(
                                           frame, other, discardBlocks));
            }
            total += best;
        }
        return total / static_cast<double>(from.size());
    };

    // Both directions must match: a still frame that happens to be one frame of
    // an animation should not make the whole animation a duplicate.
    const double forward = bestAverage(left.gifFrames, right.gifFrames);
    const double backward = bestAverage(right.gifFrames, left.gifFrames);
    return std::min(forward, backward);
}

int findRoot(std::vector<int>& parent, int index)
{
    while (parent[index] != index) {
        parent[index] = parent[parent[index]];
        index = parent[index];
    }
    return index;
}

void unionRoots(std::vector<int>& parent, std::vector<double>& componentMax,
                int left, int right, double score)
{
    const int leftRoot = findRoot(parent, left);
    const int rightRoot = findRoot(parent, right);
    if (leftRoot != rightRoot) {
        parent[rightRoot] = leftRoot;
        componentMax[static_cast<std::size_t>(leftRoot)] =
            std::max(std::max(componentMax[static_cast<std::size_t>(leftRoot)],
                              componentMax[static_cast<std::size_t>(rightRoot)]),
                     score);
    } else {
        componentMax[static_cast<std::size_t>(leftRoot)] =
            std::max(componentMax[static_cast<std::size_t>(leftRoot)], score);
    }
}

} // namespace

BatchCompareWorker::BatchCompareWorker(const QVector<QString>& paths, double threshold,
                                       QObject* parent)
    : BatchCompareWorker(paths, BatchCompareOptions{threshold}, parent)
{
}

BatchCompareWorker::BatchCompareWorker(const QVector<QString>& paths,
                                       const BatchCompareOptions& options,
                                       QObject* parent)
    : QObject(parent)
    , m_paths(paths)
    , m_options(options)
{
}

void BatchCompareWorker::run()
{
    auto log = [this](ComparisonLogLevel level, const QString& message) {
        emit logMessage(static_cast<int>(level), message);
    };

    // Measured inside the worker so the reported time covers the actual work:
    // decoding, fingerprinting and the pairwise comparison.
    QElapsedTimer timer;
    timer.start();

    const int count = m_paths.size();
    const long long pairCount = count > 1 ? (static_cast<long long>(count) * (count - 1)) / 2 : 0;
    const long long total = count + pairCount;

    if (m_options.lowPriority) {
        QThread::currentThread()->setPriority(QThread::LowestPriority);
    }

    log(ComparisonLogLevel::Info,
        tr("Starting batch image comparison: %1 images, match threshold %2")
            .arg(count)
            .arg(m_options.threshold, 0, 'f', 2));
    if (m_options.fastMode) {
        log(ComparisonLogLevel::Info,
            tr("Fast mode enabled: signature prefilter threshold %1%")
                .arg(m_options.fastPrefilter * 100.0, 0, 'f', 2));
    }
    if (m_options.lowPriority) {
        log(ComparisonLogLevel::Info, tr("Low-priority mode enabled"));
    }

    std::vector<ImageEntry> entries;
    entries.reserve(static_cast<std::size_t>(count));

    const int extractionStep = count > 0 ? std::max(1, count / 200) : 1;
    for (int i = 0; i < count; ++i) {
        if (i == 0 || i + 1 == count || i % extractionStep == 0) {
            emit progressChanged(i, static_cast<int>(total));
        }

        const QString path = m_paths.at(i);
        const bool isGif = imageio::isGifFile(path);

        QElapsedTimer imageTimer;
        imageTimer.start();
        try {
            if (isGif) {
                ImageEntry entry;
                entry.gif = true;
                int width = 0;
                int height = 0;
                QString error;
                if (!gifFingerprints(path, entry.gifFrames, width, height, error)) {
                    const QString message =
                        tr("Could not read image %1: %2 (%3)")
                            .arg(i + 1)
                            .arg(path, error);
                    log(ComparisonLogLevel::Error, message);
                    emit failed(message);
                    return;
                }
                entry.width = width;
                entry.height = height;
                const int sampledFrames = static_cast<int>(entry.gifFrames.size());
                entries.push_back(std::move(entry));
                log(ComparisonLogLevel::Detail,
                    tr("Image %1/%2: %3 (GIF, %4x%5, %6 sampled frames), fingerprinted "
                       "in %7")
                        .arg(i + 1)
                        .arg(count)
                        .arg(QFileInfo(path).fileName())
                        .arg(width)
                        .arg(height)
                        .arg(sampledFrames)
                        .arg(formatutils::durationValue(imageTimer.elapsed())));
            } else {
                cv::Mat image;
                QString error;
                // Fast mode also decodes at half resolution; the fingerprint is
                // normalised to 64x64 anyway, so this trades detail for time.
                const int readFlags = m_options.fastMode
                                          ? cv::IMREAD_REDUCED_COLOR_2
                                          : cv::IMREAD_COLOR;
                if (!imageio::decodeToBgr(path, image, &error, readFlags)) {
                    const QString message =
                        tr("Could not read image %1: %2 (%3)")
                            .arg(i + 1)
                            .arg(path, error);
                    log(ComparisonLogLevel::Error, message);
                    emit failed(message);
                    return;
                }
                const qint64 decodeMs = imageTimer.restart();
                ImageEntry entry;
                entry.single = vividmatch::makeFingerprint(image);
                entry.fast = vividmatch::makeFastSignature(entry.single);
                entry.width = entry.single.width;
                entry.height = entry.single.height;
                const qint64 hashMs = imageTimer.elapsed();
                const int width = entry.width;
                const int height = entry.height;
                entries.push_back(std::move(entry));
                log(ComparisonLogLevel::Detail,
                    tr("Image %1/%2: %3 (%4x%5), decoded in %6, hashed in %7")
                        .arg(i + 1)
                        .arg(count)
                        .arg(QFileInfo(path).fileName())
                        .arg(width)
                        .arg(height)
                        .arg(formatutils::durationValue(decodeMs))
                        .arg(formatutils::durationValue(hashMs)));
            }
        } catch (const std::exception& error) {
            const QString message = tr("Could not fingerprint image %1: %2 (%3)")
                                        .arg(i + 1)
                                        .arg(path)
                                        .arg(QString::fromUtf8(error.what()));
            log(ComparisonLogLevel::Error, message);
            emit failed(message);
            return;
        }
        if (m_options.lowPriority) {
            QThread::msleep(1);
        }
    }

    log(ComparisonLogLevel::Info,
        tr("Fingerprint extraction finished: %1 images in %2")
            .arg(count)
            .arg(formatutils::durationValue(timer.elapsed())));

    std::vector<int> parent(count);
    std::iota(parent.begin(), parent.end(), 0);
    std::vector<double> componentMax(static_cast<std::size_t>(count), 0.0);

    int loggedPairs = 0;
    long long fastSkipped = 0;
    int done = count;
    const long long pairStep = pairCount > 0 ? std::max<long long>(1, pairCount / 500) : 1;
    const auto reportPairProgress = [&]() {
        if (done == total || (static_cast<long long>(done - count) % pairStep) == 0) {
            emit progressChanged(done, static_cast<int>(total));
        }
    };
    for (int i = 0; i < count; ++i) {
        for (int j = i + 1; j < count; ++j) {
            const long long pairIndex = static_cast<long long>(done - count);
            if (m_options.lowPriority && pairIndex > 0 && pairIndex % 20000 == 0) {
                QThread::msleep(1);
            }
            // GIFs only compare with GIFs. A GIF and a raster file with the
            // same content never share a group.
            if (entries[static_cast<std::size_t>(i)].gif
                != entries[static_cast<std::size_t>(j)].gif) {
                if (loggedPairs < kMaxPairLogLines) {
                    log(ComparisonLogLevel::Detail,
                        tr("Pair %1-%2 (%3 vs %4): skipped (GIF is compared only with GIF)")
                            .arg(i + 1)
                            .arg(j + 1)
                            .arg(QFileInfo(m_paths.at(i)).fileName())
                            .arg(QFileInfo(m_paths.at(j)).fileName()));
                    ++loggedPairs;
                    if (loggedPairs == kMaxPairLogLines) {
                        log(ComparisonLogLevel::Warning,
                            tr("Per-pair detail stopped after %1 pairs; the remaining "
                               "pairs are still compared.")
                                .arg(kMaxPairLogLines));
                    }
                }
                ++done;
                reportPairProgress();
                continue;
            }

            if (m_options.fastMode && !entries[static_cast<std::size_t>(i)].gif
                && !entries[static_cast<std::size_t>(j)].gif
                && vividmatch::fastSignatureSimilarity(
                       entries[static_cast<std::size_t>(i)].fast,
                       entries[static_cast<std::size_t>(j)].fast)
                       < m_options.fastPrefilter) {
                ++fastSkipped;
                ++done;
                reportPairProgress();
                continue;
            }

            const double score = imageSimilarity(
                entries[static_cast<std::size_t>(i)],
                entries[static_cast<std::size_t>(j)], m_options.discardBlocks);
            if (score >= m_options.threshold) {
                unionRoots(parent, componentMax, i, j, score);
            }

            if (loggedPairs < kMaxPairLogLines) {
                log(ComparisonLogLevel::Detail,
                    tr("Pair %1-%2 (%3 vs %4): similarity %5% (threshold %6%) -> %7")
                        .arg(i + 1)
                        .arg(j + 1)
                        .arg(QFileInfo(m_paths.at(i)).fileName())
                        .arg(QFileInfo(m_paths.at(j)).fileName())
                        .arg(score * 100.0, 0, 'f', 2)
                        .arg(m_options.threshold * 100.0, 0, 'f', 2)
                        .arg(score >= m_options.threshold ? tr("same") : tr("different")));
                ++loggedPairs;
                if (loggedPairs == kMaxPairLogLines) {
                    log(ComparisonLogLevel::Warning,
                        tr("Per-pair detail stopped after %1 pairs; the remaining pairs "
                           "are still compared.")
                            .arg(kMaxPairLogLines));
                }
            }

            ++done;
            reportPairProgress();
        }
    }
    if (fastSkipped > 0) {
        log(ComparisonLogLevel::Info,
            tr("Fast prefilter skipped %1 of %2 pairs before full comparison")
                .arg(fastSkipped)
                .arg(pairCount));
    }

    std::vector<std::vector<int>> grouped(count);
    for (int i = 0; i < count; ++i) {
        grouped[findRoot(parent, i)].push_back(i);
    }

    QVector<BatchCluster> clusters;
    for (const std::vector<int>& rows : grouped) {
        if (rows.empty()) {
            continue;
        }
        BatchCluster cluster;
        for (const int row : rows) {
            cluster.rows.append(row);
        }
        cluster.similarity = rows.size() > 1
                                 ? componentMax[static_cast<std::size_t>(
                                       findRoot(parent, rows.front()))]
                                 : 0.0;
        cluster.duplicate = rows.size() > 1;
        clusters.append(cluster);
    }

    std::sort(clusters.begin(), clusters.end(),
              [](const BatchCluster& left, const BatchCluster& right) {
                  if (left.duplicate != right.duplicate) {
                      return left.duplicate && !right.duplicate;
                  }
                  if (left.duplicate) {
                      return left.similarity > right.similarity;
                  }
                  return left.rows.first() < right.rows.first();
              });

    int duplicateGroups = 0;
    for (int index = 0; index < static_cast<int>(clusters.size()); ++index) {
        const BatchCluster& cluster = clusters.at(index);
        QStringList names;
        for (const int row : cluster.rows) {
            if (row >= 0 && row < m_paths.size()) {
                names << QFileInfo(m_paths.at(row)).fileName();
            }
        }
        if (cluster.duplicate) {
            ++duplicateGroups;
            log(ComparisonLogLevel::Success,
                tr("Duplicate group %1: %2 images, best similarity %3% - %4")
                    .arg(index + 1)
                    .arg(cluster.rows.size())
                    .arg(cluster.similarity * 100.0, 0, 'f', 2)
                    .arg(names.join(QStringLiteral(", "))));
        } else {
            log(ComparisonLogLevel::Detail,
                tr("Image %1 stands alone: %2").arg(index + 1).arg(names.join(QStringLiteral(", "))));
        }
    }

    log(ComparisonLogLevel::Info,
        tr("Batch image comparison finished: %1 images, %2 groups, %3 duplicate "
           "groups in %4")
            .arg(count)
            .arg(static_cast<int>(clusters.size()))
            .arg(duplicateGroups)
            .arg(formatutils::durationValue(timer.elapsed())));

    emit progressChanged(static_cast<int>(total), static_cast<int>(total));
    emit finished(clusters, timer.elapsed());
}
