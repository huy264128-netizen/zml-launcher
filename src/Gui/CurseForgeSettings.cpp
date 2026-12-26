#include "Gui/CurseForgeSettings.hpp"
#include "ModSource/CurseForgeSource.hpp"
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>
#include <utility>

namespace {
struct KeyObserver {
  QPointer<QObject> receiver;
  std::function<void()> callback;
};

QList<KeyObserver> &keyObservers() {
  static QList<KeyObserver> observers;
  return observers;
}

void notifyExternalKeyChanged() {
  auto &observers = keyObservers();
  observers.removeIf([](const KeyObserver &item) {
    return !item.receiver || !item.callback;
  });
  const auto snapshot = observers;
  for (const auto &item : snapshot) {
    if (item.receiver && item.callback)
      item.callback();
  }
}
} // namespace

void onExternalCurseForgeKeyChanged(QObject *receiver,
                                    std::function<void()> callback) {
  if (!receiver || !callback)
    return;
  auto &observers = keyObservers();
  observers.removeIf([](const KeyObserver &item) {
    return !item.receiver || !item.callback;
  });
  observers.append({receiver, std::move(callback)});
}

void configureCurseForge(QWidget *parent) {
  QDialog dialog(parent);
  dialog.setObjectName("curseForgeSettings");
  dialog.setWindowTitle(QObject::tr("CurseForge 设置"));
  dialog.resize(460, 200);
  auto *layout = new QVBoxLayout(&dialog);
  auto *prompt = new QLabel(
      QObject::tr("输入获授权的 CurseForge API "
                  "Key。密钥仅在本次启动有效，只发送给 api.curseforge.com。"
                  "请勿输入账号密码或其他应用的密钥。<br><a "
                  "href=\"https://docs.curseforge.com/rest-api/"
                  "\">查看官方第三方服务申请说明</a>"),
      &dialog);
  prompt->setOpenExternalLinks(true);
  prompt->setWordWrap(true);
  layout->addWidget(prompt);
  auto *input = new QLineEdit(&dialog);
  input->setObjectName("curseForgeSessionKey");
  input->setAccessibleName(QObject::tr("CurseForge API Key"));
  input->setEchoMode(QLineEdit::Password);
  input->setPlaceholderText(CurseForgeSource::configured()
                                ? QObject::tr("本次已设置，输入新密钥可更换")
                                : QObject::tr("本次会话的 API Key"));
  layout->addWidget(input);
  auto *status = new QLabel(&dialog);
  layout->addWidget(status);
  auto *buttons = new QDialogButtonBox(
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  auto *clear =
      buttons->addButton(QObject::tr("清除密钥"), QDialogButtonBox::ResetRole);
  clear->setEnabled(CurseForgeSource::configured());
  layout->addWidget(buttons);
  QObject::connect(clear, &QPushButton::clicked, &dialog, [&] {
    if (CurseForgeSource::setSessionKey({})) {
      notifyExternalKeyChanged();
      dialog.accept();
    }
  });
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog,
                   &QDialog::reject);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
    const auto key = input->text().trimmed().toUtf8();
    if (key.isEmpty() || !CurseForgeSource::setSessionKey(key)) {
      status->setText(
          QObject::tr("请输入有效的 API Key，不能包含空格或换行。"));
      return;
    }
    notifyExternalKeyChanged();
    dialog.accept();
  });
  dialog.exec();
}
