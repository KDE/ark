/*
    SPDX-FileCopyrightText: 2026 Guo Yunhe <i@guoyunhe.me>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "squashfsplugin.h"
#include "ark_debug.h"
#include "queries.h"

#include <KLocalizedString>
#include <KPluginFactory>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QThread>
#include <QVector>
#include <QtEndian>

#include <sqfs/compressor.h>
#include <sqfs/data_reader.h>
#include <sqfs/dir.h>
#include <sqfs/dir_reader.h>
#include <sqfs/error.h>
#include <sqfs/id_table.h>
#include <sqfs/inode.h>
#include <sqfs/io.h>
#include <sqfs/super.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <utility>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace Kerfuffle;

K_PLUGIN_CLASS_WITH_JSON(SquashfsPlugin, "kerfuffle_squashfs.json")

namespace
{
constexpr qint64 s_elfMagicSize = 4;
constexpr int s_squashfsSuperSize = 32;

QString errorString(int error)
{
    return QStringLiteral("libsquashfs error %1").arg(error);
}

struct OffsetFile {
    sqfs_file_t base;
    sqfs_file_t *inner = nullptr;
    sqfs_u64 offset = 0;
};

void offsetFileDestroy(sqfs_object_t *base)
{
    auto *file = reinterpret_cast<OffsetFile *>(base);
    sqfs_destroy(file->inner);
    delete file;
}

sqfs_u64 offsetFileGetSize(const sqfs_file_t *base)
{
    const auto *file = reinterpret_cast<const OffsetFile *>(base);
    const sqfs_u64 total = file->inner->get_size(file->inner);
    return total > file->offset ? total - file->offset : 0;
}

int offsetFileReadAt(sqfs_file_t *base, sqfs_u64 offset, void *buffer, size_t size)
{
    auto *file = reinterpret_cast<OffsetFile *>(base);
    const sqfs_u64 totalSize = offsetFileGetSize(base);

    if (size == 0) {
        return 0;
    }
    if (offset >= totalSize || size > totalSize - offset) {
        return SQFS_ERROR_OUT_OF_BOUNDS;
    }

    return file->inner->read_at(file->inner, file->offset + offset, buffer, size);
}

int offsetFileWriteAt(sqfs_file_t *base, sqfs_u64 offset, const void *buffer, size_t size)
{
    Q_UNUSED(base)
    Q_UNUSED(offset)
    Q_UNUSED(buffer)
    Q_UNUSED(size)
    return SQFS_ERROR_UNSUPPORTED;
}

int offsetFileTruncate(sqfs_file_t *base, sqfs_u64 size)
{
    Q_UNUSED(base)
    Q_UNUSED(size)
    return SQFS_ERROR_UNSUPPORTED;
}

sqfs_file_t *createOffsetFile(sqfs_file_t *inner, sqfs_u64 offset)
{
    auto *file = new OffsetFile;
    file->inner = inner;
    file->offset = offset;

    file->base.base.destroy = offsetFileDestroy;
    file->base.base.copy = nullptr;
    file->base.read_at = offsetFileReadAt;
    file->base.write_at = offsetFileWriteAt;
    file->base.get_size = offsetFileGetSize;
    file->base.truncate = offsetFileTruncate;

    return &file->base;
}

bool isSquashfsAt(QFile &file, qint64 offset)
{
    if (offset < 0 || offset + s_squashfsSuperSize > file.size()) {
        return false;
    }
    if (!file.seek(offset)) {
        return false;
    }

    const QByteArray data = file.read(s_squashfsSuperSize);
    if (data.size() < s_squashfsSuperSize) {
        return false;
    }
    if (!data.startsWith("hsqs")) {
        return false;
    }

    const quint32 blockSize = qFromLittleEndian<quint32>(data.constData() + 12);
    const quint16 compression = qFromLittleEndian<quint16>(data.constData() + 20);
    const quint16 versionMajor = qFromLittleEndian<quint16>(data.constData() + 28);
    const quint16 versionMinor = qFromLittleEndian<quint16>(data.constData() + 30);

    const bool validBlockSize = blockSize >= 4096 && blockSize <= 1024 * 1024 && (blockSize & (blockSize - 1)) == 0;
    return validBlockSize && compression >= SQFS_COMP_MIN && compression <= SQFS_COMP_MAX && versionMajor == SQFS_VERSION_MAJOR
        && versionMinor == SQFS_VERSION_MINOR;
}

quint16 readU16(const QByteArray &data, int offset, bool bigEndian)
{
    const auto *ptr = data.constData() + offset;
    return bigEndian ? qFromBigEndian<quint16>(ptr) : qFromLittleEndian<quint16>(ptr);
}

quint32 readU32(const QByteArray &data, int offset, bool bigEndian)
{
    const auto *ptr = data.constData() + offset;
    return bigEndian ? qFromBigEndian<quint32>(ptr) : qFromLittleEndian<quint32>(ptr);
}

quint64 readU64(const QByteArray &data, int offset, bool bigEndian)
{
    const auto *ptr = data.constData() + offset;
    return bigEndian ? qFromBigEndian<quint64>(ptr) : qFromLittleEndian<quint64>(ptr);
}

qint64 scanForSquashfsOffset(QFile &file)
{
    constexpr qint64 chunkSize = 1024 * 1024;
    QByteArray carry;
    qint64 position = 0;

    while (position < file.size()) {
        if (!file.seek(position)) {
            break;
        }
        const QByteArray chunk = file.read(chunkSize);
        if (chunk.isEmpty()) {
            break;
        }

        const QByteArray data = carry + chunk;
        const qint64 dataPosition = position - carry.size();
        qsizetype index = data.indexOf("hsqs");
        while (index != -1) {
            const qint64 candidate = dataPosition + index;
            if (candidate > 0 && isSquashfsAt(file, candidate)) {
                return candidate;
            }
            index = data.indexOf("hsqs", index + 1);
        }

        carry = data.right(3);
        position += chunk.size();
    }

    return -1;
}

qint64 computeElfSize(const QByteArray &header, QFile &file)
{
    const bool is64 = header.at(4) == 2;
    const bool bigEndian = header.at(5) == 2;
    const int headerSize = is64 ? 64 : 52;

    if (header.size() < headerSize) {
        return -1;
    }

    quint64 programHeaderOffset = 0;
    quint64 sectionHeaderOffset = 0;
    quint16 programHeaderEntrySize = 0;
    quint16 programHeaderCount = 0;
    quint16 sectionHeaderEntrySize = 0;
    quint16 sectionHeaderCount = 0;

    if (is64) {
        programHeaderOffset = readU64(header, 32, bigEndian);
        sectionHeaderOffset = readU64(header, 40, bigEndian);
        programHeaderEntrySize = readU16(header, 54, bigEndian);
        programHeaderCount = readU16(header, 56, bigEndian);
        sectionHeaderEntrySize = readU16(header, 58, bigEndian);
        sectionHeaderCount = readU16(header, 60, bigEndian);
    } else {
        programHeaderOffset = readU32(header, 28, bigEndian);
        sectionHeaderOffset = readU32(header, 32, bigEndian);
        programHeaderEntrySize = readU16(header, 42, bigEndian);
        programHeaderCount = readU16(header, 44, bigEndian);
        sectionHeaderEntrySize = readU16(header, 46, bigEndian);
        sectionHeaderCount = readU16(header, 48, bigEndian);
    }

    const quint64 fileSize = static_cast<quint64>(file.size());
    quint64 end = 0;

    if (programHeaderOffset != 0 && programHeaderEntrySize != 0 && programHeaderCount != 0) {
        const quint64 programEnd = programHeaderOffset + quint64(programHeaderEntrySize) * programHeaderCount;
        if (programEnd <= fileSize) {
            end = qMax(end, programEnd);
        }
    }

    const int minSectionHeaderSize = is64 ? 64 : 40;
    if (sectionHeaderOffset != 0 && sectionHeaderEntrySize >= minSectionHeaderSize) {
        quint64 count = sectionHeaderCount;
        QByteArray sectionHeader;

        if (count == 0 && sectionHeaderOffset + sectionHeaderEntrySize <= fileSize) {
            if (file.seek(static_cast<qint64>(sectionHeaderOffset))) {
                sectionHeader = file.read(sectionHeaderEntrySize);
            }
            if (sectionHeader.size() >= minSectionHeaderSize) {
                const quint64 extendedCount = is64 ? readU64(sectionHeader, 32, bigEndian) : readU32(sectionHeader, 20, bigEndian);
                if (extendedCount > 0 && extendedCount <= 0x100000) {
                    count = extendedCount;
                }
            }
        }

        const quint64 sectionTableEnd = sectionHeaderOffset + quint64(sectionHeaderEntrySize) * count;
        if (sectionTableEnd <= fileSize) {
            end = qMax(end, sectionTableEnd);
        }

        for (quint64 i = 0; i < count; ++i) {
            const quint64 entryOffset = sectionHeaderOffset + i * sectionHeaderEntrySize;
            if (entryOffset + minSectionHeaderSize > fileSize) {
                break;
            }
            if (!file.seek(static_cast<qint64>(entryOffset))) {
                break;
            }
            sectionHeader = file.read(sectionHeaderEntrySize);
            if (sectionHeader.size() < minSectionHeaderSize) {
                break;
            }

            const quint32 sectionType = readU32(sectionHeader, 4, bigEndian);
            // SHT_NOBITS occupies no space in the file.
            if (sectionType == 8) {
                continue;
            }

            const quint64 sectionOffset = is64 ? readU64(sectionHeader, 24, bigEndian) : readU32(sectionHeader, 16, bigEndian);
            const quint64 sectionSize = is64 ? readU64(sectionHeader, 32, bigEndian) : readU32(sectionHeader, 20, bigEndian);
            if (sectionOffset > fileSize || sectionSize > fileSize - sectionOffset) {
                continue;
            }
            end = qMax(end, sectionOffset + sectionSize);
        }
    }

    if (end > 0 && end < fileSize) {
        return static_cast<qint64>(end);
    }
    return -1;
}

qint64 findPayloadOffset(const QString &fileName, QString *error)
{
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = file.errorString();
        return -1;
    }

    const QByteArray header = file.read(64);
    if (header.size() >= s_elfMagicSize
        && header.startsWith("\x7f"
                             "ELF")) {
        const qint64 elfSize = computeElfSize(header, file);
        if (elfSize > 0 && isSquashfsAt(file, elfSize)) {
            return elfSize;
        }

        const qint64 scannedOffset = scanForSquashfsOffset(file);
        if (scannedOffset > 0) {
            return scannedOffset;
        }

        *error = QStringLiteral("No SquashFS payload found in ELF file");
        return -1;
    }

    if (isSquashfsAt(file, 0)) {
        return 0;
    }

    const qint64 scannedOffset = scanForSquashfsOffset(file);
    if (scannedOffset > 0) {
        return scannedOffset;
    }

    *error = QStringLiteral("No SquashFS payload found");
    return -1;
}

class SquashfsReader
{
public:
    ~SquashfsReader()
    {
        close();
    }

    bool open(const QString &fileName, QString *error)
    {
        close();

        qint64 offset = -1;
        QString offsetError;
        offset = findPayloadOffset(fileName, &offsetError);
        if (offset < 0) {
            *error = offsetError;
            return false;
        }

        sqfs_file_t *nativeFile = sqfs_open_file(QFile::encodeName(fileName).constData(), SQFS_FILE_OPEN_READ_ONLY);
        if (!nativeFile) {
            *error = QString::fromLocal8Bit(strerror(errno));
            return false;
        }

        m_file = createOffsetFile(nativeFile, static_cast<sqfs_u64>(offset));

        int ret = sqfs_super_read(&m_super, m_file);
        if (ret != 0) {
            *error = errorString(ret);
            close();
            return false;
        }

        sqfs_compressor_config_t config;
        ret = sqfs_compressor_config_init(&config, static_cast<SQFS_COMPRESSOR>(m_super.compression_id), m_super.block_size, SQFS_COMP_FLAG_UNCOMPRESS);
        if (ret != 0) {
            *error = errorString(ret);
            close();
            return false;
        }

        ret = sqfs_compressor_create(&config, &m_compressor);
        if (ret != 0) {
            *error = errorString(ret);
            close();
            return false;
        }

        m_idTable = sqfs_id_table_create(0);
        if (!m_idTable) {
            *error = errorString(SQFS_ERROR_ALLOC);
            close();
            return false;
        }

        ret = sqfs_id_table_read(m_idTable, m_file, &m_super, m_compressor);
        if (ret != 0) {
            *error = errorString(ret);
            close();
            return false;
        }

        m_dirReader = sqfs_dir_reader_create(&m_super, m_compressor, m_file, 0);
        if (!m_dirReader) {
            *error = errorString(SQFS_ERROR_ALLOC);
            close();
            return false;
        }

        m_dataReader = sqfs_data_reader_create(m_file, m_super.block_size, m_compressor, 0);
        if (!m_dataReader) {
            *error = errorString(SQFS_ERROR_ALLOC);
            close();
            return false;
        }

        ret = sqfs_data_reader_load_fragment_table(m_dataReader, &m_super);
        if (ret != 0) {
            *error = errorString(ret);
            close();
            return false;
        }

        ret = sqfs_dir_reader_get_full_hierarchy(m_dirReader, m_idTable, nullptr, 0, &m_tree);
        if (ret != 0) {
            *error = errorString(ret);
            close();
            return false;
        }

        return true;
    }

    void close()
    {
        sqfs_dir_tree_destroy(m_tree);
        m_tree = nullptr;
        sqfs_destroy(m_dataReader);
        m_dataReader = nullptr;
        sqfs_destroy(m_dirReader);
        m_dirReader = nullptr;
        sqfs_destroy(m_idTable);
        m_idTable = nullptr;
        sqfs_destroy(m_compressor);
        m_compressor = nullptr;
        sqfs_destroy(m_file);
        m_file = nullptr;
    }

    sqfs_dir_reader_t *dirReader() const
    {
        return m_dirReader;
    }

    sqfs_data_reader_t *dataReader() const
    {
        return m_dataReader;
    }

    const sqfs_tree_node_t *tree() const
    {
        return m_tree;
    }

    QString compressionName() const
    {
        const char *name = sqfs_compressor_name_from_id(static_cast<SQFS_COMPRESSOR>(m_super.compression_id));
        if (!name) {
            return QString();
        }
        const QString method = QString::fromLatin1(name);
        if (method == QLatin1String("gzip")) {
            return QStringLiteral("GZip");
        }
        if (method == QLatin1String("xz")) {
            return QStringLiteral("XZ");
        }
        if (method == QLatin1String("lz4")) {
            return QStringLiteral("LZ4");
        }
        if (method == QLatin1String("lzma")) {
            return QStringLiteral("LZMA");
        }
        if (method == QLatin1String("zstd")) {
            return QStringLiteral("Zstandard");
        }
        return method;
    }

private:
    sqfs_file_t *m_file = nullptr;
    sqfs_super_t m_super{};
    sqfs_compressor_t *m_compressor = nullptr;
    sqfs_id_table_t *m_idTable = nullptr;
    sqfs_dir_reader_t *m_dirReader = nullptr;
    sqfs_data_reader_t *m_dataReader = nullptr;
    sqfs_tree_node_t *m_tree = nullptr;
};

using NodeVisitor = std::function<bool(const QString &, const sqfs_tree_node_t *)>;

bool visitNodes(const sqfs_tree_node_t *dirNode, const QString &dirPath, const NodeVisitor &visitor)
{
    for (const sqfs_tree_node_t *child = dirNode->children; child != nullptr; child = child->next) {
        if (QThread::currentThread()->isInterruptionRequested()) {
            return false;
        }

        const QString name = QString::fromUtf8(reinterpret_cast<const char *>(child->name));
        if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String("..") || name.contains(QLatin1Char('/'))) {
            continue;
        }

        const QString childPath = dirPath.isEmpty() ? name : dirPath + QLatin1Char('/') + name;
        if (!visitor(childPath, const_cast<sqfs_tree_node_t *>(child))) {
            return false;
        }

        if (S_ISDIR(child->inode->base.mode) && !visitNodes(child, childPath, visitor)) {
            return false;
        }
    }

    return true;
}

bool visitTree(SquashfsReader &reader, const NodeVisitor &visitor, QString *error)
{
    const sqfs_tree_node_t *root = reader.tree();
    if (!root) {
        *error = QStringLiteral("SquashFS root inode is missing");
        return false;
    }
    return visitNodes(root, QString(), visitor);
}

QString normalizePath(QString path)
{
    path = QDir::fromNativeSeparators(path);
    while (path.startsWith(QLatin1String("./"))) {
        path.remove(0, 2);
    }
    while (path.startsWith(QLatin1Char('/'))) {
        path.remove(0, 1);
    }
    while (path.endsWith(QLatin1Char('/'))) {
        path.chop(1);
    }
    return path;
}

bool isSafeRelativePath(const QString &path)
{
    if (path.isEmpty() || path.startsWith(QLatin1Char('/'))) {
        return false;
    }

    const QStringList components = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (components.isEmpty()) {
        return false;
    }
    for (const QString &component : components) {
        if (component == QLatin1String(".") || component == QLatin1String("..")) {
            return false;
        }
    }
    return true;
}

QString stripRootNode(const QString &path, QString rootNode)
{
    rootNode = normalizePath(rootNode);
    if (rootNode.isEmpty()) {
        return path;
    }
    if (path == rootNode) {
        return QString();
    }
    if (path.startsWith(rootNode + QLatin1Char('/'))) {
        return path.mid(rootNode.size() + 1);
    }
    return path;
}

QString symlinkTarget(const sqfs_inode_generic_t *inode)
{
    const size_t targetSize =
        inode->base.type == SQFS_INODE_EXT_SLINK ? static_cast<size_t>(inode->data.slink_ext.target_size) : static_cast<size_t>(inode->data.slink.target_size);
    return QString::fromUtf8(reinterpret_cast<const char *>(inode->extra), static_cast<int>(targetSize));
}

qulonglong inodeSize(const sqfs_inode_generic_t *inode)
{
    if (S_ISREG(inode->base.mode)) {
        sqfs_u64 size = 0;
        if (sqfs_inode_get_file_size(inode, &size) == 0) {
            return static_cast<qulonglong>(size);
        }
        return 0;
    }
    if (S_ISLNK(inode->base.mode)) {
        const size_t targetSize = inode->base.type == SQFS_INODE_EXT_SLINK ? static_cast<size_t>(inode->data.slink_ext.target_size)
                                                                           : static_cast<size_t>(inode->data.slink.target_size);
        return static_cast<qulonglong>(targetSize);
    }
    return 0;
}

bool pathExists(const QString &path)
{
    const QFileInfo info(path);
    return info.exists() || info.isSymLink();
}

bool isExistingDirectory(const QString &path)
{
    const QFileInfo info(path);
    return info.isDir() && !info.isSymLink();
}

bool ensureParentDirectories(const QString &destinationDirectory, const QString &relativePath, QString *error)
{
    const qsizetype lastSlash = relativePath.lastIndexOf(QLatin1Char('/'));
    if (lastSlash < 0) {
        return true;
    }

    QString current = QDir(destinationDirectory).absolutePath();
    const QStringList components = relativePath.left(lastSlash).split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString &component : components) {
        current = QDir(current).filePath(component);
        const QFileInfo info(current);
        if (info.isSymLink()) {
            *error = QStringLiteral("Refusing to extract through symlink: %1").arg(current);
            return false;
        }
        if (info.exists()) {
            if (!info.isDir()) {
                *error = QStringLiteral("Parent path is not a directory: %1").arg(current);
                return false;
            }
        } else if (!QDir().mkdir(current)) {
            *error = QStringLiteral("Could not create directory: %1").arg(current);
            return false;
        }
    }

    return true;
}

void applyMetadata(const QString &path, mode_t mode, sqfs_u32 modificationTime)
{
#ifdef Q_OS_UNIX
    const QByteArray encodedPath = QFile::encodeName(path);
    if (!S_ISLNK(mode)) {
        ::chmod(encodedPath.constData(), mode & 07777);
    }

    struct timespec times[2];
    times[0].tv_sec = static_cast<time_t>(modificationTime);
    times[0].tv_nsec = 0;
    times[1] = times[0];
    ::utimensat(AT_FDCWD, encodedPath.constData(), times, AT_SYMLINK_NOFOLLOW);
#else
    Q_UNUSED(path)
    Q_UNUSED(mode)
    Q_UNUSED(modificationTime)
#endif
}

Archive::Entry *createEntry(const QString &path, const sqfs_tree_node_t *node)
{
    auto *entry = new Archive::Entry();
    const sqfs_inode_generic_t *inode = node->inode;

    const mode_t mode = static_cast<mode_t>(inode->base.mode);
    const bool isDirectory = S_ISDIR(mode);
    const QString entryPath = isDirectory ? path + QLatin1Char('/') : path;

    entry->setProperty("fullPath", entryPath);
    entry->setProperty("isDirectory", isDirectory);
    entry->setProperty("isExecutable", bool(mode & (S_IXUSR | S_IXGRP | S_IXOTH)));
    entry->setProperty("permissions", ReadOnlyArchiveInterface::permissionsToString(mode));
    entry->setProperty("size", inodeSize(inode));
    entry->setProperty("timestamp", QDateTime::fromSecsSinceEpoch(static_cast<qint64>(inode->base.mod_time)));
    entry->compressedSizeIsSet = false;

    entry->setProperty("owner", QString::number(node->uid));
    entry->setProperty("group", QString::number(node->gid));

    if (S_ISLNK(mode)) {
        entry->setProperty("link", symlinkTarget(inode));
    }

    return entry;
}
}

SquashfsPlugin::SquashfsPlugin(QObject *parent, const QVariantList &args)
    : ReadOnlyArchiveInterface(parent, args)
{
    qCDebug(ARK_LOG) << "Loaded SquashFS plugin";
}

SquashfsPlugin::~SquashfsPlugin()
{
    for (const auto entry : std::as_const(m_emittedEntries)) {
        entry->deleteLater();
    }
}

bool SquashfsPlugin::list()
{
    SquashfsReader reader;
    QString error;
    if (!reader.open(filename(), &error)) {
        qCWarning(ARK_LOG) << "Could not open SquashFS image:" << error;
        Q_EMIT this->error(i18n("Failed to open SquashFS image: %1", error));
        return false;
    }

    m_numberOfEntries = 0;

    const QString compression = reader.compressionName();
    if (!compression.isEmpty()) {
        Q_EMIT compressionMethodFound(compression);
    }

    const bool ok = visitTree(
        reader,
        [this](const QString &path, const sqfs_tree_node_t *node) {
            auto *entry = createEntry(path, node);
            m_emittedEntries.append(entry);
            Q_EMIT this->entry(entry);
            return true;
        },
        &error);

    if (!ok) {
        if (!error.isEmpty()) {
            qCWarning(ARK_LOG) << "Error while listing SquashFS image:" << error;
            Q_EMIT this->error(i18n("Failed to read SquashFS image: %1", error));
        }
        return false;
    }

    Q_EMIT progress(1.0);
    return true;
}

bool SquashfsPlugin::testArchive()
{
    return false;
}

bool SquashfsPlugin::doKill()
{
    return false;
}

bool SquashfsPlugin::extractFiles(const QList<Archive::Entry *> &files, const QString &destinationDirectory, const ExtractionOptions &options)
{
    SquashfsReader reader;
    QString error;
    if (!reader.open(filename(), &error)) {
        qCWarning(ARK_LOG) << "Could not open SquashFS image:" << error;
        Q_EMIT this->error(i18n("Failed to open SquashFS image: %1", error));
        return false;
    }

    const QString destination = QDir(destinationDirectory).absolutePath();
    if (!QDir().mkpath(destination)) {
        Q_EMIT this->error(i18n("Could not create destination directory: %1", destination));
        return false;
    }

    struct Selection {
        QString path;
        QString rootNode;
    };

    const bool extractAll = files.isEmpty();
    const bool preservePaths = options.preservePaths();
    const bool removeRootNode = options.isDragAndDropEnabled();

    QList<Selection> selections;
    selections.reserve(files.size());
    for (const Archive::Entry *file : files) {
        Selection selection;
        selection.rootNode = file->rootNode;
        selection.path = normalizePath(file->fullPath(NoTrailingSlash));
        selections.append(selection);
    }

    const auto findSelection = [&selections](const QString &path) -> const Selection * {
        for (const Selection &selection : selections) {
            if (selection.path == path || path.startsWith(selection.path + QLatin1Char('/'))) {
                return &selection;
            }
        }
        return nullptr;
    };

    struct PendingDirectory {
        QString path;
        mode_t mode;
        sqfs_u32 modificationTime;
    };
    QVector<PendingDirectory> pendingDirectories;

    bool overwriteAll = false;
    bool skipAll = false;
    bool failed = false;
    bool cancelled = false;

    const auto fail = [this, &error, &failed](const QString &message) {
        error = message;
        failed = true;
        Q_EMIT this->error(i18n("Failed to extract SquashFS image: %1", message));
    };

    const bool ok = visitTree(
        reader,
        [&](const QString &path, const sqfs_tree_node_t *node) -> bool {
            const sqfs_inode_generic_t *inode = node->inode;
            const Selection *selection = extractAll ? nullptr : findSelection(path);
            if (!extractAll && !selection) {
                return true;
            }

            const mode_t mode = static_cast<mode_t>(inode->base.mode);
            const bool isDirectory = S_ISDIR(mode);

            QString outputPath = path;
            if (!preservePaths) {
                if (isDirectory) {
                    return true;
                }
                const qsizetype slash = outputPath.lastIndexOf(QLatin1Char('/'));
                outputPath = slash >= 0 ? outputPath.mid(slash + 1) : outputPath;
            } else if (removeRootNode && selection) {
                outputPath = stripRootNode(outputPath, selection->rootNode);
            }

            if (outputPath.isEmpty()) {
                return true;
            }
            if (!isSafeRelativePath(outputPath)) {
                qCWarning(ARK_LOG) << "Skipping unsafe path in SquashFS image:" << outputPath;
                return true;
            }

            QString destinationPath = QDir(destination).filePath(outputPath);

            bool retry = true;
            while (retry && !failed && !cancelled) {
                retry = false;

                const bool exists = pathExists(destinationPath);
                const bool existingDir = isExistingDirectory(destinationPath);

                if (!isDirectory && exists) {
                    if (skipAll) {
                        return true;
                    }
                    if (!overwriteAll) {
                        OverwriteQuery query(path);
                        query.setArchiveFileName(filename());
                        query.setArchiveMimeType(mimetype().name());
                        query.setDestination(destinationPath);
                        Q_EMIT userQuery(&query);
                        query.waitForResponse();

                        if (query.responseCancelled()) {
                            cancelled = true;
                            Q_EMIT this->cancelled();
                            return false;
                        }
                        if (query.responseSkip()) {
                            return true;
                        }
                        if (query.responseAutoSkip()) {
                            skipAll = true;
                            return true;
                        }
                        if (query.responseOverwriteAll()) {
                            overwriteAll = true;
                        } else if (query.responseRename()) {
                            const QString newFilename = query.newFilename();
                            if (!newFilename.isEmpty()) {
                                destinationPath = QFileInfo(newFilename).isAbsolute() ? newFilename : QDir(destination).filePath(newFilename);
                                retry = true;
                                continue;
                            }
                        }
                    }

                    if (existingDir) {
                        Q_EMIT this->error(i18n("Cannot overwrite directory with file: %1", outputPath));
                        return false;
                    }
#ifdef Q_OS_UNIX
                    if (::unlink(QFile::encodeName(destinationPath).constData()) != 0 && errno != ENOENT) {
                        fail(QStringLiteral("Could not remove existing file: %1 (%2)").arg(destinationPath, QString::fromLocal8Bit(strerror(errno))));
                        return false;
                    }
#else
                    if (!QFile::remove(destinationPath)) {
                        fail(QStringLiteral("Could not remove existing file: %1").arg(destinationPath));
                        return false;
                    }
#endif
                } else if (isDirectory && exists && !existingDir) {
                    if (skipAll) {
                        return true;
                    }
                    if (!overwriteAll) {
                        OverwriteQuery query(path);
                        query.setArchiveFileName(filename());
                        query.setArchiveMimeType(mimetype().name());
                        query.setDestination(destinationPath);
                        query.setNoRenameMode(true);
                        Q_EMIT userQuery(&query);
                        query.waitForResponse();

                        if (query.responseCancelled()) {
                            cancelled = true;
                            Q_EMIT this->cancelled();
                            return false;
                        }
                        if (query.responseSkip()) {
                            return true;
                        }
                        if (query.responseAutoSkip()) {
                            skipAll = true;
                            return true;
                        }
                        if (query.responseOverwriteAll()) {
                            overwriteAll = true;
                        }
                    }
#ifdef Q_OS_UNIX
                    if (::unlink(QFile::encodeName(destinationPath).constData()) != 0) {
                        fail(QStringLiteral("Could not remove existing file: %1 (%2)").arg(destinationPath, QString::fromLocal8Bit(strerror(errno))));
                        return false;
                    }
#else
                    if (!QFile::remove(destinationPath)) {
                        fail(QStringLiteral("Could not remove existing file: %1").arg(destinationPath));
                        return false;
                    }
#endif
                }

                QString parentError;
                if (!ensureParentDirectories(destination, outputPath, &parentError)) {
                    fail(parentError);
                    return false;
                }

                if (isDirectory) {
                    if (!existingDir && !QDir().mkdir(destinationPath)) {
                        fail(QStringLiteral("Could not create directory: %1").arg(destinationPath));
                        return false;
                    }
                    pendingDirectories.append({destinationPath, mode, inode->base.mod_time});
                    return true;
                }

                if (S_ISLNK(mode)) {
                    const QString target = symlinkTarget(inode);
#ifdef Q_OS_UNIX
                    if (::symlink(QFile::encodeName(target).constData(), QFile::encodeName(destinationPath).constData()) != 0) {
                        fail(QStringLiteral("Could not create symlink %1: %2").arg(destinationPath, QString::fromLocal8Bit(strerror(errno))));
                        return false;
                    }
#else
                    if (!QFile::link(target, destinationPath)) {
                        fail(QStringLiteral("Could not create symlink %1").arg(destinationPath));
                        return false;
                    }
#endif
                    applyMetadata(destinationPath, mode, inode->base.mod_time);
                    return true;
                }

                if (S_ISREG(mode)) {
                    QFile outputFile(destinationPath);
                    if (!outputFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                        fail(QStringLiteral("Could not open file for writing: %1 (%2)").arg(destinationPath, outputFile.errorString()));
                        return false;
                    }

                    sqfs_u64 fileSize = 0;
                    const int sizeResult = sqfs_inode_get_file_size(inode, &fileSize);
                    if (sizeResult != 0) {
                        fail(QStringLiteral("Could not read file size for %1: %2").arg(path, errorString(sizeResult)));
                        return false;
                    }

                    QByteArray buffer(256 * 1024, '\0');
                    sqfs_u64 offset = 0;
                    while (offset < fileSize) {
                        if (QThread::currentThread()->isInterruptionRequested()) {
                            return false;
                        }

                        const sqfs_u32 chunkSize = static_cast<sqfs_u32>(qMin<sqfs_u64>(static_cast<sqfs_u64>(buffer.size()), fileSize - offset));
                        const sqfs_s32 bytesRead = sqfs_data_reader_read(reader.dataReader(), inode, offset, buffer.data(), chunkSize);
                        if (bytesRead < 0) {
                            fail(QStringLiteral("Could not read data for %1: %2").arg(path, errorString(bytesRead)));
                            return false;
                        }
                        if (bytesRead == 0) {
                            break;
                        }
                        if (outputFile.write(buffer.constData(), bytesRead) != bytesRead) {
                            fail(QStringLiteral("Could not write data for %1: %2").arg(destinationPath, outputFile.errorString()));
                            return false;
                        }
                        offset += static_cast<sqfs_u64>(bytesRead);
                    }

                    outputFile.close();
                    if (offset != fileSize) {
                        fail(QStringLiteral("Unexpected end of file while extracting: %1").arg(path));
                        return false;
                    }

                    applyMetadata(destinationPath, mode, inode->base.mod_time);
                    return true;
                }

                // Skip device nodes, sockets and FIFOs.
                return true;
            }

            return false;
        },
        &error);

    if (ok) {
        for (auto it = pendingDirectories.crbegin(); it != pendingDirectories.crend(); ++it) {
            applyMetadata(it->path, it->mode, it->modificationTime);
        }
    }

    if (failed) {
        return false;
    }
    if (cancelled) {
        return false;
    }
    if (!ok) {
        if (!error.isEmpty()) {
            qCWarning(ARK_LOG) << "Error while extracting SquashFS image:" << error;
            Q_EMIT this->error(i18n("Failed to extract SquashFS image: %1", error));
        }
        return false;
    }

    Q_EMIT progress(1.0);
    return true;
}

#include "moc_squashfsplugin.cpp"
#include "squashfsplugin.moc"
