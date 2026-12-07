#include "od/core/chat/Chat.hpp"

#include <QDate>
#include <QDateTime>
#include <QString>

namespace od::core::chat {

std::string_view toString(Role role) noexcept {
  switch (role) {
    case Role::User:
      return "user";
    case Role::Assistant:
      return "assistant";
    case Role::System:
      return "system";
    case Role::Tool:
      return "tool";
  }
  return "user";
}

std::optional<Role> roleFromString(std::string_view text) noexcept {
  for (const Role r : {Role::User, Role::Assistant, Role::System, Role::Tool}) {
    if (toString(r) == text) {
      return r;
    }
  }
  return std::nullopt;
}

TimeGroup timeGroupFor(const ConversationSummary& c, std::int64_t nowUs) {
  if (c.pinned) {
    return TimeGroup::Pinned;
  }
  const QDate today = QDateTime::fromMSecsSinceEpoch(nowUs / 1000).date();
  const QDate day = QDateTime::fromMSecsSinceEpoch(c.updatedUs / 1000).date();
  const auto age = day.daysTo(today);
  if (age <= 0) {
    return TimeGroup::Today;
  }
  if (age == 1) {
    return TimeGroup::Yesterday;
  }
  return age < 7 ? TimeGroup::Last7Days : TimeGroup::Older;
}

std::string titleFromFirstMessage(std::string_view text) {
  QString line = QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size())).trimmed();
  if (const auto nl = line.indexOf(QLatin1Char('\n')); nl >= 0) {
    line = line.left(nl).trimmed();
  }
  line = line.simplified();
  constexpr qsizetype kMax = 60;
  if (line.size() > kMax) {
    line = line.left(kMax - 1).trimmed() + QChar(0x2026);  // …
  }
  return line.isEmpty() ? std::string("Nový chat") : line.toStdString();
}

std::string toFtsQuery(std::string_view userInput) {
  const QString input = QString::fromUtf8(userInput.data(), static_cast<qsizetype>(userInput.size()));
  std::string out;
  QString word;
  auto flush = [&] {
    if (word.isEmpty()) {
      return;
    }
    if (!out.empty()) {
      out += ' ';
    }
    // Only letters/digits reach here, so quoting cannot be broken out of.
    out += '"' + word.toStdString() + "\"*";
    word.clear();
  };
  for (const QChar ch : input) {
    if (ch.isLetterOrNumber()) {
      word += ch;
    } else {
      flush();
    }
  }
  flush();
  return out;
}

}  // namespace od::core::chat
