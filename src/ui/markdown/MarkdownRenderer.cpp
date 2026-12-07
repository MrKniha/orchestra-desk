#include "od/ui/markdown/MarkdownRenderer.hpp"

#include <optional>
#include <vector>

#include <md4c.h>

#include <QTextBlock>
#include <QTextCursor>
#include <QTextFrame>
#include <QTextList>
#include <QTextTable>

#include "od/ui/markdown/CodeTokenizer.hpp"

namespace od::ui::markdown {
namespace {

class Builder {
 public:
  Builder(QTextDocument& doc, const DesignTokens& tokens, const QFont& font, QStringList& codeBlocks)
      : cursor_(&doc), tokens_(tokens), font_(font), codeBlocks_(codeBlocks) {
    QTextCharFormat base;
    base.setFont(font_);
    base.setForeground(tokens_.text);
    formats_.push_back(base);
    cursor_.setCharFormat(base);
  }

  int enterBlock(MD_BLOCKTYPE type, void* detail) {
    switch (type) {
      case MD_BLOCK_DOC:
        break;
      case MD_BLOCK_QUOTE:
        ++quoteDepth_;
        break;
      case MD_BLOCK_UL:
      case MD_BLOCK_OL: {
        QTextListFormat lf;
        lf.setStyle(type == MD_BLOCK_UL ? QTextListFormat::ListDisc : QTextListFormat::ListDecimal);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
        if (type == MD_BLOCK_OL) {
          lf.setStart(static_cast<int>(static_cast<MD_BLOCK_OL_DETAIL*>(detail)->start));
        }
#else
        (void)detail;  // QTextListFormat::setStart needs Qt 6.6; older Qt numbers from 1.
#endif
        lf.setIndent(static_cast<int>(lists_.size()) + 1);
        pendingList_ = lf;
        lists_.push_back(nullptr);
        break;
      }
      case MD_BLOCK_LI:
        newBlock();
        if (pendingList_) {
          lists_.back() = cursor_.createList(*pendingList_);
          pendingList_.reset();
        } else if (lists_.back() != nullptr) {
          lists_.back()->add(cursor_.block());
        }
        break;
      case MD_BLOCK_HR: {
        newBlock();
        QTextBlockFormat bf;
        bf.setProperty(QTextFormat::BlockTrailingHorizontalRulerWidth, QTextLength(QTextLength::PercentageLength, 100));
        cursor_.setBlockFormat(bf);
        break;
      }
      case MD_BLOCK_H: {
        newBlock();
        const auto level = static_cast<MD_BLOCK_H_DETAIL*>(detail)->level;
        QTextCharFormat f = formats_.back();
        f.setFontWeight(QFont::Bold);
        static constexpr double kScale[] = {1.0, 1.6, 1.35, 1.2, 1.1, 1.0, 0.95};
        f.setFontPointSize(font_.pointSizeF() * kScale[std::min(level, 6U)]);
        pushFormat(f);
        QTextBlockFormat bf;
        bf.setHeadingLevel(static_cast<int>(level));
        bf.setTopMargin(8);
        bf.setBottomMargin(4);
        cursor_.setBlockFormat(bf);
        break;
      }
      case MD_BLOCK_CODE: {
        newBlock();
        const auto* d = static_cast<MD_BLOCK_CODE_DETAIL*>(detail);
        codeLang_ = QString::fromUtf8(d->lang.text, static_cast<qsizetype>(d->lang.size));
        codeText_.clear();
        inCode_ = true;
        break;
      }
      case MD_BLOCK_HTML:
        newBlock();
        inHtml_ = true;
        break;
      case MD_BLOCK_P:
        if (!inListItemFirstParagraph()) {
          newBlock();
        }
        break;
      case MD_BLOCK_TABLE:
        table_.clear();
        inTable_ = true;
        break;
      case MD_BLOCK_TR:
        table_.emplace_back();
        break;
      case MD_BLOCK_TH:
      case MD_BLOCK_TD:
        table_.back().push_back({QString(), type == MD_BLOCK_TH});
        break;
      default:
        break;
    }
    return 0;
  }

  int leaveBlock(MD_BLOCKTYPE type) {
    switch (type) {
      case MD_BLOCK_QUOTE:
        --quoteDepth_;
        break;
      case MD_BLOCK_UL:
      case MD_BLOCK_OL:
        lists_.pop_back();
        pendingList_.reset();
        break;
      case MD_BLOCK_H:
        popFormat();
        break;
      case MD_BLOCK_CODE:
        inCode_ = false;
        insertCodeBlock();
        break;
      case MD_BLOCK_HTML:
        inHtml_ = false;
        break;
      case MD_BLOCK_TABLE:
        inTable_ = false;
        insertTable();
        break;
      default:
        break;
    }
    return 0;
  }

