#include "Gui/ChatPage.hpp"
#include <QAbstractItemView>
#include <QComboBox>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QMap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTextEdit>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <algorithm>

using namespace zml::agent;

namespace {
struct ApprovalOption {
  InstanceApproval category;
  QString label;
  bool supported = true;
};

QList<ApprovalOption> approvalOptions(const InstanceTarget &target) {
  using enum InstanceApproval;
  return {
      {Logs, QObject::tr("读取过滤后的报错片段")},
      {ReadFiles, QObject::tr("浏览、搜索和读取文本文件")},
      {Runtime, QObject::tr("读取 JNI 指标和线程快照"),
       bool(target.jniMetrics || target.jniThreads)},
      {Online, QObject::tr("联网查询 Modrinth 和模组依赖"),
       bool(target.catalog)},
      {WriteFiles, QObject::tr("新建、编辑、复制、移动和撤销文件操作")},
      {DeleteFile, QObject::tr("删除文本文件（不进回收站）")},
      {Instances, QObject::tr("保存配置、创建快照和复制实例"),
       bool(target.changeInstance)},
      {Restore, QObject::tr("恢复实例（可能覆盖存档）"),
       bool(target.changeInstance)},
      {Run, QObject::tr("启动或停止游戏"), bool(target.controlRun)},
      {Mods, QObject::tr("启用、禁用和卸载模组"), bool(target.changeMod)},
      {InstallMods, QObject::tr("安装和更新模组及前置"),
       bool(target.changeMod && target.catalog && target.canDownloadMods)}};
}

QString queryParameters(const QJsonObject &args) {
  static const QMap<QString, QString> labels{
      {"path", QObject::tr("相对路径")},
      {"query", QObject::tr("关键词")},
      {"projectId", QObject::tr("项目 ID")},
      {"releaseId", QObject::tr("发布 ID")},
      {"cursor", QObject::tr("分页游标")},
      {"offset", QObject::tr("起始位置")},
      {"seconds", QObject::tr("采样秒数")},
      {"context", QObject::tr("相邻行数")},
      {"state", QObject::tr("线程状态")},
      {"depth", QObject::tr("栈帧数")},
      {"action", QObject::tr("操作")}};
  QStringList rows;
  for (auto it = args.begin(); it != args.end(); ++it) {
    // 用 JSON 转义模型给出的换行和引号，防止伪造说明或其他字段。
    auto value = QString::fromUtf8(QJsonDocument(QJsonArray{it.value()})
                                       .toJson(QJsonDocument::Compact))
                     .sliced(1);
    value.chop(1);
    for (qsizetype i = value.size(); i-- > 0;) {
      const QChar c = value.at(i);
      if (c.category() == QChar::Other_Format || c == QChar::LineSeparator ||
          c == QChar::ParagraphSeparator)
        value.replace(
            i, 1,
            QStringLiteral("\\u%1").arg(int(c.unicode()), 4, 16, QChar('0')));
    }
    rows << labels.value(it.key(), it.key()) + "　" + value;
  }
  return rows.join('\n');
}
} // namespace

