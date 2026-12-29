/*
    SPDX-FileCopyrightText: 2016 Ragnar Thomsen <rthomsen6@gmail.com>

    SPDX-License-Identifier: BSD-2-Clause
*/

#include "cli7ztest.h"
#include "archive_kerfuffle.h"
#include "cliplugin.h"
#include "jobs.h"
#include "testhelper.h"

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTextStream>

QTEST_GUILESS_MAIN(Cli7zTest)

using namespace Kerfuffle;

void Cli7zTest::initTestCase()
{
    m_plugin = m_pluginManager.pluginById(QLatin1String("kerfuffle_cli7z"));
}

void Cli7zTest::testArchive_data()
{
    QTest::addColumn<QString>("archivePath");
    QTest::addColumn<QString>("expectedBaseName");
    QTest::addColumn<bool>("isReadOnly");
    QTest::addColumn<bool>("isSingleFolder");
    QTest::addColumn<bool>("isMultiVolume");
    QTest::addColumn<int>("numberOfVolumes");
    QTest::addColumn<Archive::EncryptionType>("expectedEncryptionType");
    QTest::addColumn<QString>("expectedSubfolderName");

    QString archivePath = QFINDTESTDATA("data/one_toplevel_folder.7z");
    QTest::newRow("archive with one top-level folder")
        << archivePath << QStringLiteral("one_toplevel_folder") << false << true << false << 0 << Archive::Unencrypted << QStringLiteral("A");

    archivePath = QFINDTESTDATA("data/archive-multivolume.7z.001");
    QTest::newRow("7z multivolume") << archivePath << QStringLiteral("archive-multivolume") << true << false << true << 3 << Archive::Unencrypted
                                    << QStringLiteral("archive-multivolume");
}

void Cli7zTest::testArchive()
{
    if (!m_plugin || !m_plugin->isValid()) {
        QSKIP("cli7z plugin not available. Skipping test.", SkipSingle);
    }

    QFETCH(QString, archivePath);
    auto loadJob = Archive::load(archivePath, m_plugin, this);
    QVERIFY(loadJob);

    TestHelper::startAndWaitForResult(loadJob);
    auto archive = loadJob->archive();
    QVERIFY(archive);

    if (!archive->isValid()) {
        QSKIP("Could not load the cli7z plugin. Skipping test.", SkipSingle);
    }

    QFETCH(QString, expectedBaseName);
    QCOMPARE(archive->completeBaseName(), expectedBaseName);

    QFETCH(bool, isReadOnly);
    QCOMPARE(archive->isReadOnly(), isReadOnly);

    QFETCH(bool, isSingleFolder);
    QCOMPARE(archive->isSingleFolder(), isSingleFolder);

    QFETCH(bool, isMultiVolume);
    QCOMPARE(archive->isMultiVolume(), isMultiVolume);

    QFETCH(int, numberOfVolumes);
    QCOMPARE(archive->numberOfVolumes(), numberOfVolumes);

    QFETCH(Archive::EncryptionType, expectedEncryptionType);
    QCOMPARE(archive->encryptionType(), expectedEncryptionType);

    QFETCH(QString, expectedSubfolderName);
    QCOMPARE(archive->subfolderName(), expectedSubfolderName);
}

