#include <QAbstractTextDocumentLayout>
#include <QComboBox>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTest>
#include <QTextBlock>
#include <QTextTable>

#include "od/ui/MainWindow.hpp"
#include "od/ui/Sidebar.hpp"
#include "od/ui/agents/AgentDialogs.hpp"
#include "od/ui/chat/ChatView.hpp"
#include "od/ui/chat/Composer.hpp"
#include "od/ui/markdown/CodeTokenizer.hpp"
#include "od/ui/markdown/MarkdownRenderer.hpp"
#include "od/ui/mascot/Mascot.hpp"
#include "od/ui/theme/Theme.hpp"

#include "../../src/app/ChatModels.hpp"

using namespace od::ui;

namespace {

QImage renderMascot(int px, MascotState state, const DesignTokens& t) {
  QImage img(px, px, QImage::Format_ARGB32_Premultiplied);
  img.fill(Qt::transparent);
  QPainter p(&img);
  p.setRenderHint(QPainter::Antialiasing);
  paintMascot(p, QRectF(0, 0, px, px), basePose(state, t), t);
  return img;
}

// Mean absolute per-channel difference, 0..255.
double meanDiff(const QImage& a, const QImage& b) {
  double sum = 0;
  for (int y = 0; y < a.height(); ++y) {
    for (int x = 0; x < a.width(); ++x) {
      const QColor ca = a.pixelColor(x, y);
      const QColor cb = b.pixelColor(x, y);
      sum += std::abs(ca.red() - cb.red()) + std::abs(ca.green() - cb.green()) + std::abs(ca.blue() - cb.blue()) +
             std::abs(ca.alpha() - cb.alpha());
    }
  }
  return sum / (4.0 * a.width() * a.height());
}

int opaquePixels(const QImage& img) {
  int n = 0;
  for (int y = 0; y < img.height(); ++y) {
    for (int x = 0; x < img.width(); ++x) {
      n += img.pixelColor(x, y).alpha() > 128 ? 1 : 0;
    }
  }
  return n;
}

}  // namespace

class M2WidgetsTest : public QObject {
  Q_OBJECT

 private slots:
  // A streaming answer is rendered in segments (acceptance 7); the split must not change what is shown.
  void markdownSegmentsKeepBlocksWhole() {
    using od::ui::markdownSegments;
    const QString text = QStringLiteral(
        "# Title\n\nFirst paragraph.\n\n```cpp\nint a;\n\nint b;\n```\n\n- item\n\n  continuation\n\n"
        "    indented code\n\nLast");
    const QStringList parts = markdownSegments(text);
    QCOMPARE(parts.join(QStringLiteral("\n")), text);  // nothing lost, nothing added
    QCOMPARE(parts.size(), 5);
    QCOMPARE(parts[0], QStringLiteral("# Title\n"));
    QVERIFY(parts[2].contains(QStringLiteral("int a;\n\nint b;")));  // fenced code stays whole
    QVERIFY(parts[3].contains(QStringLiteral("continuation")));      // list continuation stays with its item
    QVERIFY(parts[3].contains(QStringLiteral("indented code")));
    QCOMPARE(parts[4], QStringLiteral("Last"));
    QCOMPARE(markdownSegments(QString()).size(), 1);
  }

  // --- Theme ---------------------------------------------------------------
  void themeContrastMeetsWcagAA() {
    for (const bool dark : {false, true}) {
      const DesignTokens t = tokensFor(dark);
      QVERIFY2(contrastRatio(t.text, t.background) >= 4.5, dark ? "dark text" : "light text");
      QVERIFY2(contrastRatio(t.text, t.surface) >= 4.5, "text on surface");
      QVERIFY2(contrastRatio(t.textMuted, t.background) >= 4.5, "muted text");
      QVERIFY2(contrastRatio(t.onAccent, t.accent) >= 4.5, "text on accent");
      QVERIFY2(contrastRatio(t.text, t.userBubble) >= 4.5, "user bubble");
      QVERIFY2(contrastRatio(t.text, t.codeBackground) >= 4.5, "code");
    }
    QCOMPARE(contrastRatio(Qt::black, Qt::white), 21.0);
  }

