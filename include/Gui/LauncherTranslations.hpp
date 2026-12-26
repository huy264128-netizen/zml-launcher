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
  QTranslator qt;
  QTranslator launcher;
};
