// Fuzz target: the Markdown renderer (md4c -> QTextDocument, spec 5.3.2, 13.7). Invariants: never crashes, always
// yields a document, and never turns input into a loadable resource: images stay placeholders.
#include <cstddef>
#include <cstdint>
#include <cstdlib>

#include <QGuiApplication>
#include <QTextBlock>

#include "od/ui/markdown/MarkdownRenderer.hpp"

extern "C" int LLVMFuzzerInitialize(int* argc, char*** argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  static QGuiApplication app(*argc, *argv);
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const QString text = QString::fromUtf8(reinterpret_cast<const char*>(data), static_cast<qsizetype>(size));
  static const auto tokens = od::ui::tokensFor(false);
  static const QFont font;
  const auto r = od::ui::markdown::renderMarkdown(text, tokens, font);
  if (!r.document) std::abort();
  for (auto block = r.document->begin(); block.isValid(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      if (it.fragment().charFormat().isImageFormat()) std::abort();  // images are never embedded
    }
  }
  return 0;
}