  void themeModeRoundTrip() {
    for (const ThemeMode m : {ThemeMode::System, ThemeMode::Light, ThemeMode::Dark}) {
      QCOMPARE(ThemeManager::modeFromString(ThemeManager::toString(m)), m);
    }
    ThemeManager tm;
    tm.setMode(ThemeMode::Light);
    QSignalSpy spy(&tm, &ThemeManager::themeChanged);
    tm.toggle();
    QVERIFY(tm.isDark());
    QCOMPARE(spy.count(), 1);
    QVERIFY(!styleSheetFor(tm.tokens()).isEmpty());
  }

  // --- Code tokenizer --------------------------------------------------------
  void tokenizerClassifiesCpp() {
    const QString code = QStringLiteral("int x = 42; // hi\nauto s = \"str\";");
    const auto tokens = markdown::tokenize(code, QStringLiteral("cpp"));
    auto kindOf = [&](const QString& word) {
      const qsizetype at = code.indexOf(word);
      for (const auto& tok : tokens) {
        if (tok.start <= at && at < tok.start + tok.length) {
          return tok.kind;
        }
      }
      return markdown::TokenKind::Plain;
    };
    QCOMPARE(kindOf(QStringLiteral("int")), markdown::TokenKind::Keyword);
    QCOMPARE(kindOf(QStringLiteral("42")), markdown::TokenKind::Number);
    QCOMPARE(kindOf(QStringLiteral("// hi")), markdown::TokenKind::Comment);
    QCOMPARE(kindOf(QStringLiteral("\"str\"")), markdown::TokenKind::String);
    QCOMPARE(kindOf(QStringLiteral("x =")), markdown::TokenKind::Plain);
  }

  void tokenizerHandlesUnknownLanguageAndUnterminatedString() {
    const auto none = markdown::tokenize(u"just text", QStringLiteral("klingon"));
    for (const auto& t : none) {
      QVERIFY(t.kind != markdown::TokenKind::Keyword);
    }
    const auto open = markdown::tokenize(u"x = \"never closed", QStringLiteral("python"));
    QVERIFY(!open.empty());
  }

  // --- Markdown ---------------------------------------------------------------
  void markdownRendersCommonBlocks() {
    const QString md = QStringLiteral(
        "# Nadpis\n\nText s **tučným** a `kódom`.\n\n- a\n- b\n\n1. x\n2. y\n\n"
        "| A | B |\n|---|---|\n| 1 | 2 |\n\n- [x] hotovo\n\n```cpp\nint main() {}\n```\n");
    const auto r = markdown::renderMarkdown(md, tokensFor(false), QFont());
    const QString plain = r.document->toPlainText();
    QVERIFY(plain.contains(QStringLiteral("Nadpis")));
    QVERIFY(plain.contains(QStringLiteral("tučným")));
    QVERIFY(plain.contains(QStringLiteral("int main()")));
    QCOMPARE(r.codeBlocks.size(), 1);
    QCOMPARE(r.codeBlocks.at(0).trimmed(), QStringLiteral("int main() {}"));
    QVERIFY(r.document->toHtml().contains(QStringLiteral("od-copy:0")));
    bool hasTable = false;
    for (QTextBlock b = r.document->begin(); b.isValid(); b = b.next()) {
      QTextCursor c(b);
      hasTable = hasTable || c.currentTable() != nullptr;
    }
    QVERIFY(hasTable);
  }

  void markdownNeverLoadsRemoteImagesOrRawHtml() {
    const QString md = QStringLiteral("![x](https://example.com/a.png)\n\n<script>alert(1)</script>\n");
    const auto r = markdown::renderMarkdown(md, tokensFor(false), QFont());
    const QString html = r.document->toHtml();
    QVERIFY(!html.contains(QStringLiteral("<img")));
    QVERIFY(html.contains(QStringLiteral("od-image:")));
    QVERIFY(!html.contains(QStringLiteral("<script")));
  }

  void markdownSurvivesGarbage() {
    const QString junk = QStringLiteral("```\n|||\n> > > *_*_`[](\n") + QString(500, QChar(u'*'));
    const auto r = markdown::renderMarkdown(junk, tokensFor(true), QFont());
    QVERIFY(r.document != nullptr);
  }

