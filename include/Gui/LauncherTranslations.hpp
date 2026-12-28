#pragma once

#include <QCoreApplication>
#include <QLibraryInfo>
#include <QLocale>
#include <QTranslator>

// 保持翻译器存活到所有页面销毁。语言偏好在下次启动时应用。
class LauncherTranslations {
public:
  void install(const QString &language, const QLocale &system = QLocale::system()) {
    const bool english = language == "en" ||
                         (language == "system" && system.language() == QLocale::English);
    if (english && launcher.load(":/i18n/zml_en.qm")) {
      QCoreApplication::installTranslator(&launcher);
    } else if (qt.load("qtbase_zh_CN", QLibraryInfo::path(QLibraryInfo::TranslationsPath))) {
      QCoreApplication::installTranslator(&qt);
    }
  }

private:
  // 部分 Qt 版本的控件增加了快捷键，但 qtbase 中文包仍沿用原标签。
  // 优先使用完整匹配的译文，只为这两个旧标签补回助记键。
  class ChineseQtTranslator final : public QTranslator {
  public:
    QString translate(const char *context, const char *source, const char *comment,
                      int n) const override {
      auto text = QTranslator::translate(context, source, comment, n);
      if (!text.isNull() || qstrcmp(context, "QFileDialog") != 0)
        return text;
      const bool lookIn = qstrcmp(source, "&Look in:") == 0;
      if (!lookIn && qstrcmp(source, "Files of &type:") != 0)
        return text;

      text = QTranslator::translate(context, lookIn ? "Look in:" : "Files of type:", comment, n);
      if (text.isEmpty() || text.contains(u'&'))
        return text;
      const auto end = text.endsWith(u'：') || text.endsWith(u':') ? text.size() - 1 : text.size();
      text.insert(end, lookIn ? QStringLiteral("(&L)") : QStringLiteral("(&T)"));
      return text;
    }
  };

  ChineseQtTranslator qt;
  QTranslator launcher;
};
