#pragma once
// Minimal ZIP access for Open Packaging Convention files (.vsdx & co.).
// Wraps Qt's private QZipReader/QZipWriter (Qt6::CorePrivate) so the rest of
// the code never includes private Qt headers.

#include <QByteArray>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>

#include <memory>

class QZipReader;

namespace visio::io {

class ZipReader {
public:
    explicit ZipReader(const QString& path);
    ~ZipReader();

    bool isOpen() const;
    QStringList entries() const;
    bool contains(const QString& name) const;
    QByteArray read(const QString& name) const; // empty if missing

private:
    std::unique_ptr<QZipReader> m_zip;
    QStringList m_entries;
};

using ZipEntries = QList<QPair<QString, QByteArray>>;
bool writeZip(const QString& path, const ZipEntries& files, QString* error);

} // namespace visio::io