  // --- Mascot -------------------------------------------------------------------
  void mascotRendersDeterministically() {
    const DesignTokens t = tokensFor(false);
    const QImage a = renderMascot(128, MascotState::Idle, t);
    const QImage b = renderMascot(128, MascotState::Idle, t);
    QCOMPARE(a, b);
    QVERIFY(opaquePixels(a) > 128 * 128 / 8);
  }

  void mascotScalesConsistently() {
    // Snapshot with tolerance: 48 px drawn directly vs 128 px scaled down must look alike.
    for (const bool dark : {false, true}) {
      const DesignTokens t = tokensFor(dark);
      const QImage small = renderMascot(48, MascotState::Idle, t);
      const QImage big =
          renderMascot(128, MascotState::Idle, t).scaled(48, 48, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
      QVERIFY2(meanDiff(small, big) < 12.0, qPrintable(QString::number(meanDiff(small, big))));
    }
  }

  void mascotBlinksAndPausesWhenHidden() {
    MascotAnimator anim(42);
    anim.setTokens(tokensFor(false));
    bool sawClosed = false;
    for (std::int64_t ms = 0; ms < 12000; ms += 16) {
      sawClosed = sawClosed || anim.poseAt(ms).eyeOpenness < 0.2;
    }
    QVERIFY(sawClosed);

    anim.setReducedMotion(true);
    const double s1 = anim.poseAt(100).bodyScale;
    const double s2 = anim.poseAt(1700).bodyScale;
    QCOMPARE(s1, s2);

    MascotWidget w(48);
    w.show();
    QVERIFY(QTest::qWaitForWindowExposed(&w));
    QVERIFY(w.animator().isRunning());
    w.hide();
    QVERIFY(!w.animator().isRunning());
  }

  // --- Composer --------------------------------------------------------------------
  void enterSendsShiftEnterInsertsNewline() {
    Composer c;
    QSignalSpy sent(&c, &Composer::sendRequested);
    c.show();
    QVERIFY(QTest::qWaitForWindowExposed(&c));
    c.editor()->setFocus();
    QTest::keyClicks(c.editor(), QStringLiteral("ahoj"));
    QTest::keyClick(c.editor(), Qt::Key_Return, Qt::ShiftModifier);
    QTest::keyClicks(c.editor(), QStringLiteral("svet"));
    QCOMPARE(sent.count(), 0);
    QVERIFY(c.editor()->toPlainText().contains(QChar(u'\n')));
    QTest::keyClick(c.editor(), Qt::Key_Return);
    QCOMPARE(sent.count(), 1);
    QCOMPARE(sent.at(0).at(0).toString(), QStringLiteral("ahoj\nsvet"));
    QVERIFY(c.editor()->toPlainText().isEmpty());
  }

  void enterOnEmptyDoesNothingAndEscStops() {
    Composer c;
    QSignalSpy sent(&c, &Composer::sendRequested);
    QSignalSpy stop(&c, &Composer::stopRequested);
    QTest::keyClick(c.editor(), Qt::Key_Return);
    QCOMPARE(sent.count(), 0);
    QTest::keyClick(c.editor(), Qt::Key_Escape);
    QCOMPARE(stop.count(), 1);
  }

  void editingModeSubmitsEdit() {
    Composer c;
    QSignalSpy edit(&c, &Composer::editSubmitted);
    c.setEditing(QStringLiteral("m1"));
    c.setText(QStringLiteral("nový text"));
    QTest::keyClick(c.editor(), Qt::Key_Return);
    QCOMPARE(edit.count(), 1);
    QCOMPARE(edit.at(0).at(0).toString(), QStringLiteral("m1"));
    QVERIFY(c.editingMessage().isEmpty());
  }

  // --- MainWindow flows ------------------------------------------------------------------
  void ctrlNRequestsNewChat() {
    MainWindow w;
    w.show();
    QVERIFY(QTest::qWaitForWindowExposed(&w));
    QSignalSpy spy(&w, &MainWindow::newChatRequested);
    QTest::keyClick(&w, Qt::Key_N, Qt::ControlModifier);
    QCOMPARE(spy.count(), 1);
  }

  void emptyStateToggles() {
    MainWindow w;
    auto* stack = qobject_cast<QStackedWidget*>(w.emptyState()->parentWidget());
    QVERIFY(stack != nullptr);
    QCOMPARE(stack->currentWidget(), w.emptyState());
    w.showEmptyState(false);
    QVERIFY(stack->currentWidget() != w.emptyState());
  }

  void searchIsDebounced() {
    MainWindow w;
    QSignalSpy spy(w.sidebar(), &Sidebar::searchRequested);
    // QTest::keyClicks only supports ASCII, so type ASCII and finish with a non-ASCII edit.
    QTest::keyClicks(w.sidebar()->searchField(), QStringLiteral("kluc"));
    w.sidebar()->searchField()->setText(QStringLiteral("kľúč"));
    QCOMPARE(spy.count(), 0);  // nothing until the debounce fires
    QVERIFY(spy.wait(2000));   // QTRY_* trip -Wconversion on Qt 6.8
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("kľúč"));
  }

