#include "Gui/PackExportDialog.hpp"
#include "Fixture.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QTreeWidget>

using namespace fixture;
class PackExportDialogTest final : public QObject {
  Q_OBJECT
private slots:
  void exportThroughDialog() {
    Fixture f;
    QVERIFY(f.withMod());
    QVERIFY(f.write("config/visual.toml", "distance=8"));
    PackExportDialog dialog(f.game);
    dialog.show();
    QTest::qWait(30);
    QVERIFY(f.api.received.isEmpty());
    auto *mode = dialog.findChild<QComboBox *>("packExportLookup");
    auto *preview = dialog.findChild<QPushButton *>("packExportPreview");
    auto *save = dialog.findChild<QPushButton *>("packExportSave");
    auto *status = dialog.findChild<QLabel *>("packExportStatus");
    auto *tabs = dialog.findChild<QTabWidget *>("packExportTabs");
    auto *configs = dialog.findChild<QTreeWidget *>("packExportOverrides");
    auto *index = dialog.findChild<QPlainTextEdit *>("packExportIndex");
    auto *version = dialog.findChild<QLineEdit *>("packExportVersion");
    auto *dest = dialog.findChild<QLineEdit *>("packExportDestination");
    QVERIFY(mode && preview && save && status && tabs && configs && index && version && dest);
    QCOMPARE(mode->currentIndex(), 0);
    QVERIFY(!save->isEnabled());
    mode->setCurrentIndex(1);
    version->setText(f.options.versionId);
    dest->setText(f.output);
    QTest::mouseClick(preview, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 8000);
    QCOMPARE(f.api.received.size(), 2);
    QVERIFY2(save->isEnabled(), qPrintable(status->text()));
    tabs->setCurrentIndex(2);
    QCOMPARE(configs->topLevelItemCount(), 1);
    auto *item = configs->topLevelItem(0);
    QCOMPARE(item->checkState(0), Qt::Unchecked);
    configs->setCurrentItem(item);
    configs->setFocus();
    QTest::keyClick(configs, Qt::Key_Space);
    QCOMPARE(item->checkState(0), Qt::Checked);
    QCOMPARE(dialog.findChild<QPlainTextEdit *>("packExportContents")->toPlainText(), "distance=8");
    tabs->setCurrentIndex(3);
    const auto json = index->toPlainText().toUtf8();
    QVERIFY(json.contains("sha512"));
    QTimer::singleShot(10, &dialog, [&] {
      if (auto *box = dialog.findChild<QMessageBox *>("packExportConfirm"))
        box->reject();
    });
    QTest::mouseClick(save, Qt::LeftButton);
    QVERIFY(!QFileInfo::exists(f.output));
    QVERIFY(save->isEnabled());
    QTimer::singleShot(10, &dialog, [&] {
      if (auto *box = dialog.findChild<QMessageBox *>("packExportConfirm"))
        box->button(QMessageBox::Yes)->click();
    });
    QTest::mouseClick(save, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 8000);
    QVERIFY2(QFileInfo::exists(f.output), qPrintable(status->text()));
    const auto files = archiveContents(f.output);
    CHECK_OK(files);
    QCOMPARE(files->value("modrinth.index.json"), json);
    QCOMPARE(files->value("overrides/config/visual.toml"), "distance=8");
    CHECK_OK(PackImport::open(f.output, f.root));
    QTest::keyClick(&dialog, Qt::Key_Escape);
    QVERIFY(!dialog.isVisible());
  }

  void offlinePartialAndRecovery() {
    Fixture f;
    QVERIFY(f.withMod());
    PackExportDialog dialog(f.game);
    dialog.show();
    auto *preview = dialog.findChild<QPushButton *>("packExportPreview");
    auto *save = dialog.findChild<QPushButton *>("packExportSave");
    auto *partial = dialog.findChild<QCheckBox *>("packExportAllowIncomplete");
    auto *status = dialog.findChild<QLabel *>("packExportStatus");
    auto *issues = dialog.findChild<QTreeWidget *>("packExportIssues");
    auto *destination = dialog.findChild<QLineEdit *>("packExportDestination");
    auto *mode = dialog.findChild<QComboBox *>("packExportLookup");
    dialog.findChild<QLineEdit *>("packExportVersion")->setText("1.0");
    destination->setText(f.output);
    QTest::mouseClick(preview, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 5000);
    QCOMPARE(issues->topLevelItemCount(), 1);
    QVERIFY(partial->isVisible());
    QVERIFY(!partial->isChecked());
    QVERIFY(!save->isEnabled());
    QVERIFY(f.api.received.isEmpty());
    partial->setChecked(true);
    QVERIFY(save->isEnabled());
    auto accept = [&] {
      QTimer::singleShot(10, &dialog, [&] {
        if (auto *box = dialog.findChild<QMessageBox *>("packExportConfirm"))
          box->button(QMessageBox::Yes)->click();
      });
      QTest::mouseClick(save, Qt::LeftButton);
    };
    QVERIFY(put(f.output, "existing"));
    accept();
    QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 5000);
    QCOMPARE(read(f.output), "existing");
    QVERIFY2(status->text().contains("已存在"), qPrintable(status->text()));
    const auto other = f.temp.filePath("partial.mrpack");
    destination->setText(other);
    accept();
    QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 5000);
    QVERIFY2(status->text().contains("不完整"), qPrintable(status->text()));
    const auto reopened = PackImport::open(other, f.root);
    CHECK_OK(reopened);
    QVERIFY(reopened->pack->name.contains("不完整"));
    QVERIFY(reopened->pack->files.isEmpty());
    mode->setCurrentIndex(1);
    QVERIFY(!partial->isChecked());
    QVERIFY(!save->isEnabled());
    QVERIFY(f.api.received.isEmpty());
    QTest::mouseClick(preview, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 5000);
    QVERIFY(!partial->isVisible());
    QCOMPARE(issues->topLevelItemCount(), 0);
    QCOMPARE(f.api.received.size(), 2);
  }

  void cancelSlowLookup() {
    Fixture f;
    QVERIFY(f.withMod());
    QTcpServer pending;
    QVERIFY(pending.listen(QHostAddress::LocalHost));
    zml::packexport::setFixturePort(pending.serverPort());
    PackExportDialog dialog(f.game);
    dialog.show();
    auto *preview = dialog.findChild<QPushButton *>("packExportPreview");
    auto *close = dialog.findChild<QPushButton *>("packExportClose");
    auto *save = dialog.findChild<QPushButton *>("packExportSave");
    auto *status = dialog.findChild<QLabel *>("packExportStatus");
    dialog.findChild<QComboBox *>("packExportLookup")->setCurrentIndex(1);
    QTest::mouseClick(preview, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(pending.hasPendingConnections(), 5000);
    QVERIFY(!preview->isEnabled());
    QVERIFY(close->isEnabled());
    QTest::mouseClick(close, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 3000);
    QVERIFY(dialog.isVisible());
    QVERIFY(!save->isEnabled());
    QVERIFY2(status->text().contains("取消"), qPrintable(status->text()));
    QVERIFY(!QFileInfo::exists(f.output));
    zml::packexport::setFixturePort(f.api.serverPort());
    QTest::mouseClick(preview, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 5000);
    QCOMPARE(dialog.findChild<QTreeWidget *>("packExportDownloads")->topLevelItemCount(), 1);
    QTest::mouseClick(close, Qt::LeftButton);
    QVERIFY(!dialog.isVisible());
  }
};
QTEST_MAIN(PackExportDialogTest)
#include "PackExportDialogTest.moc"