ChatPage::ChatPage(AssistantSettings &settings, QWidget *parent)
    : QWidget(parent), settings(settings) {
  auto *outer = new QHBoxLayout(this);
  auto *body = new QWidget(this);
  body->setMaximumWidth(820);
  outer->addWidget(body);
  column = new QVBoxLayout(body);
  column->setSpacing(14);
  auto *toolbar = new QHBoxLayout;
  scope = new QLabel(body);
  scope->setWordWrap(true);
  scope->setTextFormat(Qt::PlainText);
  approvalPicker = new QComboBox(body);
  approvalPicker->setObjectName("approvalMode");
  approvalPicker->setAccessibleName(tr("默认审批模式"));
  approvalPicker->addItem(tr("逐次询问"), int(ApprovalMode::AskEachTime));
  approvalPicker->addItem(tr("全部自动批准"),
                          int(ApprovalMode::AutoApproveAll));
  clear = new QPushButton(tr("新对话"), body);
  clear->setObjectName("newConversation");
  toolbar->addWidget(scope, 1);
  toolbar->addWidget(approvalPicker);
  toolbar->addWidget(clear);
  column->addLayout(toolbar);
  column->addStretch();
  welcome = new QLabel(tr("今天想聊点什么？"), body);
  welcome->setObjectName("chatWelcome");
  welcome->setAlignment(Qt::AlignCenter);
  column->addWidget(welcome);
  messages = new QTextEdit(body);
  messages->setObjectName("chatMessages");
  messages->setReadOnly(true);
  messages->setFrameStyle(QFrame::NoFrame);
  column->addWidget(messages, 1);
  notice = new QLabel(body);
  notice->setTextFormat(Qt::PlainText);
  notice->setAlignment(Qt::AlignCenter);
  notice->setWordWrap(true);
  column->addWidget(notice);

  suggestions = new QWidget(body);
  auto *actions = new QHBoxLayout(suggestions);
  actions->setContentsMargins(0, 0, 0, 0);
  actions->setAlignment(Qt::AlignCenter);
  column->addWidget(suggestions);
  receipt = new QLabel(body);
  receipt->setTextFormat(Qt::PlainText);
  receipt->setObjectName("instanceActionResult");
  receipt->setWordWrap(true);
  auto *results = new QHBoxLayout;
  results->addWidget(receipt, 1);
  undoEdit = new QPushButton(tr("撤销上次文件操作…"), body);
  undoEdit->setObjectName("undoConfigEdit");
  undoEdit->setToolTip(tr("在本机核对并撤销，无需请求模型服务"));
  results->addWidget(undoEdit);
  column->addLayout(results);
  composer = new QFrame(body);
  composer->setObjectName("composer");
  // 输入框外观由主窗口样式表中的 QFrame#composer 规则提供。
  auto *box = new QVBoxLayout(composer);
  box->setContentsMargins(14, 14, 14, 12);
  input = new QPlainTextEdit(composer);
  input->setPlaceholderText(tr("输入消息…"));
  input->setFixedHeight(82);
  input->installEventFilter(this);
  box->addWidget(input);
  auto *row = new QHBoxLayout;
  picker = new QComboBox(composer);
  picker->setObjectName("chatInstance");
  picker->setAccessibleName(tr("助手实例"));
  picker->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  picker->setMinimumContentsLength(7);
  picker->setMaximumWidth(240);
  picker->setMinimumHeight(32);
  picker->view()->setMinimumWidth(420);
  row->addWidget(picker, 1);
  choose = new QPushButton(tr("选择模型  ▾"), composer);
  choose->setObjectName("chooseModel");
  choose->setMinimumWidth(56);
  choose->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  row->addWidget(choose);
  row->addStretch();
  input->setToolTip(tr("Enter 发送，Shift+Enter 换行"));
  submit = new QPushButton(composer);
  submit->setObjectName("send");
  row->addWidget(submit);
  box->addLayout(row);
  column->addWidget(composer);
  column->addStretch();
  connect(choose, &QPushButton::clicked, this, &ChatPage::configure);
  connect(&settings, &AssistantSettings::stateChanged, this,
          &ChatPage::updateModel);
  connect(&settings, &AssistantSettings::modelChanged, this, [this] {
    // 全局设置也可在生成期间切换服务，不能让旧回复回填到新会话。
    discardReply();
    newConversation();
  });
  connect(clear, &QPushButton::clicked, this, &ChatPage::newConversation);
  connect(approvalPicker, &QComboBox::currentIndexChanged, this, [this] {
    if (active || undoing)
      return;
    approvalMode = ApprovalMode(approvalPicker->currentData().toInt());
    if (approvalMode == ApprovalMode::AskEachTime)
      automatic.clear();
    updateApprovals();
    updateControls();
  });
  connect(undoEdit, &QPushButton::clicked, this, &ChatPage::undoLastEdit);
  connect(input, &QPlainTextEdit::textChanged, this, [this] {
    exampleDraft = false;
    suggestedTool.clear();
    updateControls();
  });
  connect(picker, &QComboBox::currentIndexChanged, this,
          &ChatPage::selectTarget);
  connect(submit, &QPushButton::clicked, this, [this] {
    if (active)
      active->cancel();
    else
      send();
  });
  reloadInstances();
  newConversation();
  updateModel();
}

