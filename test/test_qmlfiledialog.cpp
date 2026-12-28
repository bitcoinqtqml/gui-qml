// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <QtTest/QtTest>

#include <qml/filepaths.h>
#include <qml/qmlfiledialog.h>

#include <QApplication>
#include <QFileDialog>
#include <QLineEdit>
#include <QSignalSpy>
#include <QUrl>

namespace {
//! The chooser owns its QFileDialog privately, so reach it as a top level widget.
QFileDialog* VisibleFileDialog()
{
    for (QWidget* widget : QApplication::topLevelWidgets()) {
        if (auto* dialog = qobject_cast<QFileDialog*>(widget)) {
            if (dialog->isVisible()) return dialog;
        }
    }
    return nullptr;
}
} // namespace

class QmlFileDialogTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void localFileUrlEncodesThePath_data();
    void localFileUrlEncodesThePath();
    void homeUrlsPointIntoTheHomeDirectory();
    void folderUrlsRoundTripThroughFiles();
    void localPathsDecodeOnlyFileUrls();
    void saveModeAsksToSaveNotToOpen();
    void overwriteConfirmationCanBeTurnedOff();
    void openModeRequiresAnExistingFile();
    void directoryModeShowsDirectoriesOnly();
    void onlyDirectoryModeShowsHiddenEntries();
    void propertiesReachTheDialog();
    void acceptedCarriesTheSelectedFile();
    void currentFileIsPreselected();
    void chooserAdmissionRejectsOverlapAndReentry();
    void cancellingChooserReleasesAdmission();
};

void QmlFileDialogTests::localFileUrlEncodesThePath_data()
{
    QTest::addColumn<QString>("folder");
    QTest::addColumn<QString>("file_name");
    QTest::addColumn<QString>("expected");

    QTest::newRow("unix") << "/home/alice" << "activity.csv" << "file:///home/alice/activity.csv";
    QTest::newRow("drive letter") << "C:/Users/alice" << "activity.csv" << "file:///C:/Users/alice/activity.csv";
    QTest::newRow("drive letter folder") << "C:/Users/alice" << "" << "file:///C:/Users/alice";
    QTest::newRow("hash") << "/home/a#b" << "activity.csv" << "file:///home/a%23b/activity.csv";
    QTest::newRow("percent") << "/home/100%" << "activity.csv" << "file:///home/100%25/activity.csv";
    QTest::newRow("question mark") << "/home/a?b" << "" << "file:///home/a%3Fb";
}

void QmlFileDialogTests::localFileUrlEncodesThePath()
{
    QFETCH(QString, folder);
    QFETCH(QString, file_name);
    QFETCH(QString, expected);

    const FilePaths paths{folder};
    const QUrl home{paths.homeFolderUrl()};
    const QUrl url{file_name.isEmpty() ? home : paths.fileUrlInFolder(home, file_name)};
    QCOMPARE(url.toString(QUrl::FullyEncoded), expected);
    QVERIFY(url.isLocalFile());
    QVERIFY(url.host().isEmpty());
    QVERIFY(!url.hasFragment());
    QVERIFY(!url.hasQuery());
}

void QmlFileDialogTests::homeUrlsPointIntoTheHomeDirectory()
{
    const FilePaths paths;
    QCOMPARE(paths.homeFolderUrl().toLocalFile(), QDir::homePath());
}

void QmlFileDialogTests::folderUrlsRoundTripThroughFiles()
{
    const FilePaths paths;
    const QUrl folder{QUrl::fromLocalFile("/home/a#b")};
    const QUrl file{paths.fileUrlInFolder(folder, "activity.csv")};
    QCOMPARE(file.toString(QUrl::FullyEncoded), QString{"file:///home/a%23b/activity.csv"});
    QCOMPARE(paths.folderUrlOfFile(file), folder);
    QCOMPARE(paths.fileUrlFromPath(QStringLiteral("/home/a#b/activity.csv")), file);
    QCOMPARE(paths.folderUrlFromPath(QStringLiteral("/home/a#b/activity.csv")), folder);
    QCOMPARE(paths.folderUrlFromPath(QString{}), paths.homeFolderUrl());
    QCOMPARE(paths.localFilePath(file.toString()), QStringLiteral("/home/a#b/activity.csv"));

    const QUrl share{"file://server/share"};
    const QUrl csv{paths.fileUrlInFolder(share, "activity #1%20.csv")};
    QCOMPARE(csv.toString(QUrl::FullyEncoded), QString{"file://server/share/activity%20%231%2520.csv"});
    QCOMPARE(paths.folderUrlOfFile(csv), share);
    QCOMPARE(FilePaths::LocalFilePath(csv.toString()), QString{"//server/share/activity #1%20.csv"});

    const QUrl remote{"https://example.com/activity.csv"};
    QVERIFY(paths.folderUrlOfFile(remote).isEmpty());
    QVERIFY(paths.fileUrlInFolder(remote, "activity.csv").isEmpty());
    QVERIFY(paths.fileUrlInFolder(QUrl{}, "activity.csv").isEmpty());
}