void Cli7zTest::testList_data()
{
    QTest::addColumn<QString>("outputTextFile");
    QTest::addColumn<int>("expectedEntriesCount");
    QTest::addColumn<bool>("isMultiVolume");
    // Is zero for non-multi-volume archives:
    QTest::addColumn<int>("numberOfVolumes");
    QTest::addColumn<QStringList>("compressionMethods");
    QTest::addColumn<QString>("encryptionMethod");
    // Index of some entry to be tested.
    QTest::addColumn<int>("someEntryIndex");
    // Entry metadata.
    QTest::addColumn<QString>("expectedName");
    QTest::addColumn<bool>("isDirectory");
    QTest::addColumn<bool>("isPasswordProtected");
    QTest::addColumn<qulonglong>("expectedSize");
    QTest::addColumn<QString>("expectedTimestamp");

    // p7zip version 16.02 tests

    QTest::newRow("normal-file-1602") << QFINDTESTDATA("data/archive-with-symlink-1602.txt") << 10 << false << 0 << QStringList{QStringLiteral("LZMA2")}
                                      << QString() << 4 << QStringLiteral("testarchive/dir2/file2.txt") << false << false << (qulonglong)32
                                      << QStringLiteral("2015-05-17T20:41:48");

    QTest::newRow("encrypted-1602") << QFINDTESTDATA("data/archive-encrypted-1602.txt") << 4 << false << 0 << QStringList{QStringLiteral("LZMA2")}
                                    << QStringLiteral("7zAES") << 1 << QStringLiteral("file2.txt") << false << true << (qulonglong)14
                                    << QStringLiteral("2016-03-02T22:37:55");

    QTest::newRow("multi-volume-1602") << QFINDTESTDATA("data/archive-multivol-1602.txt") << 2 << true << 5 << QStringList{QStringLiteral("LZMA2")} << QString()
                                       << 1 << QStringLiteral("largefile2") << false << false << (qulonglong)2097152 << QStringLiteral("2016-07-17T11:26:19");

    QTest::newRow("zip-with-AES256-encryption")
        << QFINDTESTDATA("data/archive-zip-AES256-1602.txt") << 4 << false << 0
        << QStringList{QStringLiteral("Store"), QStringLiteral("Store"), QStringLiteral("Deflate"), QStringLiteral("Deflate")} << QStringLiteral("AES256") << 3
        << QStringLiteral("testarchive/file2.txt") << false << true << (qulonglong)33 << QStringLiteral("2016-11-06T21:17:02");

    // p7zip version 15.14 tests

    QTest::newRow("normal-file-1514") << QFINDTESTDATA("data/archive-with-symlink-1514.txt") << 10 << false << 0 << QStringList{QStringLiteral("LZMA2")}
                                      << QString() << 4 << QStringLiteral("testarchive/dir2/file2.txt") << false << false << (qulonglong)32
                                      << QStringLiteral("2015-05-17T19:41:48");

    QTest::newRow("encrypted-1514") << QFINDTESTDATA("data/archive-encrypted-1514.txt") << 9 << false << 0 << QStringList{QStringLiteral("LZMA2")}
                                    << QStringLiteral("7zAES") << 3 << QStringLiteral("testarchive/dir1/file1.txt") << false << true << (qulonglong)32
                                    << QStringLiteral("2015-05-17T19:41:48");

    // p7zip version 15.09 tests

    QTest::newRow("normal-file-1509") << QFINDTESTDATA("data/archive-with-symlink-1509.txt") << 10 << false << 0 << QStringList{QStringLiteral("LZMA2")}
                                      << QString() << 4 << QStringLiteral("testarchive/dir2/file2.txt") << false << false << (qulonglong)32
                                      << QStringLiteral("2015-05-17T19:41:48");

    QTest::newRow("encrypted-1509") << QFINDTESTDATA("data/archive-encrypted-1509.txt") << 9 << false << 0 << QStringList{QStringLiteral("LZMA2")}
                                    << QStringLiteral("7zAES") << 3 << QStringLiteral("testarchive/dir1/file1.txt") << false << true << (qulonglong)32
                                    << QStringLiteral("2015-05-17T19:41:48");

    // p7zip version 9.38.1 tests

    QTest::newRow("normal-file-9381") << QFINDTESTDATA("data/archive-with-symlink-9381.txt") << 10 << false << 0 << QStringList{QStringLiteral("LZMA2")}
                                      << QString() << 4 << QStringLiteral("testarchive/dir2/file2.txt") << false << false << (qulonglong)32
                                      << QStringLiteral("2015-05-17T19:41:48");

    QTest::newRow("encrypted-9381") << QFINDTESTDATA("data/archive-encrypted-9381.txt") << 9 << false << 0 << QStringList{QStringLiteral("LZMA2")}
                                    << QStringLiteral("7zAES") << 3 << QStringLiteral("testarchive/dir1/file1.txt") << false << true << (qulonglong)32
                                    << QStringLiteral("2015-05-17T19:41:48");
}