ChatPage::~ChatPage() { discardReply(); }

void ChatPage::showEvent(QShowEvent *event) {
  QWidget::showEvent(event);
  reloadInstances();
  settings.ensureLoaded();
}

void ChatPage::setInstanceSource(InstanceSource value) {
  source = std::move(value);
  reloadInstances();
}

void ChatPage::setPreferredInstance(std::function<QString()> preferred) {
  preferredInstance = std::move(preferred);
  reloadInstances();
}

void ChatPage::reloadInstances() {
  const int oldIndex = picker->currentIndex() - 1;
  const auto old = targets.value(oldIndex);
  auto next = source ? source() : QList<InstanceTarget>{};
  const auto match =
      std::ranges::find_if(next, [&](const InstanceTarget &item) {
        return item.sameInstance(old) && item.current();
      });
  int index = match == next.end() ? 0 : int(match - next.begin()) + 1;
  const bool canAutoSelect = oldIndex < 0 && !manualPlainChat && !active &&
                             !undoing && messages->document()->isEmpty() &&
                             !next.isEmpty();
  if (canAutoSelect) {
    index = 1;
    if (preferredInstance) {
      const auto preferred = QDir::cleanPath(preferredInstance());
      if (!preferred.isEmpty()) {
        const auto prefMatch =
            std::ranges::find_if(next, [&](const InstanceTarget &item) {
              return QDir::cleanPath(item.directory) == preferred &&
                     item.current();
            });
        if (prefMatch != next.end())
          index = int(prefMatch - next.begin()) + 1;
      }
    }
  }
  if ((active || undoing) && (oldIndex < 0 || index))
    return;
  if (active || undoing)
    discardReply();
  targets = std::move(next);
  const QSignalBlocker blocker(picker);
  picker->clear();
  picker->addItem(targets.isEmpty() ? tr("暂无实例 · 普通聊天")
                                    : tr("不关联实例"),
                  QString{});
  QHash<QString, int> counts;
  for (const auto &target : std::as_const(targets))
    ++counts[target.name];
  for (const auto &target : std::as_const(targets)) {
    QString label = target.name;
    if (!target.minecraft.isEmpty())
      label += " · " + target.minecraft;
    if (counts.value(target.name) > 1)
      label += " · " + QDir::toNativeSeparators(target.directory);
    picker->addItem(label, target.directory);
    picker->setItemData(picker->count() - 1, target.directory, Qt::ToolTipRole);
  }
  picker->setCurrentIndex(index);
  if (oldIndex >= 0 && !index)
    selectTarget();
  else if (canAutoSelect)
    selectTarget();
  else if (index)
    buildTools();
  updateControls();
}

void ChatPage::selectTarget() {
  manualPlainChat = picker->currentIndex() <= 0;
  discardReply();
  undoPath.clear();
  edits = createFileEdits();
  newConversation();
}

void ChatPage::newConversation() {
  approvalMode = ApprovalMode::AskEachTime;
  {
    const QSignalBlocker blocker(approvalPicker);
    approvalPicker->setCurrentIndex(
        approvalPicker->findData(int(approvalMode)));
  }
  automatic.clear();
  exampleDraft = false;
  suggestedTool.clear();
  buildTools();
  reset();
}

void ChatPage::suggest(const QString &name, const QString &text) {
  if (active || undoing || (!input->toPlainText().isEmpty() && !exampleDraft))
    return;
  input->setPlainText(text);
  exampleDraft = true;
  suggestedTool = name;
  updateControls();
  input->setFocus();
}

void ChatPage::buildTools() {
  const int index = picker->currentIndex() - 1;
  tools =
      index >= 0 ? instanceTools(targets.at(index), edits) : QList<ToolSpec>{};
  approvalPicker->setVisible(index >= 0);
  updateApprovals();
  auto *actions = suggestions->layout();
  while (auto *item = actions->takeAt(0)) {
    delete item->widget();
    delete item;
  }
  for (const auto &tool : std::as_const(tools)) {
    if (tool.name != "instance_info" && tool.name != "search_mods" &&
        tool.name != "log_summary" && tool.name != "check_installation")
      continue;
    // 写入工具必须由模型取得明确的参数后再调用，示例不能强制变更。
    const auto fill = [this,
                       name = tool.prepare || tool.name == "mod_catalog"
                                  ? QString{}
                                  : tool.name,
                       example = tool.example] { suggest(name, example); };
    auto *button = new QPushButton(tool.title, suggestions);
    button->setObjectName(tool.name);
    button->setToolTip(tool.example);
    actions->addWidget(button);
    if (suggestions->isVisible())
      button->show();
    connect(button, &QPushButton::clicked, this, fill);
  }
}

