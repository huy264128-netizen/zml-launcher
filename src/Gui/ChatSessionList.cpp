#include "Gui/ChatSessionList.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTextEdit>
#include <QVBoxLayout>

using namespace zml::agent;

namespace {
bool confirmChange(QWidget *parent, const QString &title,
                   const QString &message, const QString &action) {
  QMessageBox box(QMessageBox::Question, title, message,
                  QMessageBox::Yes | QMessageBox::No, parent);
  box.setTextFormat(Qt::PlainText);
  box.button(QMessageBox::Yes)->setText(action);
  box.button(QMessageBox::No)->setText(ChatSessionList::tr("取消"));
  box.setDefaultButton(QMessageBox::No);
  return box.exec() == QMessageBox::Yes;
}
} // namespace

ChatSessionList::ChatSessionList(ChatSessions &sessions, ChatModelRef model,
                                 QWidget *parent)
    : QDialog(parent), sessions(sessions), model(model) {
  setObjectName("chatSessionList");
  setWindowTitle(tr("本地会话"));
  resize(790, 570);
  auto *column = new QVBoxLayout(this);
  auto *searchRow = new QHBoxLayout;
  filter = new QLineEdit(this);
  filter->setObjectName("chatSessionSearch");
  filter->setAccessibleName(tr("搜索会话"));
  filter->setPlaceholderText(tr("查找标题、实例、模型或对话内容"));
  filter->setClearButtonEnabled(true);
  auto *create = new QPushButton(tr("新对话"), this);
  create->setObjectName("chatSessionNew");
  searchRow->addWidget(filter, 1);
  searchRow->addWidget(create);
  column->addLayout(searchRow);

  auto *panes = new QSplitter(this);
  panes->setChildrenCollapsible(false);
  list = new QListWidget(panes);
  list->setObjectName("chatSessionRows");
  list->setAccessibleName(tr("按最近更新排序的会话"));
  list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  list->setTextElideMode(Qt::ElideRight);
  list->setMinimumWidth(150);
  auto *detail = new QWidget(panes);
  auto *right = new QVBoxLayout(detail);
  right->setContentsMargins(0, 0, 0, 0);
  auto *heading = new QHBoxLayout;
  title = new QLineEdit(detail);
  title->setObjectName("chatSessionTitle");
  title->setAccessibleName(tr("会话标题"));
  title->setPlaceholderText(tr("会话标题"));
  title->setMaxLength(80);
  rename = new QPushButton(tr("重命名"), detail);
  rename->setObjectName("chatSessionRename");
  heading->addWidget(title, 1);
  heading->addWidget(rename);
  right->addLayout(heading);
  contents = new QTextEdit(detail);
  contents->setObjectName("chatSessionPreview");
  contents->setAccessibleName(tr("仅本机查看的会话记录"));
  contents->setReadOnly(true);
  contents->setAcceptRichText(false);
  right->addWidget(contents);
  panes->setSizes({285, 490});
  column->addWidget(panes, 1);

  auto *policy = new QHBoxLayout;
  retention = new QComboBox(this);
  retention->setObjectName("chatSessionRetention");
  retention->setAccessibleName(tr("本地会话保留时间"));
  retention->addItem(tr("关闭启动器后清除"), 0);
  for (const int days : {7, 30, 90})
    retention->addItem(tr("本地保留 %1 天").arg(days), days);
  retention->setCurrentIndex(retention->findData(sessions.retention().days));
  retention->setEnabled(sessions.hasProfile());
  drafts = new QCheckBox(tr("同时保存未发送的草稿"), this);
  drafts->setObjectName("chatSessionDrafts");
  drafts->setChecked(sessions.retention().drafts);
  save = new QPushButton(tr("应用设置…"), this);
  save->setObjectName("chatSessionApply");
  policy->addWidget(retention);
  policy->addWidget(drafts);
  policy->addStretch();
  policy->addWidget(save);
  column->addLayout(policy);

  auto *hint = new QLabel(
      tr("打开会话不会把旧消息发给模型，不会恢复授权或继续未完成的操作。保存在"
         "本机的文件未加密。"
         "启动器会省略疑似凭据、日志和部分工具回复，请勿输入敏感信息。\n保留时"
         "间从最后一次更新算起。"
         "最多保留最近 100 个会话，每个会话最多保留最近 100 轮问答。"),
      this);
  hint->setWordWrap(true);
  column->addWidget(hint);
  status = new QLabel(this);
  status->setObjectName("chatSessionStatus");
  status->setTextFormat(Qt::PlainText);
  status->setWordWrap(true);
  check({});
  column->addWidget(status);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
  buttons->button(QDialogButtonBox::Close)->setText(tr("关闭"));
  remove =
      buttons->addButton(tr("删除会话…"), QDialogButtonBox::DestructiveRole);
  remove->setObjectName("chatSessionDelete");
  choose = buttons->addButton(tr("打开会话"), QDialogButtonBox::ActionRole);
  choose->setObjectName("chatSessionOpen");
  column->addWidget(buttons);
  for (auto *button : findChildren<QPushButton *>())
    button->setAutoDefault(false);

  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  connect(filter, &QLineEdit::textChanged, this,
          [this] { refresh(highlighted()); });
  connect(list, &QListWidget::currentRowChanged, this,
          &ChatSessionList::preview);
  connect(list, &QListWidget::itemActivated, this, [this] {
    if (choose->isEnabled())
      activate(highlighted());
  });
  connect(create, &QPushButton::clicked, this, [this] { activate({}); });
  connect(choose, &QPushButton::clicked, this,
          [this] { activate(highlighted()); });
  connect(remove, &QPushButton::clicked, this,
          &ChatSessionList::removeSelected);
  connect(rename, &QPushButton::clicked, this, [this] {
    const auto id = highlighted();
    if (check(this->sessions.rename(id, title->text(), this->model)))
      refresh(id);
  });
  connect(retention, &QComboBox::currentIndexChanged, this,
          &ChatSessionList::updatePolicy);
  connect(drafts, &QCheckBox::toggled, this, &ChatSessionList::updatePolicy);
  connect(save, &QPushButton::clicked, this, &ChatSessionList::applyPolicy);
  updatePolicy();
  refresh(sessions.selectedId());
}

