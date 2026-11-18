#include "io/ZipArchive.h"

#include <QFile>
#include <QtCore/private/qzipreader_p.h>
#include <QtCore/private/qzipwriter_p.h>

namespace visio::io {

ZipReader::ZipReader(const QString& path)
    : m_zip(std::make_unique<QZipReader>(path))
{
    if (m_zip->isReadable() && m_zip->status() == QZipReader::NoError)
        for (const QZipReader::FileInfo& fi : m_zip->fileInfoList())
            if (fi.isFile)
                m_entries.append(fi.filePath);
}

ZipReader::~ZipReader() = default;

bool ZipReader::isOpen() const { return m_zip->isReadable() && m_zip->status() == QZipReader::NoError; }

QStringList ZipReader::entries() const { return m_entries; }

bool ZipReader::contains(const QString& name) const { return m_entries.contains(name); }

QByteArray ZipReader::read(const QString& name) const
{
    return contains(name) ? m_zip->fileData(name) : QByteArray();
}

bool writeZip(const QString& path, const ZipEntries& files, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = file.errorString();
        return false;
    }
    {
        QZipWriter zip(&file);
        zip.setCompressionPolicy(QZipWriter::AutoCompress);
        for (const auto& f : files)
            zip.addFile(f.first, f.second);
        zip.close();
        if (zip.status() != QZipWriter::NoError) {
            if (error)
                *error = QStringLiteral("could not write the archive");
            return false;
        }
    }
    file.close();
    return true;
}

} // namespace visio::io
