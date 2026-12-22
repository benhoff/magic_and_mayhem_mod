#pragma once

#include <QString>
#include <string>

namespace mnm::shell::campaign_detail {

inline std::string toLowerAscii(std::string s) {
  for (char &c : s) {
    if (c >= 'A' && c <= 'Z')
      c = char(c - 'A' + 'a');
  }
  return s;
}

inline QString sanitizeSaveId(const QString &rawName) {
  QString base = rawName.trimmed();
  if (base.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive))
    base.chop(5);
  QString out;
  out.reserve(base.size());
  for (const QChar ch : base) {
    if (ch.isLetterOrNumber() || ch == QLatin1Char('-') || ch == QLatin1Char('_'))
      out.append(ch);
    else if (ch == QLatin1Char(' '))
      out.append(QLatin1Char('_'));
  }
  while (out.startsWith(QLatin1Char('_')) || out.startsWith(QLatin1Char('-')))
    out.remove(0, 1);
  if (out.size() > 48)
    out.truncate(48);
  return out;
}

} // namespace mnm::shell::campaign_detail