  int enterSpan(MD_SPANTYPE type, void* detail) {
    QTextCharFormat f = formats_.back();
    switch (type) {
      case MD_SPAN_EM:
        f.setFontItalic(true);
        break;
      case MD_SPAN_STRONG:
        f.setFontWeight(QFont::Bold);
        break;
      case MD_SPAN_DEL:
        f.setFontStrikeOut(true);
        break;
      case MD_SPAN_U:
        f.setFontUnderline(true);
        break;
      case MD_SPAN_CODE:
        f.setFontFamilies({QStringLiteral("monospace")});
        f.setFontFixedPitch(true);
        f.setBackground(tokens_.codeBackground);
        break;
      case MD_SPAN_A: {
        const auto* d = static_cast<MD_SPAN_A_DETAIL*>(detail);
        f.setAnchor(true);
        f.setAnchorHref(QString::fromUtf8(d->href.text, static_cast<qsizetype>(d->href.size)));
        f.setForeground(tokens_.link);
        f.setFontUnderline(true);
        break;
      }
      case MD_SPAN_IMG: {
        // Never fetch: show a placeholder; the alt text follows as the span's text.
        const auto* d = static_cast<MD_SPAN_IMG_DETAIL*>(detail);
        const QString src = QString::fromUtf8(d->src.text, static_cast<qsizetype>(d->src.size));
        QTextCharFormat ph = formats_.back();
        ph.setForeground(tokens_.textMuted);
        cursor_.insertText(QStringLiteral("🖼 "), ph);
        QTextCharFormat link = ph;
        link.setAnchor(true);
        link.setAnchorHref(kLoadImageScheme.toString() + u':' + src);
        link.setForeground(tokens_.link);
        cursor_.insertText(QObject::tr("[Load image]") + u' ', link);
        f.setForeground(tokens_.textMuted);
        f.setFontItalic(true);
        break;
      }
      default:
        break;
    }
    pushFormat(f);
    return 0;
  }

  int leaveSpan(MD_SPANTYPE /*type*/) {
    popFormat();
    return 0;
  }

  int text(MD_TEXTTYPE type, const MD_CHAR* data, MD_SIZE size) {
    QString s = QString::fromUtf8(data, static_cast<qsizetype>(size));
    switch (type) {
      case MD_TEXT_NULLCHAR:
        s = QString(QChar(0xFFFD));
        break;
      case MD_TEXT_BR:
        s = QString(QChar::LineSeparator);
        break;
      case MD_TEXT_SOFTBR:
        s = QStringLiteral(" ");
        break;
      case MD_TEXT_ENTITY:
        s = decodeEntity(s);
        break;
      default:
        break;
    }
    if (inCode_) {
      codeText_ += s;
    } else if (inTable_) {
      if (!table_.empty() && !table_.back().empty()) {
        table_.back().back().text += s;
      }
    } else {
      // HTML blocks/inline HTML are rendered verbatim as text, never interpreted.
      cursor_.insertText(s, formats_.back());
    }
    return 0;
  }

 private:
  struct Cell {
    QString text;
    bool header;
  };

  void newBlock() {
    if (first_) {
      first_ = false;
    } else {
      QTextBlockFormat bf;
      bf.setTopMargin(4);
      bf.setBottomMargin(4);
      bf.setIndent(quoteDepth_);
      cursor_.insertBlock(bf, formats_.front());
    }
    justStartedListItem_ = !lists_.empty();
  }

  bool inListItemFirstParagraph() {
    const bool r = justStartedListItem_;
    justStartedListItem_ = false;
    return r;
  }

  void pushFormat(const QTextCharFormat& f) { formats_.push_back(f); }
  void popFormat() {
    if (formats_.size() > 1) {
      formats_.pop_back();
    }
  }

  static QString decodeEntity(const QString& e) {
    if (e == u"&amp;") return QStringLiteral("&");
    if (e == u"&lt;") return QStringLiteral("<");
    if (e == u"&gt;") return QStringLiteral(">");
    if (e == u"&quot;") return QStringLiteral("\"");
    if (e == u"&apos;" || e == u"&#39;") return QStringLiteral("'");
    if (e == u"&nbsp;") return QString(QChar(0x00A0));
    if (e.startsWith(u"&#")) {
      bool ok = false;
      const bool hex = e.size() > 3 && (e[2] == u'x' || e[2] == u'X');
      const uint code = e.mid(hex ? 3 : 2, e.size() - (hex ? 4 : 3)).toUInt(&ok, hex ? 16 : 10);
      if (ok && code > 0 && code <= 0x10FFFF) {
        return QString::fromUcs4(reinterpret_cast<const char32_t*>(&code), 1);  // NOLINT
      }
    }
    return e;
  }

