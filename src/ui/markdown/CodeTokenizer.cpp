#include "od/ui/markdown/CodeTokenizer.hpp"

#include <QSet>

namespace od::ui::markdown {
namespace {

struct LangRules {
  QSet<QString> keywords;
  bool hashComments = false;  // # ...
  bool slashComments = true;  // // ... and /* ... */
  bool dashComments = false;  // -- ...
};

QSet<QString> words(std::initializer_list<const char*> list) {
  QSet<QString> s;
  for (const char* w : list) {
    s.insert(QString::fromLatin1(w));
  }
  return s;
}

LangRules rulesFor(const QString& rawLang) {
  const QString lang = rawLang.toLower();
  LangRules r;
  if (lang == u"c" || lang == u"cpp" || lang == u"c++" || lang == u"h" || lang == u"hpp" || lang == u"cc") {
    r.keywords =
        words({"auto",     "bool",    "break",    "case",     "catch",     "char",   "class",  "const",     "constexpr",
               "continue", "default", "delete",   "do",       "double",    "else",   "enum",   "explicit",  "false",
               "float",    "for",     "if",       "include",  "inline",    "int",    "long",   "namespace", "new",
               "noexcept", "nullptr", "override", "private",  "protected", "public", "return", "short",     "sizeof",
               "static",   "struct",  "switch",   "template", "this",      "throw",  "true",   "try",       "typename",
               "unsigned", "using",   "virtual",  "void",     "while"});
  } else if (lang == u"python" || lang == u"py") {
    r.slashComments = false;
    r.hashComments = true;
    r.keywords = words({"and",    "as",   "assert", "async",  "await", "break",   "class", "continue", "def",
                        "del",    "elif", "else",   "except", "False", "finally", "for",   "from",     "if",
                        "import", "in",   "is",     "lambda", "None",  "not",     "or",    "pass",     "raise",
                        "return", "True", "try",    "while",  "with",  "yield"});
  } else if (lang == u"js" || lang == u"javascript" || lang == u"ts" || lang == u"typescript") {
    r.keywords = words({"async",    "await",  "break",  "case",      "catch",      "class", "const",   "continue",
                        "default",  "delete", "else",   "export",    "extends",    "false", "finally", "for",
                        "function", "if",     "import", "in",        "instanceof", "let",   "new",     "null",
                        "return",   "switch", "this",   "throw",     "true",       "try",   "typeof",  "undefined",
                        "var",      "while",  "yield",  "interface", "type"});
  } else if (lang == u"json") {
    r.slashComments = false;
    r.keywords = words({"true", "false", "null"});
  } else if (lang == u"bash" || lang == u"sh" || lang == u"shell" || lang == u"zsh" || lang == u"console") {
    r.slashComments = false;
    r.hashComments = true;
    r.keywords = words({"if", "then", "else", "elif", "fi", "for", "in", "do", "done", "while", "case", "esac",
                        "function", "return", "export", "local", "echo", "cd", "sudo"});
  } else if (lang == u"sql") {
    r.slashComments = false;
    r.dashComments = true;
    r.keywords =
        words({"SELECT", "FROM",   "WHERE",  "INSERT", "INTO",    "VALUES", "UPDATE", "SET",  "DELETE", "CREATE",
               "TABLE",  "INDEX",  "JOIN",   "LEFT",   "ON",      "AND",    "OR",     "NOT",  "NULL",   "ORDER",
               "BY",     "GROUP",  "LIMIT",  "AS",     "PRIMARY", "KEY",    "select", "from", "where",  "insert",
               "into",   "values", "update", "set",    "delete",  "create", "table",  "join", "on",     "and",
               "or",     "not",    "null",   "order",  "by",      "group",  "limit",  "as"});
  } else if (lang == u"rust" || lang == u"rs" || lang == u"go" || lang == u"java" || lang == u"kotlin" ||
             lang == u"cs" || lang == u"csharp") {
    r.keywords =
        words({"fn",     "let",     "mut",    "pub",    "impl",  "struct", "enum",  "match", "use",     "mod",
               "func",   "package", "import", "return", "if",    "else",   "for",   "while", "class",   "interface",
               "public", "private", "static", "void",   "new",   "true",   "false", "null",  "nil",     "var",
               "val",    "const",   "type",   "go",     "defer", "switch", "case",  "break", "continue"});
  } else if (lang == u"yaml" || lang == u"yml" || lang == u"toml" || lang == u"ini") {
    r.slashComments = false;
    r.hashComments = true;
    r.keywords = words({"true", "false", "null", "yes", "no"});
  }
  return r;
}

bool isIdentStart(QChar c) {
  return c.isLetter() || c == u'_';
}
bool isIdent(QChar c) {
  return c.isLetterOrNumber() || c == u'_';
}

}  // namespace

std::vector<CodeToken> tokenize(QStringView code, const QString& language) {
  const LangRules rules = rulesFor(language);
  std::vector<CodeToken> out;
  const qsizetype n = code.size();
  qsizetype i = 0;
  auto push = [&](qsizetype start, qsizetype end, TokenKind kind) {
    if (end > start) {
      out.push_back({start, end - start, kind});
    }
  };
  auto lineEnd = [&](qsizetype from) {
    const auto nl = code.indexOf(u'\n', from);
    return nl < 0 ? n : nl;
  };

  while (i < n) {
    const QChar c = code[i];
    const QChar next = i + 1 < n ? code[i + 1] : QChar();
    if (rules.slashComments && c == u'/' && next == u'/') {
      const auto e = lineEnd(i);
      push(i, e, TokenKind::Comment);
      i = e;
    } else if (rules.slashComments && c == u'/' && next == u'*') {
      const auto close = code.indexOf(u"*/", i + 2);
      const auto e = close < 0 ? n : close + 2;
      push(i, e, TokenKind::Comment);
      i = e;
    } else if ((rules.hashComments && c == u'#') || (rules.dashComments && c == u'-' && next == u'-')) {
      const auto e = lineEnd(i);
      push(i, e, TokenKind::Comment);
      i = e;
    } else if (c == u'"' || c == u'\'' || c == u'`') {
      qsizetype j = i + 1;
      while (j < n && code[j] != c && code[j] != u'\n') {
        j += code[j] == u'\\' ? 2 : 1;
      }
      const auto e = std::min(n, j + 1);
      push(i, e, TokenKind::String);
      i = e;
    } else if (c.isDigit()) {
      qsizetype j = i + 1;
      while (j < n && (code[j].isLetterOrNumber() || code[j] == u'.' || code[j] == u'_')) {
        ++j;
      }
      push(i, j, TokenKind::Number);
      i = j;
    } else if (isIdentStart(c)) {
      qsizetype j = i + 1;
      while (j < n && isIdent(code[j])) {
        ++j;
      }
      const bool kw = rules.keywords.contains(code.mid(i, j - i).toString());
      push(i, j, kw ? TokenKind::Keyword : TokenKind::Plain);
      i = j;
    } else {
      ++i;  // punctuation/whitespace: left unformatted
    }
  }
  return out;
}

}  // namespace od::ui::markdown