void QmlFileDialogTests::localPathsDecodeOnlyFileUrls()
{
    const QString native{QStringLiteral("C:/Users/Alice/钱包 #1%20.psbt")};
    QCOMPARE(FilePaths::LocalFilePath(native), native);
    const QString content{QStringLiteral("content://provider/tree/primary%3ADownload")};
    QCOMPARE(FilePaths::LocalFilePath(content), content);
    const QString name{QStringLiteral("/tmp/钱包 #1%20.bak")};
    QCOMPARE(FilePaths::LocalFilePath(QUrl::fromLocalFile(name).toString()), name);
    QVERIFY(FilePaths::LocalFilePath("file://[invalid/path").isEmpty());
#ifdef Q_OS_WIN
    const FilePaths paths;
    const QUrl root{"file:///C:/"};
    QCOMPARE(paths.folderUrlOfFile(paths.fileUrlInFolder(root, "activity.csv")), root);
    QCOMPARE(FilePaths::LocalFilePath("file:///C:/Users/Alice/a%23b.psbt"), QString{"C:/Users/Alice/a#b.psbt"});
#endif
}

void QmlFileDialogTests::saveModeAsksToSaveNotToOpen()
{
    QmlFileDialog chooser;
    chooser.setFileMode(QmlFileDialog::SaveFile);
    chooser.open();

    QFileDialog* dialog = VisibleFileDialog();
    QVERIFY(dialog);
    // The QtQuick.Dialogs fallback hardcodes Open | Cancel whatever fileMode
    // says, which is what made a new file name impossible to commit. The accept
    // button follows from the accept mode, and its label is only filled in once
    // the dialog builds its widgets, which an offscreen platform never does.
    QCOMPARE(dialog->acceptMode(), QFileDialog::AcceptSave);
    QCOMPARE(dialog->fileMode(), QFileDialog::AnyFile);
    chooser.close();
}

void QmlFileDialogTests::overwriteConfirmationCanBeTurnedOff()
{
    QmlFileDialog chooser;
    chooser.setFileMode(QmlFileDialog::SaveFile);
    chooser.open();
    QFileDialog* dialog = VisibleFileDialog();
    QVERIFY(dialog);
    QVERIFY(!dialog->testOption(QFileDialog::DontConfirmOverwrite));
    chooser.close();

    chooser.setConfirmOverwrite(false);
    chooser.open();
    dialog = VisibleFileDialog();
    QVERIFY(dialog);
    QVERIFY(dialog->testOption(QFileDialog::DontConfirmOverwrite));
    chooser.close();
}

void QmlFileDialogTests::openModeRequiresAnExistingFile()
{
    QmlFileDialog chooser;
    chooser.setFileMode(QmlFileDialog::OpenFile);
    chooser.open();

    QFileDialog* dialog = VisibleFileDialog();
    QVERIFY(dialog);
    QCOMPARE(dialog->acceptMode(), QFileDialog::AcceptOpen);
    QCOMPARE(dialog->fileMode(), QFileDialog::ExistingFile);
    QVERIFY(!dialog->testOption(QFileDialog::ShowDirsOnly));
    chooser.close();
}

void QmlFileDialogTests::directoryModeShowsDirectoriesOnly()
{
    QmlFileDialog chooser;
    chooser.setFileMode(QmlFileDialog::Directory);
    chooser.open();

    QFileDialog* dialog = VisibleFileDialog();
    QVERIFY(dialog);
    QCOMPARE(dialog->fileMode(), QFileDialog::Directory);
    QVERIFY(dialog->testOption(QFileDialog::ShowDirsOnly));
    chooser.close();
}

void QmlFileDialogTests::onlyDirectoryModeShowsHiddenEntries()
{
    QmlFileDialog chooser;
    chooser.setFileMode(QmlFileDialog::Directory);
    chooser.open();

    QFileDialog* dialog = VisibleFileDialog();
    QVERIFY(dialog);
    QVERIFY(dialog->filter().testFlag(QDir::Hidden));
    chooser.close();

    // The chooser reuses its dialog, so a later file mode must drop the flag.
    chooser.setFileMode(QmlFileDialog::OpenFile);
    chooser.open();
    dialog = VisibleFileDialog();
    QVERIFY(dialog);
    QVERIFY(!dialog->filter().testFlag(QDir::Hidden));
    chooser.close();
}