void ChatPage::reset() {
  history = {};
  question.clear();
  partial.clear();
  receipt->hide();
  messages->clear();
  messages->hide();
  welcome->show();
  column->setStretch(1, 1);
  column->setStretch(column->count() - 1, 1);
  suggestions->setVisible(!tools.isEmpty());
  welcome->setText(tools.isEmpty() ? tr("今天想聊点什么？")
                                   : tr("想对这个实例做些什么？"));
  notice->setText(tools.isEmpty()
                      ? tr("普通聊天不读取实例。选择实例后可检查版本、Java、模"
                           "组和最近日志。")
                      : tr("查询结果会发送给所选模型。读取敏感信息、联网或修改实例前，"
                           "默认会逐次询问。可在右上角更改审批模式。"));
  notice->show();
  updateControls();
  input->setFocus();
}

void ChatPage::updateControls() {
  // 快捷提问可以互相切换，但不能覆盖用户正在编辑的草稿。
  const bool idle = !active && !undoing;
  suggestions->setEnabled(idle &&
                          (input->toPlainText().isEmpty() || exampleDraft));
  approvalPicker->setEnabled(idle);
  undoEdit->setVisible(!undoPath.isEmpty() && picker->currentIndex() > 0);
  undoEdit->setEnabled(idle);
  clear->setEnabled(idle && (!messages->document()->isEmpty() ||
                             approvalMode != ApprovalMode::AskEachTime ||
                             !automatic.isEmpty()));
  choose->setEnabled(idle && !settings.busy());
  picker->setEnabled(idle && !targets.isEmpty());
  picker->setToolTip(
      picker->currentIndex() > 0
          ? picker->currentData().toString()
          : tr("选择实例以启用诊断和管理工具，敏感操作默认先询问"));
  const bool draft = !input->toPlainText().trimmed().isEmpty();
  submit->setText(active                            ? tr("停止")
                  : draft && !settings.configured() ? tr("先配置模型")
                                                    : tr("发送"));
  submit->setEnabled(active || (idle && !settings.busy() && draft));
}

void ChatPage::updateModel() {
  input->setPlaceholderText(settings.configured()
                                ? tr("输入消息…")
                                : tr("可以先写下问题，再选择模型。"));
  if (settings.configured()) {
    const auto &model = settings.current().model;
    auto label =
        choose->fontMetrics().elidedText(model.name, Qt::ElideRight, 240);
    choose->setText(label.replace('&', "&&") + "  ▾");
    choose->setToolTip(model.baseUrl.toString() + (settings.temporary()
                                                       ? tr(" · 仅本次使用")
                                                       : QString{}));
  } else if (settings.busy()) {
    choose->setText(tr("读取模型…"));
    choose->setToolTip({});
  } else {
    const auto error = settings.loadError();
    choose->setText(error.isEmpty() ? tr("选择模型  ▾")
                                    : tr("检查模型设置  ▾"));
    choose->setToolTip(error.isEmpty() ? tr("打开 AI 助手设置") : error);
  }
  updateControls();
}

void ChatPage::configure() {
  if (settingsHandler)
    settingsHandler();
}

bool ChatPage::selectionValid() const {
  const auto index = picker->currentIndex() - 1;
  if (index < 0 || index >= targets.size())
    return false;
  const auto &selected = targets.at(index);
  return selected.directory == picker->currentData().toString() &&
         selected.current() && source &&
         std::ranges::any_of(source(), [&](const auto &other) {
           return other.sameInstance(selected);
         });
}

void ChatPage::discardReply() {
  dismissCard();
  if (undoing) {
    undoing->request_stop();
    undoing.reset();
  }
  if (!active)
    return;
  auto *previous = std::exchange(active, nullptr);
  previous->disconnect(this);
  previous->cancel();
  previous->deleteLater();
  question.clear();
}