QString ChatSessionList::questionText(const ChatTurn &turn) {
  return turn.question.isEmpty() ? tr("〔内容已省略〕") : turn.question;
}

QString ChatSessionList::answerText(const ChatTurn &turn) {
  if (turn.interrupted)
    return tr("〔回复已中断。如已提交操作，请先核对结果。〕");
  return turn.answer.isEmpty() ? tr("〔因隐私或长度限制已省略〕") : turn.answer;
}

QString ChatSessionList::transcript(const ChatSession &session) {
  QStringList lines;
  for (const auto &turn : session.turns)
    lines << tr("你") << questionText(turn) << QString{} << tr("助手")
          << answerText(turn) << QString{};
  return lines.join('\n');
}

QUuid ChatSessionList::highlighted() const {
  const auto *row = list->currentItem();
  return row ? row->data(Qt::UserRole).toUuid() : QUuid{};
}

void ChatSessionList::refresh(QUuid preferred) {
  const QSignalBlocker blocker(list);
  list->clear();
  list->ensurePolished();
  const QLocale locale;
  for (auto id : sessions.search(filter->text())) {
    const auto &s = *sessions.find(id);
    QString name = s.title.isEmpty() ? tr("未命名会话") : s.title;
    if (!s.draft.isEmpty())
      name.prepend(tr("草稿 · "));
    if (!s.turns.isEmpty() && s.turns.last().interrupted)
      name.prepend(tr("已中断 · "));
    if (id == sessions.selectedId())
      name.prepend(tr("当前 · "));
    const auto instance = s.scope.instanceKey.isEmpty()
                              ? tr("普通聊天")
                              : tr("%1 · %2").arg(s.scope.instanceName.isEmpty()
                                                      ? tr("实例")
                                                      : s.scope.instanceName,
                                                  s.scope.instanceKey.left(6));
    const auto updated = QDateTime::fromMSecsSinceEpoch(s.updatedMs);
    const auto summary = [&](QLocale::FormatType format) {
      return name + "\n" + instance + "\n" + locale.toString(updated, format) +
             "  " + s.scope.modelName;
    };
    auto *row = new QListWidgetItem(summary(QLocale::ShortFormat), list);
    // 样式表会在三行文字外另加内边距和外边距，使用委托计算的实际行高。
    const int height = list->sizeHintForRow(list->row(row));
    const int textHeight = list->fontMetrics().lineSpacing() * 3 + 4;
    row->setSizeHint(QSize(1, qMax(height, textHeight)));
    row->setData(Qt::UserRole, id);
    row->setToolTip(Qt::convertFromPlainText(summary(QLocale::LongFormat)));
    if (id == preferred)
      list->setCurrentItem(row);
  }
  if (!list->currentItem() && list->count())
    list->setCurrentRow(0);
  preview();
}

