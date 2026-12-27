/*
    SPDX-FileCopyrightText: 2026 Guo Yunhe <i@guoyunhe.me>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef SQUASHFSPLUGIN_H
#define SQUASHFSPLUGIN_H

#include "archiveinterface.h"

using namespace Kerfuffle;

class SquashfsPlugin : public Kerfuffle::ReadOnlyArchiveInterface
{
    Q_OBJECT

public:
    explicit SquashfsPlugin(QObject *parent, const QVariantList &args);
    ~SquashfsPlugin() override;

    bool list() override;
    bool testArchive() override;
    bool doKill() override;
    bool extractFiles(const QList<Archive::Entry *> &files, const QString &destinationDirectory, const ExtractionOptions &options) override;

private:
    QList<Archive::Entry *> m_emittedEntries;
};

#endif // SQUASHFSPLUGIN_H