void ChatPage::updateApprovals() {
  const int index = picker->currentIndex() - 1;
  if (index < 0) {
    scope->clear();
    return;
  }
  for (const auto &entry : approvalOptions(targets.at(index))) {
    if (!entry.supported)
      automatic.remove(entry.category);
  }
  const bool autoAll = approvalMode == ApprovalMode::AutoApproveAll;
  scope->setText(autoAll               ? tr("实例助手 · 全部自动批准")
                 : automatic.isEmpty() ? tr("实例助手 · 敏感操作逐次询问")
                                       : tr("实例助手 · %1 类操作自动批准")
                                             .arg(automatic.size()));
  approvalPicker->setToolTip(
      autoAll
          ? tr("本次对话中所有敏感读取、联网和变更自动批准，不再显示确认卡片。"
               "请只为可信实例和模型开启。")
          : tr("敏感读取、联网和变更默认逐次询问，切换后可全部自动批准。"));
}

void ChatPage::approveQuery(const QString &name, const QJsonObject &args,
                            ApprovalReply respond) {
  const auto approval = queryApproval(name, args);
  const auto tool =
      std::ranges::find(std::as_const(tools), name, &ToolSpec::name);
  if (!approval || tool == tools.cend())
    return respond(false);
  QString details;
  switch (*approval) {
  case Approval::Logs:
    details = tr("读取 latest.log "
                 "末尾经过过滤的报错片段和相邻诊断行。自动过滤可能遗漏隐私。");
    break;
  case Approval::ReadFiles:
    if (name == "list_config")
      details = tr("列出当前实例的配置、游戏选项和文档路径。");
    else if (name == "search_files")
      details = tr(
          "在允许的配置和文档中搜索文件名与正文，返回路径、摘要和命中位置。");
    else
      details =
          tr("发送文件的相对路径、内容摘要和本页文本。自动过滤可能遗漏隐私。");
    break;
  case Approval::Runtime:
    details = name == "jni_threads"
                  ? tr("读取线程状态、过滤后的线程名和 Java "
                       "调用栈。抓取快照时游戏可能短暂停顿。")
                  : tr("采样 JVM 内存、垃圾回收、线程和类的统计数据。");
    break;
  case Approval::Online:
    details =
        tr("向 Modrinth "
           "来源发送游戏版本、加载器及查询条件，查询兼容模组或前置依赖。");
    if (name == "manage_mod")
      details += tr("本次只审批联网准备计划。安装与更新单独审批。");
    break;
  default:
    return respond(false);
  }
  details += tr("\n结果将发给 %1 上的模型。")
                 .arg(settings.current().model.baseUrl.host());
  if (!args.isEmpty())
    details.prepend(queryParameters(args) + "\n\n");
  const bool online = *approval == Approval::Online;
  showReview(online ? tr("允许联网查询 Modrinth？")
                    : tr("请确认 · %1").arg(tool->title),
             details, online ? tr("允许联网") : tr("允许读取"),
             std::move(respond), approval);
}

void ChatPage::confirm(const QString &title, const QString &details,
                       const QString &button, const QString &name,
                       const QJsonObject &args) {
  showReview(
      title, details, button,
      [this, agent = QPointer<Agent>(active)](bool approved) {
        if (!agent || agent != active)
          return;
        if (approved) {
          question.clear();
          notice->setText(tr("正在执行已批准的操作…"));
          notice->show();
        }
        agent->decideReview(approved);
      },
      changeApproval(name, args));
}

void ChatPage::showReview(const QString &title, const QString &details,
                          const QString &button, ApprovalReply respond,
                          std::optional<Approval> approval) {
  if (!selectionValid() || card)
    return respond(false);
  if (approval && (approvalMode == ApprovalMode::AutoApproveAll ||
                   automatic.contains(*approval)))
    return respond(true);
  const auto &target = targets.at(picker->currentIndex() - 1);
  const auto hint =
      undoing ? tr("在本机撤销，成功后开始新对话。")
              : tr("请核对实例和操作详情。本次批准仅对当前请求有效。");
  showCard(
      {title, target.name, target.directory, details, hint, button, {}},
      [respond = std::move(respond)](bool accepted, const QString &) {
        respond(accepted);
      },
      approval);
}

