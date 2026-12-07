#include <QPushButton>
#include <QSignalSpy>
#include <QSplitter>
#include <QTabWidget>
#include <QTest>

#include "od/ui/MainWindow.hpp"

class MainWindowTest : public QObject {
  Q_OBJECT

 private slots:
  void hasThreePanes() {
    od::ui::MainWindow w;
    QCOMPARE(w.splitter()->count(), 3);
    QCOMPARE(w.rightPanel()->count(), 4);
  }

  void ctrlPeriodTogglesRightPanel() {
    od::ui::MainWindow w;
    w.show();
    QVERIFY(QTest::qWaitForWindowExposed(&w));
    QVERIFY(w.rightPanel()->isVisible());
    QTest::keyClick(&w, Qt::Key_Period, Qt::ControlModifier);
    QVERIFY(!w.rightPanel()->isVisible());
    QTest::keyClick(&w, Qt::Key_Period, Qt::ControlModifier);
    QVERIFY(w.rightPanel()->isVisible());
  }

  void killSwitchEmits() {
    od::ui::MainWindow w;
    QSignalSpy spy(&w, &od::ui::MainWindow::killSwitchRequested);
    QTest::mouseClick(w.killSwitchButton(), Qt::LeftButton);
    QCOMPARE(spy.count(), 1);
    QVERIFY(!w.killSwitchButton()->accessibleName().isEmpty());
  }
};

QTEST_MAIN(MainWindowTest)
#include "MainWindowTest.moc"