void Cli7zTest::testList()
{
    if (!m_plugin || !m_plugin->isValid()) {
        QSKIP("cli7z plugin not available. Skipping test.", SkipSingle);
    }
    qRegisterMetaType<Archive::Entry *>("Archive::Entry*");
    CliPlugin *plugin = new CliPlugin(this, {QStringLiteral("dummy.7z"), QVariant::fromValue(m_plugin->metaData())});
    QSignalSpy signalSpyEntry(plugin, &CliPlugin::entry);
    QSignalSpy signalSpyCompMethod(plugin, &CliPlugin::compressionMethodFound);
    QSignalSpy signalSpyEncMethod(plugin, &CliPlugin::encryptionMethodFound);

    QFETCH(QString, outputTextFile);
    QFETCH(int, expectedEntriesCount);

    QFile outputText(outputTextFile);
    QVERIFY(outputText.open(QIODevice::ReadOnly));

    QTextStream outputStream(&outputText);
    while (!outputStream.atEnd()) {
        const QString line(outputStream.readLine());
        QVERIFY(plugin->readListLine(line));
    }

    QCOMPARE(signalSpyEntry.count(), expectedEntriesCount);

    QFETCH(bool, isMultiVolume);
    QCOMPARE(plugin->isMultiVolume(), isMultiVolume);

    QFETCH(int, numberOfVolumes);
    QCOMPARE(plugin->numberOfVolumes(), numberOfVolumes);

    QFETCH(QStringList, compressionMethods);
    QCOMPARE(signalSpyCompMethod.count(), compressionMethods.count());
    QStringList combinedCompMethods;
    for (int i = 0; i < signalSpyCompMethod.count(); i++) {
        combinedCompMethods.append(signalSpyCompMethod.at(i).at(0).toString());
    }
    QCOMPARE(combinedCompMethods, compressionMethods);

    QFETCH(QString, encryptionMethod);
    if (encryptionMethod.isEmpty()) {
        QCOMPARE(signalSpyEncMethod.count(), 0);
    } else {
        QVERIFY(signalSpyEncMethod.count() > 0);
        QCOMPARE(signalSpyEncMethod.at(0).at(0).toString(), encryptionMethod);
    }

    QFETCH(int, someEntryIndex);
    QVERIFY(someEntryIndex < signalSpyEntry.count());
    Archive::Entry *entry = signalSpyEntry.at(someEntryIndex).at(0).value<Archive::Entry *>();

    QFETCH(QString, expectedName);
    QCOMPARE(entry->fullPath(), expectedName);

    QFETCH(bool, isDirectory);
    QCOMPARE(entry->isDir(), isDirectory);

    QFETCH(bool, isPasswordProtected);
    QCOMPARE(entry->property("isPasswordProtected").toBool(), isPasswordProtected);

    QFETCH(qulonglong, expectedSize);
    QCOMPARE(entry->property("size").toULongLong(), expectedSize);

    QFETCH(QString, expectedTimestamp);
    QEXPECT_FAIL("", "Something changed since Qt 5.11, needs investigation.", Continue);
    QCOMPARE(entry->property("timestamp").toString(), expectedTimestamp);

    plugin->deleteLater();
}

void Cli7zTest::testListArgs_data()
{
    QTest::addColumn<QString>("archiveName");
    QTest::addColumn<QString>("password");
    QTest::addColumn<QStringList>("expectedArgs");

    QTest::newRow("unencrypted") << QStringLiteral("/tmp/foo.7z") << QString()
                                 << QStringList{
                                        QStringLiteral("l"),
                                        QStringLiteral("-slt"),
                                        QStringLiteral("/tmp/foo.7z"),
                                    };

    QTest::newRow("header-encrypted") << QStringLiteral("/tmp/foo.7z") << QStringLiteral("1234")
                                      << QStringList{
                                             QStringLiteral("l"),
                                             QStringLiteral("-slt"),
                                             QStringLiteral("-p1234"),
                                             QStringLiteral("/tmp/foo.7z"),
                                         };
}

void Cli7zTest::testListArgs()
{
    if (!m_plugin || !m_plugin->isValid()) {
        QSKIP("cli7z plugin not available. Skipping test.", SkipSingle);
    }

    QFETCH(QString, archiveName);
    CliPlugin *plugin = new CliPlugin(this, {QVariant(archiveName), QVariant::fromValue(m_plugin->metaData())});
    QVERIFY(plugin);

    QFETCH(QString, password);

    const auto replacedArgs = plugin->cliProperties()->listArgs(archiveName, password);

    QFETCH(QStringList, expectedArgs);
    QCOMPARE(replacedArgs, expectedArgs);

    plugin->deleteLater();
}