void ChatPage::showQuestion(const QJsonObject &args, ToolCompletion done) {
  if (!selectionValid() || card)
    return done({{"status", "skipped"}});
  QStringList choices;
  for (const auto &option : args["options"].toArray())
    choices.append(option.toString().trimmed());
  const auto prompt = args["question"].toString().trimmed();
  showCard({tr("助手提问"),
            targets.at(picker->currentIndex() - 1).name,
            {},
            prompt,
            tr("回答将发给所选模型，不会授权操作。请勿填写私密信息。"),
            tr("发送回答"),
            choices},
           [this, prompt, done = std::move(done)](bool accepted,
                                                  const QString &answer) {
             if (!active || !selectionValid()) {
               if (active)
                 active->cancel();
               return;
             }
             append(prompt);
             append(tr("你\n"), true);
             append(accepted ? answer : tr("已跳过"));
             append(tr("助手\n"), true);
             replyStart = messages->document()->characterCount() - 1;
             partial.clear();
             done(accepted
                      ? QJsonObject{{"status", "answered"}, {"answer", answer}}
                      : QJsonObject{{"status", "skipped"}});
           });
}

void ChatPage::showCard(AssistantCard::Content content,
                        std::function<void(bool, const QString &)> respond,
                        std::optional<Approval> approval) {
  if (approval) {
    for (const auto &entry :
         approvalOptions(targets.at(picker->currentIndex() - 1)))
      if (entry.category == *approval && entry.supported)
        content.remember = tr("本次对话自动批准 · %1").arg(entry.label);
  }
  auto *request = new AssistantCard(content, column->parentWidget());
  card = request;
  column->insertWidget(column->indexOf(composer), request);
  notice->hide();
  suggestions->hide();
  welcome->hide();
  connect(request, &AssistantCard::answered, this,
          [this, request, approval, respond = std::move(respond)](
              bool accepted, const QString &value, bool remember) {
            if (card != request)
              return;
            card.clear();
            if (accepted && remember && approval && active &&
                selectionValid()) {
              automatic.insert(*approval);
              updateApprovals();
            }
            if (active) {
              notice->setText(tr("等待模型回复…"));
              notice->show();
            } else if (messages->isHidden()) {
              welcome->show();
              suggestions->setVisible(!tools.isEmpty());
              notice->show();
            }
            respond(accepted, value);
          });
  request->show();
}

void ChatPage::dismissCard() {
  if (card) {
    card->dismiss();
    card.clear();
  }
}

void ChatPage::undoLastEdit() {
  if (active || undoing || undoPath.isEmpty() || !selectionValid())
    return;
  // 本地撤销复用相同的快照检查和审阅逻辑，无须把文件或变更记录交给模型。
  const auto local =
      instanceTools(targets.at(picker->currentIndex() - 1), edits);
  const auto edit =
      std::ranges::find(local, QStringLiteral("edit_config"), &ToolSpec::name);
  if (edit == local.end())
    return;
  auto token = undoing.emplace().get_token();
  updateControls();
  const auto finish = [this, token](const QJsonObject &outcome) {
    if (token.stop_requested())
      return;
    undoing.reset();
    if (outcome["status"] == "applied")
      newConversation();
    if (!outcome.isEmpty())
      showResult(outcome);
    reloadInstances();
  };
  (void)QtConcurrent::run([tool = *edit, path = undoPath, token] {
    return tool.preview({{"action", "undo"}, {"path", path}}, token);
  })
      .then(this, [this, token,
                   finish](std::expected<ToolReview, QJsonObject> plan) {
        if (token.stop_requested())
          return;
        if (!plan)
          return finish(plan.error());
        showReview(plan->title, plan->details, plan->confirm,
                   [this, token, finish, apply = plan->apply](bool approved) {
                     if (token.stop_requested())
                       return;
                     if (!approved || !selectionValid())
                       return finish({});
                     apply(this, token, finish);
                   });
      });
}

