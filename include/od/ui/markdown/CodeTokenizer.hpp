#pragma once

#include <vector>

#include <QString>
#include <QStringView>

namespace od::ui::markdown {

enum class TokenKind { Plain, Keyword, String, Comment, Number };

struct CodeToken {
  qsizetype start;
  qsizetype length;
  TokenKind kind;
};

// Small, dependency-free tokenizer for code block highlighting (spec 5.3.2). Not a parser:
// it recognises comments, strings, numbers and a per-language keyword list. Unknown
// languages get strings/numbers/comments with C-like and shell-like rules.
[[nodiscard]] std::vector<CodeToken> tokenize(QStringView code, const QString& language);

}  // namespace od::ui::markdown