void Cli7zTest::testAddArgs_data()
{
    QTest::addColumn<QString>("archiveName");
    QTest::addColumn<QString>("password");
    QTest::addColumn<bool>("encryptHeader");
    QTest::addColumn<int>("compressionLevel");
    QTest::addColumn<QString>("compressionMethod");
    QTest::addColumn<ulong>("volumeSize");
    QTest::addColumn<QStringList>("expectedArgs");

    QTest::newRow("unencrypted") << QStringLiteral("/tmp/foo.7z") << QString() << false << 5 << QStringLiteral("LZMA2") << 0UL
                                 << QStringList{
                                        QStringLiteral("a"),
                                        QStringLiteral("-mx=5"),
                                        QStringLiteral("-m0=LZMA2"),
                                        QStringLiteral("/tmp/foo.7z"),
                                    };

    QTest::newRow("encrypted")
        << QStringLiteral("/tmp/foo.7z") << QStringLiteral("1234") << false << 5 << QStringLiteral("LZMA2") << 0UL
        << QStringList{QStringLiteral("a"), QStringLiteral("-p1234"), QStringLiteral("-mx=5"), QStringLiteral("-m0=LZMA2"), QStringLiteral("/tmp/foo.7z")};

    QTest::newRow("header-encrypted") << QStringLiteral("/tmp/foo.7z") << QStringLiteral("1234") << true << 5 << QStringLiteral("LZMA2") << 0UL
                                      << QStringList{
                                             QStringLiteral("a"),
                                             QStringLiteral("-p1234"),
                                             QStringLiteral("-mhe=on"),
                                             QStringLiteral("-mx=5"),
                                             QStringLiteral("-m0=LZMA2"),
                                             QStringLiteral("/tmp/foo.7z"),
                                         };

    QTest::newRow("multi-volume") << QStringLiteral("/tmp/foo.7z") << QString() << false << 5 << QStringLiteral("LZMA2") << 2500UL
                                  << QStringList{
                                         QStringLiteral("a"),
                                         QStringLiteral("-mx=5"),
                                         QStringLiteral("-m0=LZMA2"),
                                         QStringLiteral("-v2500k"),
                                         QStringLiteral("/tmp/foo.7z"),
                                     };

    QTest::newRow("comp-method-bzip2") << QStringLiteral("/tmp/foo.7z") << QString() << false << 5 << QStringLiteral("BZip2") << 0UL
                                       << QStringList{
                                              QStringLiteral("a"),
                                              QStringLiteral("-mx=5"),
                                              QStringLiteral("-m0=BZip2"),
                                              QStringLiteral("/tmp/foo.7z"),
                                          };
}

void Cli7zTest::testAddArgs()
{
    if (!m_plugin || !m_plugin->isValid()) {
        QSKIP("cli7z plugin not available. Skipping test.", SkipSingle);
    }

    QFETCH(QString, archiveName);
    CliPlugin *plugin = new CliPlugin(this, {QVariant(archiveName), QVariant::fromValue(m_plugin->metaData())});
    QVERIFY(plugin);

    QFETCH(QString, password);
    QFETCH(bool, encryptHeader);
    QFETCH(int, compressionLevel);
    QFETCH(ulong, volumeSize);
    QFETCH(QString, compressionMethod);

    auto replacedArgs = plugin->cliProperties()->addArgs(archiveName, {}, password, encryptHeader, compressionLevel, compressionMethod, QString(), volumeSize);
    // The -l switch is added only for the p7zip variant, we just ignore it for simplicity.
    if (replacedArgs.contains(QLatin1String("-l"))) {
        replacedArgs.removeAll(QStringLiteral("-l"));
    }

    QFETCH(QStringList, expectedArgs);
    QCOMPARE(replacedArgs, expectedArgs);

    plugin->deleteLater();
}

