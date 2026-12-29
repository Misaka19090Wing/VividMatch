#ifndef IMAGEIO_H
#define IMAGEIO_H

// Format support shared by the batch image page and its worker.
//
// OpenCV decodes the common raster formats well, but its build has no GIF
// decoder and not every format the image page should accept (for example ICO or
// SVG) is in OpenCV. Qt's QImageReader covers those through its image plugins,
// so the two decoders are used as complements rather than one replacing the
// other.

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <QFile>
#include <QImage>
#include <QImageReader>
#include <QString>
#include <QStringList>

#include <cstddef>
#include <string>
#include <vector>

namespace imageio {

// Converts a Qt image to the BGR Mat the fingerprint code expects.
inline cv::Mat qimageToBgr(const QImage& image)
{
    if (image.isNull()) {
        return cv::Mat();
    }
    const QImage rgb = image.convertToFormat(QImage::Format_RGB888);
    cv::Mat wrapped(rgb.height(), rgb.width(), CV_8UC3,
                    const_cast<uchar*>(rgb.constBits()),
                    static_cast<std::size_t>(rgb.bytesPerLine()));
    cv::Mat bgr;
    cv::cvtColor(wrapped, bgr, cv::COLOR_RGB2BGR);
    return bgr;
}

inline QImage bgrToQImage(const cv::Mat& bgr)
{
    if (bgr.empty()) {
        return QImage();
    }
    cv::Mat rgb;
    cv::cvtColor(bgr, rgb, cv::COLOR_BGR2RGB);
    const QImage image(rgb.data, rgb.cols, rgb.rows,
                       static_cast<int>(rgb.step), QImage::Format_RGB888);
    return image.copy();
}

// Decodes one image with OpenCV. This is the first choice for the worker so
// that existing PNG/JPEG/BMP/WebP results do not change.
inline bool decodeWithOpenCv(const QString& path, cv::Mat& output,
                             QString* error = nullptr,
                             int readFlags = cv::IMREAD_COLOR)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error != nullptr) {
            *error = QStringLiteral("cannot open file");
        }
        return false;
    }
    const QByteArray data = file.readAll();
    if (data.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("empty file");
        }
        return false;
    }
    const std::vector<uchar> buffer(data.constData(), data.constData() + data.size());
    output = cv::imdecode(buffer, readFlags);
    if (output.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("OpenCV cannot decode this image");
        }
        return false;
    }
    return true;
}

// Decodes the first frame with Qt (all installed image plugins, including GIF)
// and falls back to OpenCV for formats only OpenCV knows.
inline bool readImage(const QString& path, QImage& output, QString* error = nullptr)
{
    QImageReader reader(path);
    reader.setDecideFormatFromContent(true);
    QImage image = reader.read();
    if (!image.isNull()) {
        output = image;
        return true;
    }

    cv::Mat mat;
    if (!decodeWithOpenCv(path, mat, error)) {
        return false;
    }
    output = bgrToQImage(mat);
    return !output.isNull();
}

// Worker path: prefer OpenCV to keep the existing fingerprint pipeline stable,
// fall back to Qt for formats OpenCV lacks.
inline bool decodeToBgr(const QString& path, cv::Mat& output,
                        QString* error = nullptr,
                        int readFlags = cv::IMREAD_COLOR)
{
    if (decodeWithOpenCv(path, output, nullptr, readFlags)) {
        return true;
    }
    QImage image;
    if (!readImage(path, image, error)) {
        return false;
    }
    output = qimageToBgr(image);
    if (output.empty()) {
        if (error != nullptr) {
            *error = QStringLiteral("Qt produced an empty image");
        }
        return false;
    }
    return true;
}

// True when the file is a GIF, by content as well as by extension. This is what
// keeps GIFs out of pairs with non-GIF images even when a GIF was renamed.
inline bool isGifFile(const QString& path)
{
    QImageReader reader(path);
    reader.setDecideFormatFromContent(true);
    if (!reader.canRead()) {
        return false;
    }
    return reader.format().toLower() == "gif";
}

// Suffixes offered by the folder scan and the file dialog. Qt contributes the
// formats its plugins can read; the list below adds formats OpenCV decodes but
// Qt may have no plugin for.
inline QStringList supportedSuffixes()
{
    QStringList suffixes;
    const auto add = [&suffixes](const QString& suffix) {
        if (!suffixes.contains(suffix)) {
            suffixes.append(suffix);
        }
    };

    for (const QByteArray& format : QImageReader::supportedImageFormats()) {
        add(QString::fromLatin1(format).toLower());
    }

    static const char* const opencvOnly[] = {
        "jpg",  "jpeg", "jpe", "jfif", "png", "apng", "bmp", "dib", "gif",
        "webp", "tif",  "tiff", "ico",  "cur",  "ppm", "pgm", "pbm",
        "pnm",  "pxm",  "jp2",  "j2k", "jpx",  "exr",  "hdr", "pic", "pfm",
        "ras",  "dds",
    };
    for (const char* suffix : opencvOnly) {
        add(QString::fromLatin1(suffix));
    }

    suffixes.sort();
    return suffixes;
}

} // namespace imageio

#endif // IMAGEIO_H
