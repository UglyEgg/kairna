// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
#pragma once

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace kairna {
// The kernel releases this lease even if the manager crashes. A marker is
// created only after locking, so a concurrent sweep cannot race initialization.
class NestedStorage final
{
    static int lockDirectory(const QString &path)
    {
        const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) return -1;
        struct stat info {};
        if (::fstat(fd, &info) == 0 && info.st_uid == ::geteuid() && !(info.st_mode & 0077)
            && ::flock(fd, LOCK_EX | LOCK_NB) == 0) return fd;
        ::close(fd);
        return -1;
    }

    QTemporaryDir directory;
    int lease = -1;
public:
    explicit NestedStorage(const QString &cache)
        : directory(cache + QStringLiteral("/nested-XXXXXX"))
    {
        if (!directory.isValid()) return;
        lease = lockDirectory(directory.path());
        if (lease < 0) return;
        QFile marker(directory.filePath(QStringLiteral(".kairna-nested-v1")));
        if (!marker.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            ::close(lease);
            lease = -1;
        }
    }
    ~NestedStorage()
    {
        if (lease >= 0) {
            directory.remove();
            ::close(lease);
        }
    }
    bool isValid() const { return lease >= 0; }
    QString filePath(const QString &name) const { return directory.filePath(name); }

    static void reclaim(const QString &cache)
    {
        if (cache.isEmpty()) return;
        const auto entries = QDir(cache).entryInfoList({QStringLiteral("nested-??????")},
            QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Unsorted);
        for (const auto &entry : entries) {
            const auto path = entry.absoluteFilePath();
            const int fd = lockDirectory(path);
            if (fd < 0) continue;
            struct stat marker {};
            if (::fstatat(fd, ".kairna-nested-v1", &marker, AT_SYMLINK_NOFOLLOW) == 0
                && S_ISREG(marker.st_mode) && marker.st_uid == ::geteuid())
                QDir(path).removeRecursively();
            ::close(fd);
        }
    }
};
} // namespace kairna