  // --- ChatModel batching ---------------------------------------------------------------
  void streamingDeltasAreCoalesced() {
    od::app::ChatModel model;
    od::app::ChatModel::Row row;
    row.message.id = "a1";
    row.message.role = od::core::chat::Role::Assistant;
    model.append(row);
    QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);
    for (int i = 0; i < 200; ++i) {
      model.appendDelta(QStringLiteral("a1"), QStringLiteral("x"));
    }
    QCOMPARE(changed.count(), 0);
    QVERIFY(changed.wait(1000));
    QCOMPARE(changed.count(), 1);
    QCOMPARE(model.data(model.index(0), od::app::ChatModel::TextRole).toString(), QString(200, QChar(u'x')));
    model.appendDelta(QStringLiteral("missing"), QStringLiteral("y"));  // ignored, no crash
  }

  // Spec 10.2: the handoff preview shows the fields, rejects invalid edits, answers once; closing means "reject".
  void handoffPreviewDialog() {
    od::core::agents::HandoffPrompt h;
    h.id = "h1";
    h.fromAgent = "orchestrator";
    h.role = "Author";
    h.goal = "write report.md";
    h.expectedOutput.doneCriteria = "report.md exists";
    h.permissions.risks = {od::core::tools::RiskClass::Read, od::core::tools::RiskClass::Write};
    auto* dialog = new od::ui::HandoffPreviewDialog(h, QString::fromStdString(h.render()));
    QSignalSpy approved(dialog, &od::ui::HandoffPreviewDialog::approvedWithEdits);
    QSignalSpy rejected(dialog, &od::ui::HandoffPreviewDialog::rejected);
    auto* perms = dialog->findChild<QLabel*>(QStringLiteral("HandoffPermissions"));
    QVERIFY(perms != nullptr);
    QVERIFY(perms->text().contains(QStringLiteral("write")));
    dialog->editor()->setPlainText(QStringLiteral("{ not json"));
    dialog->approveEdited();
    QCOMPARE(approved.count(), 0);
    auto j = h.toJson();
    j["goal"] = "write a shorter report";
    dialog->editor()->setPlainText(QString::fromStdString(j.dump()));
    dialog->approveEdited();
    QCOMPARE(approved.count(), 1);
    QCOMPARE(QString::fromStdString(approved[0][0].value<od::core::agents::HandoffPrompt>().goal),
             QStringLiteral("write a shorter report"));
    dialog->rejectHandoff();  // already answered: nothing more
    QCOMPARE(rejected.count(), 0);

    auto* second = new od::ui::HandoffPreviewDialog(h, QString::fromStdString(h.render()));
    QSignalSpy rejected2(second, &od::ui::HandoffPreviewDialog::rejected);
    second->show();
    second->close();
    QCOMPARE(rejected2.count(), 1);

    auto* ask = new od::ui::UserQuestionDialog(QStringLiteral("Which format?"),
                                               {QStringLiteral("PDF"), QStringLiteral("HTML")});
    QSignalSpy answered(ask, &od::ui::UserQuestionDialog::answered);
    ask->answerBox()->setCurrentIndex(1);
    ask->answerWith(ask->answerBox()->currentText());
    ask->answerWith(QStringLiteral("again"));
    QCOMPARE(answered.count(), 1);
    QCOMPARE(answered[0][0].toString(), QStringLiteral("HTML"));
  }
};

QTEST_MAIN(M2WidgetsTest)
#include "M2WidgetsTest.moc"
