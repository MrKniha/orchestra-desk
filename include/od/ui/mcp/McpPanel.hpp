#pragma once

#include <optional>

#include <QDialog>
#include <QStringList>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

namespace od::ui {

// One configured MCP server as the panel shows it (spec 8.3). Secrets are never part of it.
struct McpServerRow {
  QString name;
  QString transport;
  QString state;  // disconnected | connecting | connected | error
  QString error;
  QString command;  // exact command line or URL
  bool trusted = false;
  bool enabled = true;
  int tools = 0;
  int resources = 0;
  int prompts = 0;
  QStringList changedTools;  // tool descriptions changed since approval
};

struct McpLogRow {
  qint64 timeMs = 0;
  bool outgoing = false;
  QString kind;
  QString method;
  QString text;
  std::optional<qint64> latencyMs;
};

// What the "Add MCP server" dialog returns.
struct McpServerDraft {
  QString name;
  QString transport = QStringLiteral("stdio");
  QString command;  // program
  QStringList args;
  QString url;
  bool trusted = false;
};

// Asks for a server and shows exactly what will run (or which URL is contacted) before it is added.
class McpServerDialog final : public QDialog {
  Q_OBJECT

 public:
  explicit McpServerDialog(QWidget* parent = nullptr);
  [[nodiscard]] McpServerDraft draft() const;
  void setDraft(const McpServerDraft& d);
  [[nodiscard]] QLabel* warning() const noexcept { return warning_; }
  [[nodiscard]] QPushButton* addButton() const noexcept { return add_; }
  // Splits a command line into program and arguments; double quotes group words.
  [[nodiscard]] static QStringList splitCommand(const QString& line);

 private:
  void update();

  QLineEdit* name_ = nullptr;
  QComboBox* transport_ = nullptr;
  QLineEdit* target_ = nullptr;
  QCheckBox* trusted_ = nullptr;
  QLabel* warning_ = nullptr;
  QPushButton* add_ = nullptr;
};

// The MCP tab: servers (state, trust, counts, command), change warnings, and the JSON-RPC log with a method filter.
class McpPanel final : public QWidget {
  Q_OBJECT

 public:
  explicit McpPanel(QWidget* parent = nullptr);

  void setServers(const QList<McpServerRow>& servers);
  void setLog(const QString& server, const QList<McpLogRow>& rows);
  [[nodiscard]] QString selectedServer() const;
  [[nodiscard]] QString logServer() const;

  [[nodiscard]] QTableWidget* serverTable() const noexcept { return servers_; }
  [[nodiscard]] QTableWidget* logTable() const noexcept { return log_; }
  [[nodiscard]] QLineEdit* methodFilter() const noexcept { return filter_; }
  [[nodiscard]] QLabel* changeWarning() const noexcept { return changed_; }
  [[nodiscard]] QPushButton* approveButton() const noexcept { return approve_; }
  [[nodiscard]] QString selectedLogJson() const;

 signals:
  void addRequested(const od::ui::McpServerDraft& draft);
  void importRequested(const QString& file);
  void reconnectRequested(const QString& server);
  void disconnectRequested(const QString& server);
  void removeRequested(const QString& server);
  void approveRequested(const QString& server);
  void logServerChanged(const QString& server);

 private:
  void applyFilter();
  void selectionChanged();

  QTableWidget* servers_ = nullptr;
  QLabel* changed_ = nullptr;
  QPushButton* approve_ = nullptr;
  QPushButton* reconnect_ = nullptr;
  QPushButton* disconnect_ = nullptr;
  QPushButton* remove_ = nullptr;
  QComboBox* logServer_ = nullptr;
  QLineEdit* filter_ = nullptr;
  QTableWidget* log_ = nullptr;
  QList<McpServerRow> rows_;
};

}  // namespace od::ui