void ChatSessionList::preview() {
  const auto *entry = sessions.find(highlighted());
  title->setEnabled(entry);
  rename->setEnabled(entry);
  remove->setEnabled(entry);
  choose->setEnabled(entry && entry->id != sessions.selectedId());
  title->setText(entry ? entry->title : QString{});
  if (!entry) {
    contents->setPlainText(filter->text().trimmed().isEmpty()
                               ? tr("暂无本地会话。")
                               : tr("没有找到匹配的会话。"));
    return;
  }
  auto text = transcript(*entry);
  if (entry->scope.modelKey != ChatScope::from(model, nullptr).modelKey)
    text.prepend(tr("服务或模型与当前设置不同，仅供本机查看。\n\n"));
  if (!entry->draft.isEmpty())
    text += tr("\n未发送的草稿\n") + entry->draft;
  contents->setPlainText(text.isEmpty() ? tr("暂无消息。") : text);
}

bool ChatSessionList::check(const ChatSessions::Result &result) {
  status->setVisible(!result || !sessions.hasProfile());
  if (!result)
    status->setText(result.error());
  else if (!sessions.hasProfile())
    status->setText(tr("未连接本地存储。关闭启动器后，当前会话记录将丢失。"));
  return result.has_value();
}

void ChatSessionList::activate(QUuid id) {
  if (check(sessions.select(id)))
    accept();
}

void ChatSessionList::removeSelected() {
  const auto id = highlighted();
  const auto *session = sessions.find(id);
  if (!session ||
      !confirmChange(
          this, tr("删除会话"),
          tr("删除「%1」的本地会话记录和未发送的草稿？删除后无法恢复。")
              .arg(session->title.isEmpty() ? tr("未命名会话")
                                            : session->title),
          tr("删除会话")))
    return;
  const bool active = sessions.selectedId() == id;
  if (!check(sessions.remove(id)))
    return;
  if (active)
    accept();
  else
    refresh(sessions.selectedId());
}

void ChatSessionList::updatePolicy() {
  const int days = retention->currentData().toInt();
  if (!days)
    drafts->setChecked(false);
  drafts->setEnabled(days > 0);
  save->setEnabled(sessions.hasProfile() &&
                   ChatRetention{days, drafts->isChecked()} !=
                       sessions.retention());
}

void ChatSessionList::applyPolicy() {
  const ChatRetention policy{retention->currentData().toInt(),
                             drafts->isChecked()};
  const auto note = !policy.days
                        ? tr("将立即删除保存在本机的会话和草稿。你仍可在关闭启"
                             "动器前查看当前记录。确定继续吗？")
                        : tr("现有和今后的会话将保存在本机，文件未加密。超过保"
                             "留时间的会话将被删除。%1")
                              .arg(policy.drafts ? tr("将一并保存草稿。")
                                                 : tr("磁盘上的草稿将清除。"));
  if (!confirmChange(this, tr("应用会话保留设置"), note,
                     policy.days ? tr("应用设置") : tr("清除本地记录")))
    return;
  const auto previous = sessions.selectedId();
  if (!check(sessions.configure(policy)))
    return;
  if (previous != sessions.selectedId())
    return accept();
  updatePolicy();
  refresh(highlighted());
  status->setText(tr("已更新本地会话保留设置。"));
  status->show();
}