void Cli7zTest::testExtractArgs_data()
{
    QTest::addColumn<QString>("archiveName");
    QTest::addColumn<QList<Archive::Entry *>>("files");
    QTest::addColumn<bool>("preservePaths");
    QTest::addColumn<QString>("password");
    QTest::addColumn<QStringList>("expectedArgs");

    QTest::newRow("preserve paths, encrypted") << QStringLiteral("/tmp/foo.7z")
                                               << (QList<Archive::Entry *>{
                                                      new Archive::Entry(this, QStringLiteral("aDir/textfile2.txt"), QStringLiteral("aDir")),
                                                      new Archive::Entry(this, QStringLiteral("c.txt"), QString()),
                                                  })
                                               << true << QStringLiteral("1234")
                                               << QStringList{
                                                      QStringLiteral("x"),
                                                      QStringLiteral("-p1234"),
                                                      QStringLiteral("/tmp/foo.7z"),
                                                      QStringLiteral("--"),
                                                      QStringLiteral("aDir/textfile2.txt"),
                                                      QStringLiteral("c.txt"),
                                                  };

    QTest::newRow("preserve paths, unencrypted") << QStringLiteral("/tmp/foo.7z")
                                                 << (QList<Archive::Entry *>{
                                                        new Archive::Entry(this, QStringLiteral("aDir/textfile2.txt"), QStringLiteral("aDir")),
                                                        new Archive::Entry(this, QStringLiteral("c.txt"), QString()),
                                                    })
                                                 << true << QString()
                                                 << QStringList{
                                                        QStringLiteral("x"),
                                                        QStringLiteral("/tmp/foo.7z"),
                                                        QStringLiteral("--"),
                                                        QStringLiteral("aDir/textfile2.txt"),
                                                        QStringLiteral("c.txt"),
                                                    };

    QTest::newRow("without paths, encrypted") << QStringLiteral("/tmp/foo.7z")
                                              << (QList<Archive::Entry *>{
                                                     new Archive::Entry(this, QStringLiteral("aDir/textfile2.txt"), QStringLiteral("aDir")),
                                                     new Archive::Entry(this, QStringLiteral("c.txt"), QString()),
                                                 })
                                              << false << QStringLiteral("1234")
                                              << QStringList{
                                                     QStringLiteral("e"),
                                                     QStringLiteral("-p1234"),
                                                     QStringLiteral("/tmp/foo.7z"),
                                                     QStringLiteral("--"),
                                                     QStringLiteral("aDir/textfile2.txt"),
                                                     QStringLiteral("c.txt"),
                                                 };

    QTest::newRow("without paths, unencrypted") << QStringLiteral("/tmp/foo.7z")
                                                << (QList<Archive::Entry *>{
                                                       new Archive::Entry(this, QStringLiteral("aDir/textfile2.txt"), QStringLiteral("aDir")),
                                                       new Archive::Entry(this, QStringLiteral("c.txt"), QString()),
                                                   })
                                                << false << QString()
                                                << QStringList{
                                                       QStringLiteral("e"),
                                                       QStringLiteral("/tmp/foo.7z"),
                                                       QStringLiteral("--"),
                                                       QStringLiteral("aDir/textfile2.txt"),
                                                       QStringLiteral("c.txt"),
                                                   };
}

void Cli7zTest::testExtractArgs()
{
    if (!m_plugin || !m_plugin->isValid()) {
        QSKIP("cli7z plugin not available. Skipping test.", SkipSingle);
    }

    QFETCH(QString, archiveName);
    CliPlugin *plugin = new CliPlugin(this, {QVariant(archiveName), QVariant::fromValue(m_plugin->metaData())});
    QVERIFY(plugin);

    QFETCH(QList<Archive::Entry *>, files);
    QStringList filesList;
    for (const Archive::Entry *e : std::as_const(files)) {
        filesList << e->fullPath(NoTrailingSlash);
    }

    QFETCH(bool, preservePaths);
    QFETCH(QString, password);

    const auto replacedArgs = plugin->cliProperties()->extractArgs(archiveName, filesList, preservePaths, password);

    QFETCH(QStringList, expectedArgs);
    if (plugin->hasBatchExtractionProgress()) {
        expectedArgs.insert(1, QStringLiteral("-bse1"));
        expectedArgs.insert(2, QStringLiteral("-bsp2"));
    }
    QCOMPARE(replacedArgs, expectedArgs);

    plugin->deleteLater();
}

