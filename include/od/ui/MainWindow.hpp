#pragma once

#include <QMainWindow>

class QSplitter;
class QTabWidget;
class QPushButton;
class QWidget;

namespace od::ui {

// M0 skeleton of the layout in spec 5.1: sidebar | center | right panel + status bar.
class MainWindow final : public QMainWindow {
  Q_OBJECT

 public:
  explicit MainWindow(QWidget* parent = nullptr);

  [[nodiscard]] QSplitter* splitter() const noexcept { return splitter_; }
  [[nodiscard]] QTabWidget* rightPanel() const noexcept { return rightPanel_; }
  [[nodiscard]] QPushButton* killSwitchButton() const noexcept { return killSwitch_; }

 public slots:
  void toggleRightPanel();

 signals:
  void killSwitchRequested();

 private:
  QSplitter* splitter_ = nullptr;
  QWidget* sidebar_ = nullptr;
  QTabWidget* center_ = nullptr;
  QTabWidget* rightPanel_ = nullptr;
  QPushButton* killSwitch_ = nullptr;
};

}  // namespace od::ui