void ChatPage::showResult(const QJsonObject &outcome) {
  const auto status = outcome["status"].toString();
  const auto action = outcome["action"].toString();
  if (status == "applied") {
    const auto path = outcome["path"].toString();
    if (outcome["kind"] == "run") {
      receipt->setText(action == "start"
                           ? tr("已提交启动请求，可在首页查看进度。")
                           : tr("已请求停止此会话，可在首页核对退出状态。"));
    } else if (outcome["kind"] == "instance") {
      if (action == "restore") {
        undoPath.clear();
        edits = createFileEdits();
        receipt->setText(tr("已恢复实例，恢复前的状态保存在实例历史中。"));
      } else if (action == "copy")
        receipt->setText(
            tr("已复制为独立实例 · %1").arg(outcome["newName"].toString()));
      else
        receipt->setText(action == "configuration" ? tr("已保存配置版本。")
                                                   : tr("已创建全量快照。"));
    } else if (path.isEmpty()) {
      const auto id =
          outcome["modId"].toString(outcome["projectId"].toString());
      const auto label = action == "enable"      ? tr("已启用")
                         : action == "disable"   ? tr("已禁用")
                         : action == "uninstall" ? tr("已卸载")
                         : action == "update"    ? tr("已更新")
                                                 : tr("已安装");
      receipt->setText(label + " · " + id);
      emit instanceModsChanged(picker->currentData().toString());
    } else {
      undoPath = outcome["canUndo"].toBool() ? path : QString{};
      const auto label = action == "undo"     ? tr("已撤销文件操作")
                         : action == "copy"   ? tr("已复制到")
                         : action == "move"   ? tr("已移动到")
                         : action == "delete" ? tr("已删除")
                                              : tr("已保存");
      receipt->setText(label + " · " + path);
    }
  } else if (status == "declined")
    receipt->setText(tr("已拒绝，操作未执行。"));
  else
    receipt->setText(tr("操作未完成 · %1").arg(outcome["error"].toString()));
  receipt->show();
  updateControls();
}

void ChatPage::append(const QString &text, bool heading) {
  auto *bar = messages->verticalScrollBar();
  const bool follow = bar->value() >= bar->maximum() - 4;
  QTextCursor cursor(messages->document());
  cursor.movePosition(QTextCursor::End);
  QTextCharFormat format;
  if (heading) {
    if (cursor.position())
      cursor.insertText("\n\n");
    format.setFontWeight(QFont::DemiBold);
    format.setForeground(palette().color(QPalette::Highlight));
  }
  cursor.insertText(text, format);
  if (follow)
    bar->setValue(bar->maximum());
}