void Cli7zTest::testCarriageReturnProgress()
{
    if (!m_plugin || !m_plugin->isValid()) {
        QSKIP("cli7z plugin not available.");
    }

    const QByteArray path = qgetenv("PATH");
    const QString testPath = QDir::toNativeSeparators(QStringLiteral(FAKE_7Z_DIR)) + QDir::listSeparator() + QString::fromLocal8Bit(path);
    qputenv("PATH", testPath.toLocal8Bit());
    const auto restorePath = qScopeGuard([&path] {
        qputenv("PATH", path);
    });

    CliPlugin plugin(this, {QStringLiteral("test.7z"), QVariant::fromValue(m_plugin->metaData())});
    QList<int> percentages;
    connect(&plugin, &CliPlugin::progress, this, [&percentages](double progress) {
        percentages << qRound(100 * progress);
    });
    QSignalSpy finishedSpy(&plugin, &CliPlugin::finished);

    const QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    QVERIFY(plugin.extractFiles({}, destDir.path(), ExtractionOptions()));
    QVERIFY(finishedSpy.count() > 0 || finishedSpy.wait());

    QCOMPARE(finishedSpy.at(0).at(0).toBool(), true);
    QCOMPARE(percentages, QList<int>({21, 48, 100}));
}

void Cli7zTest::testExtractProgress()
{
    if (!m_plugin || !m_plugin->isValid()) {
        QSKIP("cli7z plugin not available.");
    }
    CliPlugin plugin(this, {QStringLiteral("test.7z"), QVariant::fromValue(m_plugin->metaData())});
    QSignalSpy spy(&plugin, &CliPlugin::progress);

    plugin.readProgress("  0M Scan\b\b  0%\b\b  7% 1 - 90%.txt\b\b 2");
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toDouble(), 0.07);
    plugin.readProgress("3%\b\b 23%\b\b 19%\b\b100%");
    QCOMPARE(spy.count(), 2);
    QCOMPARE(spy.at(1).at(0).toDouble(), 0.23);
}

void Cli7zTest::testItemsProcessed()
{
    if (!m_plugin || !m_plugin->isValid()) {
        QSKIP("cli7z plugin not available.");
    }
    CliPlugin plugin(this, {QStringLiteral("test.7z"), QVariant::fromValue(m_plugin->metaData())});
    QSignalSpy spy(&plugin, &CliPlugin::itemsProcessed);

    plugin.readProgress("  0%\b\b  7% - 12 a.txt\b\b 21% 1\b\b 42% 1");
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toULongLong(), 1);
    // A new count is reported at most every 100 ms.
    QTest::qWait(110);
    plugin.readProgress("3 - 90% 5 b.txt\b\b");
    QCOMPARE(spy.count(), 2);
    QCOMPARE(spy.at(1).at(0).toULongLong(), 13);

    // An unchanged count is not reported again.
    QTest::qWait(110);
    plugin.readProgress(" 95% 13\b");
    QCOMPARE(spy.count(), 2);

    // The final count does not wait.
    plugin.readExtractLine(QStringLiteral("Everything is Ok"));
    QCOMPARE(spy.count(), 3);
    QCOMPARE(spy.at(2).at(0).toULongLong(), plugin.numberOfEntries());
}

void Cli7zTest::testCorruptFileMessages_data()
{
    QTest::addColumn<QString>("line");
    QTest::addColumn<bool>("isError");

    QTest::newRow("CRC") << QStringLiteral("ERROR: CRC Failed : a.txt") << true;
    QTest::newRow("data") << QStringLiteral("ERROR: Data Error : a.txt") << true;
    QTest::newRow("unexpected end") << QStringLiteral("ERROR: Unexpected end of data : a.txt") << true;
    QTest::newRow("unavailable data") << QStringLiteral("ERROR: Unavailable data : a.txt") << true;
    QTest::newRow("no error") << QStringLiteral("Everything is Ok") << false;
}

