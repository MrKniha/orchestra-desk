#pragma once

#include <memory>

#include <QString>
#include <QStringList>
#include <QTextDocument>

#include "od/ui/theme/Theme.hpp"

namespace od::ui::markdown {

// Anchor schemes the chat view handles itself. External URLs are only ever opened on click.
inline constexpr QStringView kCopyScheme = u"od-copy";        // od-copy:<code block index>
inline constexpr QStringView kLoadImageScheme = u"od-image";  // od-image:<url> (user opt-in, spec 5.3.5)

struct RenderedMarkdown {
  std::unique_ptr<QTextDocument> document;
  QStringList codeBlocks;  // raw code, indexed by od-copy:<n>
};

// md4c -> QTextDocument (spec 3.1, 5.3.2). Never loads external resources: images become a
// placeholder with a "load" link, raw HTML is shown as text. Code blocks get syntax colors.
[[nodiscard]] RenderedMarkdown renderMarkdown(const QString& markdown, const DesignTokens& tokens,
                                              const QFont& baseFont);

}  // namespace od::ui::markdown