void QmlFileDialogTests::propertiesReachTheDialog()
{
    QmlFileDialog chooser;
    chooser.setTitle(QStringLiteral("Export activity"));
    chooser.setDefaultSuffix(QStringLiteral("csv"));
    chooser.setNameFilters({QStringLiteral("Comma separated file (*.csv)")});
    chooser.setCurrentFolder(QUrl::fromLocalFile(QDir::tempPath()));
    chooser.open();

    QFileDialog* dialog = VisibleFileDialog();
    QVERIFY(dialog);
    QCOMPARE(dialog->windowTitle(), QStringLiteral("Export activity"));
    QCOMPARE(dialog->defaultSuffix(), QStringLiteral("csv"));
    QCOMPARE(dialog->nameFilters(), QStringList{QStringLiteral("Comma separated file (*.csv)")});
    QCOMPARE(dialog->directory().absolutePath(), QDir::tempPath());
    chooser.close();
}

void QmlFileDialogTests::acceptedCarriesTheSelectedFile()
{
    // Offscreen takes the native path, which emits urlSelected and hides the bug.
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    const auto restore{qScopeGuard([] { QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, false); })};

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QmlFileDialog chooser;
    chooser.setFileMode(QmlFileDialog::SaveFile);
    chooser.setCurrentFolder(QUrl::fromLocalFile(dir.path()));
    chooser.open();

    QFileDialog* dialog = VisibleFileDialog();
    QVERIFY(dialog);

    QSignalSpy accepted(&chooser, &QmlFileDialog::accepted);
    QUrl selected_on_accept;
    connect(&chooser, &QmlFileDialog::accepted, this, [&] { selected_on_accept = chooser.selectedFile(); });
    auto* name_field{dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))};
    QVERIFY(name_field);
    name_field->clear();
    QTest::keyClicks(name_field, QStringLiteral("activity.csv"));
    QTest::keyClick(name_field, Qt::Key_Return);

    const QUrl expected{QUrl::fromLocalFile(dir.filePath(QStringLiteral("activity.csv")))};
    QCOMPARE(accepted.count(), 1);
    QCOMPARE(selected_on_accept, expected);
    QCOMPARE(chooser.selectedFile(), expected);
    QVERIFY(!chooser.isVisible());
}

void QmlFileDialogTests::currentFileIsPreselected()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path{dir.filePath(QStringLiteral("wallet-watch-only.txt"))};
    QmlFileDialog chooser;
    chooser.setFileMode(QmlFileDialog::SaveFile);
    chooser.setCurrentFolder(QUrl::fromLocalFile(dir.path()));
    chooser.setCurrentFile(QUrl::fromLocalFile(path));
    chooser.open();

    QFileDialog* dialog = VisibleFileDialog();
    QVERIFY(dialog);
    QCOMPARE(dialog->directory().absolutePath(), QDir{dir.path()}.absolutePath());
    QCOMPARE(dialog->selectedFiles(), QStringList{path});
    chooser.close();
}

void QmlFileDialogTests::chooserAdmissionRejectsOverlapAndReentry()
{
    QmlFileDialog first;
    QmlFileDialog second;
    first.setFileMode(QmlFileDialog::OpenFile);
    second.setFileMode(QmlFileDialog::SaveFile);

    first.open();
    QVERIFY(first.isVisible());

    // Re-entrant open on the same chooser and overlapping open on a second
    // chooser must both be rejected while the first chooser is open (#1066).
    first.open();
    second.open();
    QVERIFY(!second.isVisible());

    first.close();
}

void QmlFileDialogTests::cancellingChooserReleasesAdmission()
{
    QmlFileDialog first;
    QmlFileDialog second;
    first.setFileMode(QmlFileDialog::OpenFile);
    second.setFileMode(QmlFileDialog::SaveFile);

    first.open();
    QVERIFY(first.isVisible());
    QFileDialog* dialog = VisibleFileDialog();
    QVERIFY(dialog);
    dialog->reject();
    QVERIFY(!first.isVisible());

    second.open();
    QVERIFY(second.isVisible());
    second.close();
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(QmlFileDialogTests)
#else
QTEST_MAIN(QmlFileDialogTests)
#endif
#include "test_qmlfiledialog.moc"