void Cli7zTest::testCorruptFileMessages()
{
    if (!m_plugin || !m_plugin->isValid()) {
        QSKIP("cli7z plugin not available. Skipping test.", SkipSingle);
    }

    CliPlugin plugin(this, {QStringLiteral("foo.7z"), QVariant::fromValue(m_plugin->metaData())});
    QSignalSpy errorSpy(&plugin, &CliPlugin::error);

    QFETCH(QString, line);
    QFETCH(bool, isError);
    QCOMPARE(plugin.readExtractLine(line), !isError);
    QCOMPARE(errorSpy.count(), isError ? 1 : 0);
}

void Cli7zTest::testExtractCorruptFile()
{
    if (!m_plugin || !m_plugin->isValid()) {
        QSKIP("cli7z plugin not available. Skipping test.", SkipSingle);
    }

    auto loadJob = Archive::load(QFINDTESTDATA("data/data-error.7z"), m_plugin, this);
    QVERIFY(loadJob);
    auto archive = loadJob->archive();
    TestHelper::startAndWaitForResult(loadJob);
    QVERIFY(archive->isValid());

    const QTemporaryDir destDir;
    QVERIFY(destDir.isValid());
    auto extractJob = archive->extractFiles({}, destDir.path(), ExtractionOptions());
    QVERIFY(extractJob);
    extractJob->setAutoDelete(false);
    TestHelper::startAndWaitForResult(extractJob);
    QVERIFY(extractJob->error() != 0);
    extractJob->deleteLater();
}

void Cli7zTest::testWrongPasswordMessages_data()
{
    QTest::addColumn<QString>("line");
    QTest::addColumn<bool>("isWrongPassword");

    QTest::newRow("7z data") << QStringLiteral("ERROR: Data Error in encrypted file. Wrong password? : a.txt") << true;
    QTest::newRow("7z CRC") << QStringLiteral("ERROR: CRC Failed in encrypted file. Wrong password? : a.txt") << true;
    QTest::newRow("zip") << QStringLiteral("ERROR: Wrong password : a.txt") << true;
    QTest::newRow("encrypted header, list") << QStringLiteral("ERROR: a.7z : Cannot open encrypted archive. Wrong password?") << true;
    QTest::newRow("encrypted header, extract") << QStringLiteral("Cannot open encrypted archive. Wrong password?") << true;
    QTest::newRow("listed name") << QStringLiteral("Path = Wrong password list.txt") << false;
    QTest::newRow("archive name") << QStringLiteral("Listing archive: /tmp/Wrong password.7z") << false;
    QTest::newRow("corrupt file") << QStringLiteral("ERROR: Data Error : Wrong password list.txt") << false;
}

void Cli7zTest::testWrongPasswordMessages()
{
    if (!m_plugin || !m_plugin->isValid()) {
        QSKIP("cli7z plugin not available. Skipping test.", SkipSingle);
    }

    CliPlugin plugin(this, {QStringLiteral("foo.7z"), QVariant::fromValue(m_plugin->metaData())});
    QFETCH(QString, line);
    QTEST(plugin.isWrongPasswordMsg(line), "isWrongPassword");
}

void Cli7zTest::testLoadWrongPasswordName()
{
    if (!m_plugin || !m_plugin->isValid()) {
        QSKIP("cli7z plugin not available. Skipping test.", SkipSingle);
    }

    auto loadJob = Archive::load(QFINDTESTDATA("data/wrong-password-name.7z"), m_plugin, this);
    QVERIFY(loadJob);
    loadJob->setAutoDelete(false);
    TestHelper::startAndWaitForResult(loadJob);
    QCOMPARE(loadJob->error(), 0);
    QCOMPARE(loadJob->archive()->numberOfEntries(), 1u);
    loadJob->deleteLater();
}

void Cli7zTest::testRDAAttributes()
{
    if (!m_plugin || !m_plugin->isValid()) {
        QSKIP("cli7z plugin not available. Skipping test.", SkipSingle);
    }

    auto loadJob = Archive::load(QFINDTESTDATA("data/RDA-attributes.zip"), m_plugin, this);
    QVERIFY(loadJob);

    int numberOfFolders = 0;
    connect(loadJob, &Job::newEntry, this, [&numberOfFolders](Archive::Entry *entry) {
        if (entry->isDir()) {
            numberOfFolders++;
        }
    });

    TestHelper::startAndWaitForResult(loadJob);
    QCOMPARE(numberOfFolders, 2);
}

#include "moc_cli7ztest.cpp"