  void insertCodeBlock() {
    if (codeText_.endsWith(u'\n')) {
      codeText_.chop(1);
    }
    const int index = static_cast<int>(codeBlocks_.size());
    codeBlocks_.push_back(codeText_);

    // Header line: language + copy link.
    QTextCharFormat header = formats_.front();
    header.setForeground(tokens_.textMuted);
    header.setFontPointSize(font_.pointSizeF() * 0.85);
    cursor_.insertText(codeLang_.isEmpty() ? QStringLiteral("code") : codeLang_, header);
    cursor_.insertText(QStringLiteral("  "), header);
    QTextCharFormat copy = header;
    copy.setAnchor(true);
    copy.setAnchorHref(kCopyScheme.toString() + u':' + QString::number(index));
    copy.setForeground(tokens_.link);
    cursor_.insertText(QObject::tr("Copy"), copy);

    QTextFrameFormat ff;
    ff.setBackground(tokens_.codeBackground);
    ff.setPadding(8);
    ff.setBorder(0);
    ff.setTopMargin(2);
    ff.setBottomMargin(6);
    cursor_.insertFrame(ff);

    QTextCharFormat mono = formats_.front();
    QFont monoFont(QStringLiteral("monospace"));
    monoFont.setStyleHint(QFont::Monospace);
    monoFont.setPointSizeF(font_.pointSizeF() * 0.92);
    mono.setFont(monoFont);
    mono.setFontFixedPitch(true);

    const auto toks = tokenize(codeText_, codeLang_);
    qsizetype pos = 0;
    auto put = [&](qsizetype from, qsizetype to, const QTextCharFormat& f) {
      if (to > from) {
        cursor_.insertText(codeText_.mid(from, to - from), f);
      }
    };
    for (const auto& t : toks) {
      put(pos, t.start, mono);
      QTextCharFormat f = mono;
      switch (t.kind) {
        case TokenKind::Keyword:
          f.setForeground(tokens_.accent);
          f.setFontWeight(QFont::DemiBold);
          break;
        case TokenKind::String:
          f.setForeground(tokens_.success);
          break;
        case TokenKind::Comment:
          f.setForeground(tokens_.textMuted);
          f.setFontItalic(true);
          break;
        case TokenKind::Number:
          f.setForeground(tokens_.warning);
          break;
        case TokenKind::Plain:
          break;
      }
      put(t.start, t.start + t.length, f);
      pos = t.start + t.length;
    }
    put(pos, codeText_.size(), mono);
    cursor_.movePosition(QTextCursor::End);
  }

  void insertTable() {
    if (table_.empty()) {
      return;
    }
    int cols = 0;
    for (const auto& row : table_) {
      cols = std::max(cols, static_cast<int>(row.size()));
    }
    QTextTableFormat tf;
    tf.setBorder(1);
    tf.setBorderBrush(tokens_.border);
    tf.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
    tf.setCellPadding(4);
    tf.setCellSpacing(0);
    QTextTable* t = cursor_.insertTable(static_cast<int>(table_.size()), cols, tf);
    for (int r = 0; r < static_cast<int>(table_.size()); ++r) {
      for (int c = 0; c < static_cast<int>(table_[static_cast<std::size_t>(r)].size()); ++c) {
        const auto& cell = table_[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)];
        QTextCharFormat f = formats_.front();
        if (cell.header) {
          f.setFontWeight(QFont::Bold);
        }
        t->cellAt(r, c).firstCursorPosition().insertText(cell.text, f);
      }
    }
    cursor_.movePosition(QTextCursor::End);
  }

  QTextCursor cursor_;
  const DesignTokens& tokens_;
  QFont font_;
  QStringList& codeBlocks_;
  std::vector<QTextCharFormat> formats_;
  std::vector<QTextList*> lists_;
  std::optional<QTextListFormat> pendingList_;
  std::vector<std::vector<Cell>> table_;
  QString codeLang_;
  QString codeText_;
  int quoteDepth_ = 0;
  bool first_ = true;
  bool inCode_ = false;
  bool inHtml_ = false;
  bool inTable_ = false;
  bool justStartedListItem_ = false;
};

}  // namespace

RenderedMarkdown renderMarkdown(const QString& markdown, const DesignTokens& tokens, const QFont& baseFont) {
  RenderedMarkdown out;
  out.document = std::make_unique<QTextDocument>();
  out.document->setDefaultFont(baseFont);
  out.document->setDocumentMargin(2);
  Builder builder(*out.document, tokens, baseFont, out.codeBlocks);

  MD_PARSER parser{};
  parser.abi_version = 0;
  parser.flags = MD_DIALECT_GITHUB | MD_FLAG_NOHTML;  // never treat HTML as markup
  parser.enter_block = [](MD_BLOCKTYPE t, void* d, void* u) { return static_cast<Builder*>(u)->enterBlock(t, d); };
  parser.leave_block = [](MD_BLOCKTYPE t, void*, void* u) { return static_cast<Builder*>(u)->leaveBlock(t); };
  parser.enter_span = [](MD_SPANTYPE t, void* d, void* u) { return static_cast<Builder*>(u)->enterSpan(t, d); };
  parser.leave_span = [](MD_SPANTYPE t, void*, void* u) { return static_cast<Builder*>(u)->leaveSpan(t); };
  parser.text = [](MD_TEXTTYPE t, const MD_CHAR* s, MD_SIZE n, void* u) {
    return static_cast<Builder*>(u)->text(t, s, n);
  };

  const QByteArray utf8 = markdown.toUtf8();
  md_parse(utf8.constData(), static_cast<MD_SIZE>(utf8.size()), &parser, &builder);
  return out;
}

}  // namespace od::ui::markdown