void ChatPage::send() {
  if (active || undoing || settings.busy())
    return;
  if (!settings.configured())
    return configure();
  const auto previous = picker->currentData();
  reloadInstances();
  if (previous != picker->currentData())
    return;
  auto next = history;
  question = input->toPlainText().trimmed();
  if (question.isEmpty() || !next.append({Role::User, question}))
    return;
  partial.clear();
  active = new Agent(settings.current().model, this);
  connect(active, &Agent::reviewFinished, this, &ChatPage::showResult);
  auto options = settings.current().options();
  if (picker->currentIndex() > 0) {
    options.context.foreground = instanceInstructions();
    options.context.window = 65536;
    options.stillSelected = [this] { return selectionValid(); };
    options.authorize = [this](const QString &name, const QJsonObject &args,
                               ApprovalReply respond) {
      approveQuery(name, args, std::move(respond));
    };
    options.context.requiredTool = suggestedTool;
    const auto ask = questionTool(
        [this](QObject *, const QJsonObject &args, std::stop_token,
               ToolCompletion done) { showQuestion(args, std::move(done)); });
    if (!ask.install(*active)) {
      endReply(tr("助手无法发起提问，请重试。"));
      return;
    }
    // 恢复可能更换版本、启动参数、模组和撤销记录。在独占的变更批次
    // 完成后更新查询和变更处理器，不扩充给模型的工具表或参数范围。
    auto bindings = std::make_shared<QHash<QString, ToolSpec>>();
    const bool canRestore =
        bool(targets.at(picker->currentIndex() - 1).changeInstance);
    if (canRestore)
      connect(
          active, &Agent::reviewFinished, this,
          [this, bindings, selected = targets.at(picker->currentIndex() - 1)](
              const QJsonObject &result) {
            if (result["status"] != "applied" || result["kind"] != "instance" ||
                result["action"] != "restore")
              return;
            bindings->clear();
            if (!source)
              return;
            for (const auto &target : source()) {
              if (!target.sameInstance(selected) || !target.current())
                continue;
              for (const auto &spec : instanceTools(target, edits))
                bindings->insert(spec.name, spec);
              break;
            }
          });
    for (auto tool : std::as_const(tools)) {
      if (canRestore && (tool.run || tool.prepare)) {
        bindings->insert(tool.name, tool);
        if (tool.run)
          tool.run = [bindings, name = tool.name](const auto &args,
                                                  auto token) {
            return bindings->value(name).invoke(args, token);
          };
        else
          tool.prepare = [bindings, name = tool.name](const auto &args,
                                                      auto token) {
            return bindings->value(name).preview(args, token);
          };
      }
      if (!tool.install(*active)) {
        endReply(tr("无法加载实例工具，请重试。"));
        return;
      }
    }
  }
  connect(active, &Agent::reviewRequested, this, &ChatPage::confirm);
  connect(active, &Agent::toolsStarted, this, [this](const QStringList &names) {
    QStringList titles;
    for (const auto &tool : std::as_const(tools))
      if (names.contains(tool.name))
        titles.append(tool.title);
    notice->setText(tr("正在查询 · %1").arg(titles.join(", ")));
    notice->show();
  });
  connect(active, &Agent::textDelta, this, [this](const QString &delta) {
    notice->hide();
    partial += delta;
    append(delta);
  });
  connect(active, &Agent::finished, this, [this](const QString &text) {
    if (text != partial) {
      QTextCursor cursor(messages->document());
      cursor.movePosition(QTextCursor::End);
      cursor.setPosition(replyStart, QTextCursor::KeepAnchor);
      cursor.removeSelectedText();
      append(text);
    }
    history = active->history();
    endReply({});
  });
  connect(active, &Agent::failed, this, &ChatPage::endReply);
  connect(active, &Agent::canceled, this, [this] { endReply(tr("已停止")); });
  if (!active->start(std::move(next), std::move(options))) {
    endReply(tr("无法启动模型请求"));
    return;
  }
  column->setStretch(1, 0);
  column->setStretch(column->count() - 1, 0);
  suggestions->hide();
  welcome->hide();
  messages->show();
  append(tr("你\n"), true);
  append(question);
  append(tr("助手\n"), true);
  replyStart = messages->document()->characterCount() - 1;
  messages->verticalScrollBar()->setValue(
      messages->verticalScrollBar()->maximum());
  notice->setText(tr("等待模型回复…"));
  notice->show();
  input->clear();
  updateControls();
}

void ChatPage::endReply(const QString &error) {
  active->deleteLater();
  active = nullptr;
  dismissCard();
  notice->hide();
  if (!error.isEmpty()) {
    append(tr("\n[%1，本轮未加入上下文]").arg(error));
    if (input->toPlainText().isEmpty())
      input->setPlainText(question);
  }
  reloadInstances();
  question.clear();
  partial.clear();
  input->setFocus();
}

void ChatPage::keyPressEvent(QKeyEvent *event) {
  // 输入法、下拉列表等先处理自己的 Escape，剩余事件统一交给该轮的卡片。
  if (card && !composing && event->key() == Qt::Key_Escape) {
    if (!event->isAutoRepeat())
      card->decline();
    event->accept();
    return;
  }
  QWidget::keyPressEvent(event);
}

bool ChatPage::eventFilter(QObject *watched, QEvent *event) {
  if (watched == input) {
    if (event->type() == QEvent::InputMethod)
      composing =
          !static_cast<QInputMethodEvent *>(event)->preeditString().isEmpty();
    if (event->type() == QEvent::FocusOut)
      composing = false;
    if (event->type() == QEvent::KeyPress && !composing && !active) {
      auto *key = static_cast<QKeyEvent *>(event);
      if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) &&
          !(key->modifiers() & ~Qt::KeypadModifier)) {
        if (!key->isAutoRepeat())
          submit->click();
        return true;
      }
    }
  }
  return QWidget::eventFilter(watched, event);
}
