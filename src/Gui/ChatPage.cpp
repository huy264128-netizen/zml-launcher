#include "Gui/ChatSessionList.hpp"
#include "Gui/ChatPage.hpp"
#include "LauncherSpacing_p.hpp"
#include "Agent/ConfigUndo.hpp"
#include "AssistantReasoningPicker_p.hpp"
#include "AssistantToolFeed_p.hpp"
#include "Gui/AssistantApprovalMenu.hpp"
#include "Gui/AssistantTranscript.hpp"
#include <QAbstractItemView>
#include <QComboBox>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMap>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTextDocument>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <algorithm>

using namespace zml::agent;

namespace {
// 连续的标识、文件名或外部错误可能没有可换行的空格。只在这种情况下按字形换行。
class ReceiptLabel final : public QLabel {
public:
  explicit ReceiptLabel(QWidget *parent) : QLabel(parent) {
    setTextFormat(Qt::PlainText);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    setWordWrap(true);
  }

  int heightForWidth(int width) const override {
    if (width >= minimumSizeHint().width())
      return QLabel::heightForWidth(width);
    return fontMetrics()
        .boundingRect(QRect(0, 0, width, 0), Qt::TextWrapAnywhere, text())
        .height();
  }

protected:
  void paintEvent(QPaintEvent *event) override {
    if (contentsRect().width() >= minimumSizeHint().width())
      return QLabel::paintEvent(event);
    QPainter painter(this);
    painter.setPen(palette().color(foregroundRole()));
    painter.drawText(contentsRect(), Qt::TextWrapAnywhere | Qt::AlignVCenter,
                     text());
  }
};

bool supportsVersion(const InstanceTarget &target, const QString &name,
                     const QString &action = {}) {
  const auto &items = target.versionExtensions;
  const auto tool = std::ranges::find(items, name, &ToolSpec::name);
  if (tool == items.cend() || action.isEmpty())
    return tool != items.cend();
  for (const auto &field : tool->fields)
    if (field.name == "action")
      if (const auto *choices = std::get_if<ChoiceField>(&field.type))
        return choices->values.contains(action);
  return false;
}

struct ApprovalOption {
  InstanceApproval category;
  QString label;
  bool supported = true;
};

QList<ApprovalOption> approvalOptions(const InstanceTarget &target) {
  using enum InstanceApproval;
  const auto hasResource = [&target](const QString &name) {
    return std::ranges::any_of(target.resourceExtensions,
                              [&](const ToolSpec &tool) { return tool.name == name; });
  };
  const bool catalog = target.catalog || hasResource("resource_catalog");
  const auto hasDownloadTool = [&](const QString &name) {
    const auto &items = target.downloadExtensions;
    return std::ranges::find(items, name, &ToolSpec::name) != items.cend();
  };
  return {
      {Logs, QObject::tr("读取过滤后的报错片段和崩溃摘要")},
      {ReadFiles, QObject::tr("浏览、搜索和读取文本文件")},
      {Runtime, QObject::tr("查看 ZML Host 运行数据和线程快照"),
       bool(target.jniMetrics || target.jniThreads)},
      {Online, QObject::tr("联网查询 Modrinth 模组、资源与依赖"), catalog},
      {CurseForgeOnline, QObject::tr("联网查询 CurseForge 模组、资源与依赖"),
       catalog && target.modSources.contains("curseforge")},
      {ResourcePreview, QObject::tr("检查资源、整合包和存档的本地内容与备份范围"),
       hasResource("archive_preview")},
      {ChangeResources, QObject::tr("启用和禁用资源或世界"), hasResource("manage_resource")},
      {InstallResources, QObject::tr("安装或导入资源和地图"), hasResource("manage_resource")},
      {BackupWorld, QObject::tr("创建单个世界快照"), hasResource("backup_world")},
      {DownloadRead, QObject::tr("读取当前实例的下载进度和错误类别"),
       hasDownloadTool("download_tasks")},
      {PauseDownload, QObject::tr("暂停当前实例的下载"),
       hasDownloadTool("control_download")},
      {ResumeDownload, QObject::tr("继续或重试当前实例的下载（可能联网）"),
       hasDownloadTool("control_download")},
      {StorageRead, QObject::tr("检查当前游戏目录的共享存储与可清理空间"),
       hasDownloadTool("storage_preview")},
      {WriteFiles, QObject::tr("新建、编辑、复制或移动文件，以及撤销上次文件操作")},
      {DeleteFile, QObject::tr("删除文本文件（不进回收站）")},
      {Instances, QObject::tr("保存配置修订版、创建实例快照和复制实例"),
       bool(target.changeInstance)},
      {Restore, QObject::tr("恢复实例（可能覆盖存档）"),
       bool(target.changeInstance)},
      {VersionOnline, QObject::tr("联网查询 Minecraft 和加载器版本"),
       supportsVersion(target, "version_catalog")},
      {RuntimeSettings, QObject::tr("修改实例 Java、内存、回收器和 GraalVM 偏好"),
       supportsVersion(target, "manage_runtime")},
      {InstallJava, QObject::tr("安装共享 Java 并为本实例选用"),
       supportsVersion(target, "manage_runtime", "install_java")},
      {SwitchVersion, QObject::tr("切换本地托管版本"),
       supportsVersion(target, "manage_version", "switch")},
      {InstallVersion, QObject::tr("安装并切换 Minecraft 和加载器"),
       supportsVersion(target, "manage_version", "install")},
      {RepairVersion, QObject::tr("修复版本和共享依赖"),
       supportsVersion(target, "manage_version", "repair")},
      {Run, QObject::tr("启动或停止游戏"), bool(target.controlRun)},
      {Mods, QObject::tr("启用、禁用和卸载模组"), bool(target.changeMod)},
      {InstallMods, QObject::tr("安装和更新模组及前置"),
       bool(target.changeMod && target.catalog && target.canDownloadMods)},
      {ModImpact, QObject::tr("读取模组清单，检查依赖和撤销记录"),
       std::ranges::any_of(target.modExtensions, [](const ToolSpec &tool) {
         return tool.name == "mod_impact";
       })},
      {UndoMods, QObject::tr("撤销上一次模组安装或更新"),
       std::ranges::any_of(target.modExtensions, [](const ToolSpec &tool) {
         return tool.name == "undo_mod_update";
       })}};
}

QString queryParameters(const QJsonObject &args) {
  const QMap<QString, QString> labels{
      {"path", QObject::tr("相对路径")},
      {"query", QObject::tr("关键词")},
      {"projectId", QObject::tr("项目 ID")},
      {"releaseId", QObject::tr("版本 ID")},
      {"worldRef", QObject::tr("世界标识")},
      {"resourceRef", QObject::tr("资源标识")},
      {"archiveRef", QObject::tr("本地归档标识")},
      {"fileRef", QObject::tr("发布文件标识")},
      {"newName", QObject::tr("新名称")},
      {"copySaves", QObject::tr("是否复制存档")},
      {"source", QObject::tr("来源")},
      {"selection", QObject::tr("选定项目和版本")},
      {"channel", QObject::tr("发布渠道")},
      {"modId", QObject::tr("模组 ID")},
      {"minecraft", QObject::tr("Minecraft 版本")},
      {"loader", QObject::tr("加载器")},
      {"loaderVersion", QObject::tr("加载器版本")},
      {"cursor", QObject::tr("下一页标识")},
      {"offset", QObject::tr("起始位置")},
      {"seconds", QObject::tr("采样秒数")},
      {"context", QObject::tr("报错前后各读取的行数")},
      {"state", QObject::tr("状态")},
      {"category", QObject::tr("下载类别")},
      {"taskRef", QObject::tr("下载任务标识")},
      {"kind", QObject::tr("类别")},
      {"depth", QObject::tr("调用栈层数")},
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
  outer->setContentsMargins(LauncherSpacing::page);
  auto *body = new QWidget(this);
  body->setMaximumWidth(820);
  outer->addWidget(body);
  column = new QVBoxLayout(body);
  column->setSpacing(14);
  auto *toolbar = new QHBoxLayout;
  toolbar->setSpacing(4);
  scope = new QLabel(body);
  scope->setObjectName("assistantScope");
  scope->setWordWrap(true);
  scope->setTextFormat(Qt::PlainText);
  scope->installEventFilter(this);
  approvalPicker = new QComboBox(body);
  approvalPicker->setObjectName("approvalMode");
  approvalPicker->setAccessibleName(tr("本次对话的操作确认方式"));
  approvalPicker->addItem(tr("每次操作前询问"), int(ApprovalMode::AskEachTime));
  approvalPicker->addItem(tr("自动批准所有操作"),
                          int(ApprovalMode::AutoApproveAll));
  clear = new QPushButton(tr("新对话"), body);
  clear->setObjectName("newConversation");
  clear->setAccessibleName(tr("新对话"));
  toolbar->addWidget(scope, 1);
  approvalMenu = new AssistantApprovalMenu(body);
  toolbar->addWidget(approvalMenu);
  toolbar->addWidget(approvalPicker);
  connect(approvalMenu, &AssistantApprovalMenu::revokeRequested, this,
          [this](int id) {
            const int index = picker->currentIndex() - 1;
            if (index < 0 || index >= targets.size())
              return;
            const auto choices = approvalOptions(targets.at(index));
            QSet<Approval> enabled;
            for (const auto &entry : choices)
              if (entry.supported &&
                  (approvalMode == ApprovalMode::AutoApproveAll ||
                   automatic.contains(entry.category)))
                enabled.insert(entry.category);
            if (!enabled.remove(Approval(id)))
              return;
            // 单项撤销不影响其余已批准的可用类别，也不自动授权将来新增的类别。
            automatic = std::move(enabled);
            approvalMode = ApprovalMode::AskEachTime;
            const QSignalBlocker blocker(approvalPicker);
            approvalPicker->setCurrentIndex(
                approvalPicker->findData(int(approvalMode)));
            updateApprovals();
            updateControls();
          });
  toolbar->addWidget(clear);
  sessionButton = new QPushButton(tr("会话"), body);
  sessionButton->setObjectName("chatSessions");
  sessionButton->setAccessibleName(tr("查看本地会话与保留设置"));
  toolbar->insertWidget(toolbar->count() - 1, sessionButton);
  column->addLayout(toolbar);
  column->addStretch();
  welcome = new QLabel(tr("今天想聊点什么？"), body);
  welcome->setObjectName("chatWelcome");
  welcome->setWordWrap(true);
  welcome->setAlignment(Qt::AlignCenter);
  column->addWidget(welcome);
  messages = new AssistantTranscript(body);
  column->addWidget(messages, 1);
  connect(messages, &AssistantTranscript::navigate, this,
          [this](AssistantTranscript::Destination destination) {
            if (!navigation || readOnlySession || card || undoing)
              return;
            if (active && destination != AssistantTranscript::Destination::Downloads) {
              notice->setText(tr("请等本轮操作结束后再查看实例或快照。"));
              notice->show();
              return;
            }
            if (selectionValid()) {
              // 导航可能引发实例重扫，回调只使用已核实的本地快照。
              const auto target = targets.at(picker->currentIndex() - 1);
              if (navigation(destination, target))
                return;
            }
            notice->setText(tr("实例已变化或页面正忙，请重新选择实例后再试。"));
            notice->show();
          });
  notice = new QLabel(body);
  notice->setTextFormat(Qt::PlainText);
  notice->setAlignment(Qt::AlignCenter);
  notice->setWordWrap(true);
  column->addWidget(notice);

  receipt = new ReceiptLabel(body);
  receipt->setObjectName("instanceActionResult");
  receipt->installEventFilter(this);
  auto *results = new QHBoxLayout;
  results->addWidget(receipt, 1);
  undoEdit = new QPushButton(tr("撤销上次文件操作…"), body);
  undoEdit->setObjectName("undoConfigEdit");
  undoEdit->setToolTip(tr("在本机核对并撤销上次文件操作。无需联系模型服务，成功后会开始新对话。"));
  results->addWidget(undoEdit);
  column->addLayout(results);
  composer = new QFrame(body);
  composer->setObjectName("composer");
  // 输入框外观由主窗口样式表中的 QFrame#composer 规则提供。
  auto *box = new QVBoxLayout(composer);
  box->setContentsMargins(18, 16, 18, 14);
  input = new QPlainTextEdit(composer);
  input->setPlaceholderText(tr("输入消息…"));
  input->setAccessibleName(tr("消息输入框"));
  input->setFixedHeight(82);
  input->installEventFilter(this);
  box->addWidget(input);
  auto *row = new QHBoxLayout;
  picker = new QComboBox(composer);
  picker->setObjectName("chatInstance");
  picker->setAccessibleName(tr("助手可操作的实例"));
  picker->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  picker->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  picker->setMinimumWidth(100);
  picker->setMaximumWidth(240);
  picker->setMinimumHeight(32);
  picker->view()->setMinimumWidth(420);
  row->addWidget(picker, 1);
  choose = new QPushButton(tr("选择模型  ▾"), composer);
  choose->setObjectName("chooseModel");
  choose->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  row->addWidget(choose);
  reasoning = new AssistantReasoningPicker(composer, true);
  row->addWidget(reasoning);
  row->addStretch();
  input->setToolTip(tr("Enter 发送，Shift+Enter 换行"));
  submit = new QPushButton(composer);
  submit->setObjectName("send");
  row->addWidget(submit);
  box->addLayout(row);
  column->addWidget(composer);
  column->addStretch();
  connect(choose, &QPushButton::clicked, this, &ChatPage::configure);
  connect(&settings, &AssistantSettings::credentialWriteChanged, this,
          &ChatPage::updateControls);
  connect(&settings, &AssistantSettings::stateChanged, this,
          &ChatPage::updateModel);
  connect(&settings, &AssistantSettings::modelChanged, this, [this] {
    // 全局设置也可在生成期间切换服务，不能让旧回复回填到新会话。
    if (savedView && this->settings.state() == AssistantSettings::State::Loading)
      return restoreSession();
    // 只保留当前编辑器中尚未发送的手写草稿。旧记录中的草稿留在原会话。
    const auto unsent = portableDraft ? input->toPlainText() : QString{};
    draftSaver.stop();
    discardReply();
    newConversation();
    if (!unsent.isEmpty()) {
      const QSignalBlocker blocker(input);
      input->setPlainText(unsent);
      portableDraft = ChatSessions::canKeepDraft(unsent, this->settings.current().model);
      if (portableDraft && !readOnlySession)
        draftSaver.start();
      updateControls();
    }
  });
  draftSaver.setSingleShot(true);
  draftSaver.setInterval(650);
  connect(&draftSaver, &QTimer::timeout, this, &ChatPage::saveDraft);
  connect(sessionButton, &QPushButton::clicked, this, &ChatPage::showSessions);
  connect(clear, &QPushButton::clicked, this, [this] { newConversation(true); });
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
    portableDraft = !savedView && !readOnlySession &&
        ChatSessions::canKeepDraft(input->toPlainText(), this->settings.current().model);
    if (!readOnlySession)
      draftSaver.start();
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

ChatPage::~ChatPage() {
  if (draftSaver.isActive())
    saveDraft();
  discardReply();
}

void ChatPage::updateToolbar() {
  // 滚动区内的页面可能被完整文案撑宽。按宿主窗口决定短标题，保留完整的可访问名称。
  const bool compact = window()->width() < 880;
  // 窄窗收紧横向外边距，给长翻译和平台字体留出空间。
  // 保持工具栏单行，避免挤占下方审批卡片和输入区的高度。
  auto margins = LauncherSpacing::page;
  if (compact) {
    margins.setLeft(10);
    margins.setRight(10);
  }
  if (layout()->contentsMargins() != margins)
    layout()->setContentsMargins(margins);
  const auto caption =
      compact ? tr("审批") : AssistantApprovalMenu::tr("自动批准的操作");
  if (approvalMenu->text() != caption)
    approvalMenu->setText(caption);
  const auto fresh = compact ? tr("新对话", "compact") : tr("新对话");
  if (clear->text() != fresh)
    clear->setText(fresh);
  updateModelLabel();
}

void ChatPage::showEvent(QShowEvent *event) {
  QWidget::showEvent(event);
  window()->installEventFilter(this);
  updateToolbar();
  reloadInstances();
  if (sessionDirectory) {
    const auto profile = std::exchange(sessionDirectory, std::nullopt);
    if (checkSession(sessions.open(*profile)))
      restoreSession();
  }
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

void ChatPage::followInstance(const QString &directory) {
  // 实例栏只联动空白对话。已保存会话、草稿及正在执行的操作保留原目标。
  if (directory.isEmpty() || !picker->isEnabled() || manualPlainChat ||
      savedView || readOnlySession || !messages->isEmpty() || !input->toPlainText().isEmpty())
    return;
  const int index = picker->findData(directory);
  if (index > 0 && targets.at(index - 1).current())
    picker->setCurrentIndex(index);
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
                             !undoing && messages->isEmpty() &&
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
  picker->addItem(tr("普通聊天"), QString{});
  picker->setItemData(0,
                      targets.isEmpty() ? tr("暂无实例 · 普通聊天")
                                        : tr("普通聊天（不关联实例）"),
                      Qt::ToolTipRole);
  QHash<QString, int> counts;
  for (const auto &target : std::as_const(targets))
    ++counts[target.name];
  for (const auto &target : std::as_const(targets)) {
    QString label = target.name;
    if (!target.minecraft.isEmpty())
      label += " · " + target.minecraft;
    const auto directory = QDir::toNativeSeparators(target.directory);
    const auto hint = Qt::convertFromPlainText(label + "\n" + directory);
    if (counts.value(target.name) > 1)
      label += " · " + directory;
    picker->addItem(label, target.directory);
    picker->setItemData(picker->count() - 1, hint, Qt::ToolTipRole);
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
  // 允许先写普通问题，再手动选择实例。已绑定会话与恢复出的草稿不跨实例。
  const auto *prior = sessions.selected();
  const auto unsent = portableDraft && prior && prior->scope.instanceKey.isEmpty()
                          ? input->toPlainText()
                          : QString{};
  newConversation();
  if (!unsent.isEmpty() && !readOnlySession)
    input->setPlainText(unsent);
}

const InstanceTarget *ChatPage::sessionTarget() const {
  const int index = picker->currentIndex() - 1;
  return index >= 0 && index < targets.size() ? &targets.at(index) : nullptr;
}

bool ChatPage::checkSession(const ChatSessions::Result &result) {
  if (!result) {
    sessionButton->setText(tr("会话 ⚠"));
    sessionButton->setToolTip(result.error());
    notice->setText(result.error());
    notice->show();
  } else if (sessions.hasProfile()) {
    sessionButton->setText(tr("会话"));
    sessionButton->setToolTip({});
  }
  return result.has_value();
}

void ChatPage::setSessionDirectory(const QDir &profile) {
  sessionDirectory = profile;
}

bool ChatPage::saveDraft() {
  draftSaver.stop();
  if (readOnlySession || !sessions.selected())
    return true;
  const auto draft = input->toPlainText();
  if (!checkSession(sessions.setDraft(sessions.selectedId(), draft,
                                      ChatModelRef::from(settings))))
    return false;
  if (!draft.isEmpty() && sessions.selected() &&
      sessions.selected()->draft.isEmpty() && !active && !undoing) {
    notice->setText(tr("草稿可能包含敏感信息或过长，未加入本地记录。"));
    notice->show();
  }
  return true;
}

void ChatPage::showSessions() {
  if (active || undoing)
    return;
  if (draftSaver.isActive())
    saveDraft();
  auto *dialog = new ChatSessionList(sessions, ChatModelRef::from(settings), this);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  connect(dialog, &QDialog::accepted, this, &ChatPage::restoreSession);
  dialog->open();
}

void ChatPage::restoreSession() {
  draftSaver.stop();
  if (!sessions.selected())
    return newConversation();
  const auto saved = *sessions.selected();
  const auto model = ChatModelRef::from(settings);
  int index = 0;
  if (!saved.scope.instanceKey.isEmpty())
    for (int i = 0; i < targets.size(); ++i) {
      const auto &target = targets.at(i);
      if (target.identity && saved.scope.matchesInstance(&target)) {
        index = i + 1;
        break;
      }
    }
  const QSignalBlocker blocked(picker);
  picker->setCurrentIndex(index);
  manualPlainChat = !index;
  savedView = true;
  readOnlySession = !saved.scope.matches(model, sessionTarget());
  resetConversation();
  {
    const QSignalBlocker blocker(input);
    input->setPlainText(readOnlySession ? QString{} : saved.draft);
  }
  // 旧消息只进入本机视图。reset 已清空 History、审批、提问卡及撤销状态。
  if (!saved.turns.isEmpty()) {
    column->setStretch(1, 0);
    column->setStretch(column->count() - 1, 0);
    welcome->hide();
    ChatSessionList::render(*messages, saved);
    messages->show();
  }
  notice->setText(readOnlySession
      ? tr("实例或模型已变化。此会话仅供本机查看，请新建对话。")
      : tr("以上记录仅供本机查看。下一条消息将从空上下文开始。"));
  notice->show();
  updateControls();
}

void ChatPage::newConversation(bool keepOnFailure) {
  // 主动新建失败时保留原输入与对话。实例或模型变化时则必须重置上下文。
  if (keepOnFailure || draftSaver.isActive()) {
    if (!saveDraft() && keepOnFailure)
      return;
  }
  const auto created = sessions.create(ChatModelRef::from(settings), sessionTarget());
  if (!created && keepOnFailure) {
    checkSession(created);
    return;
  }
  savedView = readOnlySession = false;
  {
    const QSignalBlocker blocker(input);
    input->clear();
  }
  resetConversation();
  readOnlySession = !checkSession(created);
  updateControls();
}

void ChatPage::resetConversation() {
  portableDraft = false;
  discardReply();
  undoPath.clear();
  undoBatchRef.clear();
  edits = createFileEdits();
  approvalMode = ApprovalMode::AskEachTime;
  {
    const QSignalBlocker blocker(approvalPicker);
    approvalPicker->setCurrentIndex(
        approvalPicker->findData(int(approvalMode)));
  }
  automatic.clear();
  buildTools();
  resetReasoning();
  reset();
}

void ChatPage::resetReasoning() {
  const auto &config = settings.current();
  defaultEffort = config.reasoningEffort;
  reasoning->populate(config.model, defaultEffort, picker->currentIndex() > 0);
}

void ChatPage::buildTools() {
  const int index = picker->currentIndex() - 1;
  tools =
      index >= 0 ? instanceTools(targets.at(index), edits) : QList<ToolSpec>{};
  hasBatchRecord = index >= 0 && hasConfigUndoRecord(targets.at(index));
  approvalPicker->setVisible(index >= 0);
  updateApprovals();
}

void ChatPage::reset() {
  history = {};
  question.clear();
  receipt->hide();
  messages->clear();
  messages->hide();
  welcome->show();
  column->setStretch(1, 1);
  column->setStretch(column->count() - 1, 1);
  welcome->setText(tools.isEmpty() ? tr("今天想聊点什么？")
                                   : tr("想对这个实例做些什么？"));
  notice->setText(tools.isEmpty()
                      ? tr("普通聊天不会读取游戏文件。选择实例后，可请助手检查日志或管理模组。")
                      : tr("助手的查询结果会发送给所选模型服务。请勿输入账号密码等隐私信息。"));
  notice->show();
  updateControls();
  input->setFocus();
}

void ChatPage::updateControls() {
  const bool idle = !active && !undoing;
  sessionButton->setEnabled(idle);
  input->setReadOnly(readOnlySession);
  approvalPicker->setEnabled(idle && !readOnlySession);
  const bool batch = undoPath.isEmpty() && (hasBatchRecord || !undoBatchRef.isEmpty());
  undoEdit->setText(batch ? tr("核对并撤销配置变更…") : tr("撤销上次文件操作…"));
  undoEdit->setVisible(!readOnlySession && (batch || !undoPath.isEmpty()) &&
                       picker->currentIndex() > 0);
  undoEdit->setEnabled(idle);
  clear->setEnabled(idle && (!messages->isEmpty() ||
                             approvalMode != ApprovalMode::AskEachTime ||
                             !automatic.isEmpty() || savedView || readOnlySession ||
                             !input->toPlainText().isEmpty()));
  choose->setEnabled(idle && !settings.busy());
  reasoning->setEnabled(idle && !readOnlySession && !settings.busy() &&
                        settings.configured() && reasoning->count() > 1);
  picker->setEnabled(idle && !targets.isEmpty());
  const bool selected = picker->currentIndex() > 0;
  picker->setLabelDrawingMode(selected
                                  ? QComboBox::LabelDrawingMode::UseDelegate
                                  : QComboBox::LabelDrawingMode::UseStyle);
  const auto hint = picker->currentData(Qt::ToolTipRole).toString();
  picker->setAccessibleDescription(selected ? picker->currentText() : hint);
  picker->setToolTip(selected || targets.isEmpty()
                         ? hint
                         : hint + "\n" + tr("选择要检查或管理的实例"));
  const bool draft = !input->toPlainText().trimmed().isEmpty();
  submit->setText(active                            ? tr("停止")
                  : draft && !settings.configured() ? tr("配置模型…")
                                                    : tr("发送"));
  submit->setEnabled(active || (idle && !readOnlySession &&
                                 !settings.busy() && draft));
}

void ChatPage::updateModelLabel() {
  const bool compact = window()->width() < 880;
  // 尚未配置模型时，窄窗优先留出「配置模型」按钮的空间。
  reasoning->setVisible(!compact || settings.configured());
  if (!settings.configured())
    return;
  const auto &name = settings.current().model.name;
  const int width = compact ? 120 : 196;
  auto label = choose->fontMetrics().elidedText(name, Qt::ElideRight, width);
  choose->setText(label.replace('&', "&&") + "  ▾");
}

void ChatPage::updateModel() {
  if (defaultEffort != settings.current().reasoningEffort)
    resetReasoning();
  input->setPlaceholderText(settings.configured()
                                ? tr("输入消息…")
                                : tr("先选择模型，再发送消息…"));
  choose->setAccessibleName(
      settings.configured() ? settings.current().model.name : QString{});
  updateModelLabel();
  if (settings.configured()) {
    const auto &model = settings.current().model;
    auto details = model.name + "\n" + model.baseUrl.toString();
    if (settings.temporary())
      details += tr(" · 仅在关闭启动器前有效");
    choose->setToolTip(Qt::convertFromPlainText(details));
  } else if (settings.busy()) {
    choose->setText(tr("正在读取模型设置…"));
    choose->setToolTip({});
  } else {
    const auto error = settings.loadError();
    choose->setText(error.isEmpty() ? tr("选择模型  ▾")
                                    : tr("检查模型设置  ▾"));
    choose->setToolTip(error.isEmpty() ? tr("打开 AI 助手设置")
                                       : Qt::convertFromPlainText(error));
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
  sessions.interrupt();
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
    scope->setMinimumHeight(0);
    approvalMenu->setCategories({});
    return;
  }
  for (const auto &entry : approvalOptions(targets.at(index))) {
    if (!entry.supported)
      automatic.remove(entry.category);
  }
  const bool autoAll = approvalMode == ApprovalMode::AutoApproveAll;
  QList<AssistantApprovalMenu::Category> categories;
  for (const auto &entry : approvalOptions(targets.at(index)))
    if (entry.supported)
      categories.append({int(entry.category), entry.label,
                         autoAll || automatic.contains(entry.category)});
  approvalMenu->setCategories(categories);
  scope->setText(autoAll               ? tr("实例助手 · 全部自动批准")
                 : automatic.isEmpty() ? tr("实例助手")
                                       : tr("实例助手 · %1 类操作自动批准")
                                             .arg(automatic.size()));
  scope->setMinimumHeight(scope->heightForWidth(scope->width()));
  approvalPicker->setToolTip(
      autoAll
          ? tr("本次对话会自动批准涉及隐私的读取、联网查询和修改操作，不再逐项确认。"
               "请只在信任该实例和模型时开启。") +
                (targets.at(index).historyExtensions
                    ? tr(" 单个世界恢复和使用绑定存储的同步仍需逐次确认。")
                    : QString{})
          : tr("默认会在读取敏感信息、联网或修改实例前询问。批准时可选择本次对话内不再询问同类操作。"));
  if (autoAll && std::ranges::any_of(tools, [](const ToolSpec &tool) {
        return tool.name == "config_batch";
      }))
    approvalPicker->setToolTip(approvalPicker->toolTip() +
                               tr(" 批量配置变更和撤销仍需逐次确认。"));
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
  case Approval::DownloadRead:
    details = tr("只读本次启动中已核实属于当前实例的下载。发送任务标识、类别、进度、"
                 "速度、尝试次数、可用操作和错误类别。文件名、地址和错误原文留在本机。");
    break;
  case Approval::StorageRead:
    details = tr("在本机统计当前实例所在游戏目录的空间用量，核对同目录下其他实例、"
                 "快照和历史记录的文件引用。仅发送汇总和匿名候选的类别、文件数和大小。"
                 "不访问云端，不删除文件。");
    break;
  case Approval::Logs:
    if (name == "diagnose_crash") {
      details = tr("读取本实例的 latest.log、crash-reports、launcher_log.txt 和 "
                   "hs_err_pid 报告的限长内容，结合退出状态、当前 Java、依赖、相关模组和"
                   "本轮已批准的 JVM 指标。只发送过滤后的结构化摘要，不发送日志原文。");
      break;
    }
    details = tr("读取游戏日志 latest.log 末尾的报错片段和相邻行。"
                 "自动过滤不一定能移除所有隐私信息。");
    break;
  case Approval::ReadFiles:
    if (name == "config_values")
      details = args.contains("path")
                    ? tr("只发送可编辑的配置键、类型、当前值、相对路径和文件摘要。自动过滤可能遗漏隐私信息。")
                    : tr("核对本实例最近一批配置的撤销记录，仅发送文件数、变更数、状态和引用。");
    else if (name == "list_config")
      details = tr("列出当前实例的配置、游戏选项和文档路径。");
    else if (name == "search_files")
      details = tr(
          "在允许读取的配置文件和文档中搜索文件名与正文，返回路径、摘要和匹配位置。");
    else
      details =
          tr("读取文件的相对路径、内容摘要和本次请求的文本。自动过滤不一定能移除所有隐私信息。");
    break;
  case Approval::ResourcePreview:
    details = tr("仅在本机检查当前实例的资源、世界、配置或历史快照。导入来源限此实例 zml/assistant-imports 中的 ZIP 或 mrpack。"
                 "只返回筛选后的名称、版本、标识和范围统计，不发送本地路径或文件内容。实际变更需要单独批准。");
    break;
  case Approval::ModImpact:
    details = tr("只在本机核对当前实例的模组清单、依赖或撤销记录。返回模组 ID、"
                 "版本、依赖关系和影响摘要，不发送文件路径或原文。");
    break;
  case Approval::VersionOnline:
    details = tr("通过下载中心获取 Minecraft 和所选加载器的版本清单，在本机筛选版本。"
                 "此次仅授权查询，安装和切换仍需单独批准。");
    break;
  case Approval::Runtime:
    details = name == "jni_threads"
                  ? tr("读取线程状态、过滤后的线程名和 Java "
                       "调用栈。抓取快照时游戏可能短暂停顿。")
                  : tr("采集 Java 内存、垃圾回收、线程和已加载类的统计信息。");
    break;
  case Approval::Online:
  case Approval::CurseForgeOnline:
    if (name == "resource_catalog" || name == "manage_resource") {
      details = tr("通过 %1 查询资源，发送公开关键词、资源类别、游戏版本或项目与发布 ID。"
                   "世界标识和名称只在本机用于定位。实际下载和安装需要另行批准。")
                    .arg(args["source"] == "curseforge" ? "CurseForge" : "Modrinth");
      break;
    }
    details = tr("查询兼容模组和所需前置时，将通过所选 %1 来源发送游戏版本、加载器及查询条件。")
                  .arg(args["source"] == "curseforge" ? "CurseForge" : "Modrinth");
    if (name == "manage_mod" || name == "mod_updates")
      details += "\n" + tr("检查会发送本实例相关的同源项目及版本 ID。");
    if (name == "manage_mod")
      details += "\n" + tr("此次只批准查询。安装或更新模组需要单独批准。");
    break;
  default:
    return respond(false);
  }
  details += tr("\n查询结果将发送至模型服务 %1。")
                 .arg(settings.current().model.baseUrl.host());
  if (!args.isEmpty())
    details.prepend(queryParameters(args) + "\n\n");
  if (*approval == Approval::VersionOnline)
    return showReview(tr("允许联网查询游戏版本？"), details, tr("允许联网查询"),
                      std::move(respond), approval);
  const bool online = *approval == Approval::Online || *approval == Approval::CurseForgeOnline;
  showReview(online ? tr("允许联网查询 %1？")
                          .arg(args["source"] == "curseforge" ? "CurseForge" : "Modrinth")
                    : tr("请确认 · %1").arg(tool->title),
             details, online ? tr("允许联网查询") : tr("允许读取"),
             std::move(respond), approval);
}

void ChatPage::confirm(const QString &title, const QString &details,
                       const QString &button, const QString &name,
                       const QJsonObject &args) {
  if (name == "control_download")
    receipt->hide();
  showReview(
      title, details, button,
      [this, agent = QPointer<Agent>(active),
       maintenance = name == "manage_sync" || name == "manage_instance",
       reply = active->reviewReply()](bool approved) {
        if (!agent || agent != active || !reply)
          return;
        if (approved) {
          question.clear();
          notice->setText(tr("正在执行已批准的操作…"));
          const int index = picker->currentIndex() - 1;
          if (maintenance && index >= 0 && index < targets.size()) {
            const auto read = targets.at(index).maintenanceProgress;
            if (read) {
              auto *timer = new QTimer(agent.data());
              connect(agent.data(), &Agent::reviewFinished, timer, [timer] {
                timer->stop();
                timer->deleteLater();
              });
              connect(timer, &QTimer::timeout, this, [this, agent, read] {
                if (!agent || agent != active || card) return;
                const auto text = read();
                if (!text.isEmpty()) notice->setText(text);
              });
              timer->start(750);
            }
          }
          notice->show();
        }
        reply(approved);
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
              : tr("批准只对本次请求有效。");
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
            tr("回答会发给所选模型，操作仍需另行批准。请勿填写隐私信息。"),
            tr("发送回答"),
            choices},
           [this, prompt, done = std::move(done)](bool accepted,
                                                  const QString &answer) {
             if (!active || !selectionValid()) {
               if (active)
                 active->cancel();
               return;
             }
             messages->appendMessage(AssistantTranscript::Speaker::Assistant,
                                     prompt, AssistantTranscript::Format::Plain);
             messages->appendMessage(AssistantTranscript::Speaker::User,
                                     accepted ? answer : tr("已跳过"));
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
        content.remember = tr("本次对话内自动批准以下操作\n%1").arg(entry.label);
  }
  auto *request = new AssistantCard(content, column->parentWidget());
  card = request;
  column->insertWidget(column->indexOf(composer), request);
  notice->hide();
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
  if (active || undoing || readOnlySession ||
      (undoPath.isEmpty() && undoBatchRef.isEmpty() && !hasBatchRecord) ||
      !selectionValid())
    return;
  // 本地撤销复用相同的快照检查和审阅逻辑，无须把文件或变更记录交给模型。
  const auto local =
      instanceTools(targets.at(picker->currentIndex() - 1), edits);
  const bool batch = undoPath.isEmpty();
  const auto edit = std::ranges::find(
      local, batch ? QStringLiteral("config_batch") : QStringLiteral("edit_config"),
      &ToolSpec::name);
  QJsonObject args{{"action", "undo"},
                   {batch ? "undoRef" : "path", batch ? undoBatchRef : undoPath}};
  std::optional<ToolSpec> lookup;
  if (batch && undoBatchRef.isEmpty()) {
    const auto query = std::ranges::find(
        local, QStringLiteral("config_values"), &ToolSpec::name);
    if (query == local.cend())
      return;
    lookup = *query;
  }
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
  (void)QtConcurrent::run([tool = *edit, lookup, args, token]() mutable
                              -> std::expected<ToolReview, QJsonObject> {
    if (lookup) {
      const auto record = lookup->invoke({}, token);
      if (record.contains("error"))
        return std::unexpected(record);
      args["undoRef"] = record["undoRef"].toString();
    }
    return tool.preview(args, token);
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
  const QLocale locale;
  if (outcome["kind"] == "instance" || outcome["kind"] == "sync")
    notice->hide();
  const auto status = outcome["status"].toString();
  const auto action = outcome["action"].toString();
  if (status == "submitted" && outcome["kind"] == "download") {
    receipt->setText(action == "pause" ? tr("已提交暂停请求，请在下载中心核对状态。")
                     : action == "resume" ? tr("已提交继续下载请求，请在下载中心核对状态。")
                                          : tr("已提交重试请求，请在下载中心核对状态。"));
  } else if (status == "applied") {
    const auto path = outcome["path"].toString();
    if (outcome["kind"] == "version") {
      const QMap<QString, QString> messages{
          {"jvm", tr("已保存本实例的 JVM 参数。")},
          {"native", tr("已保存本实例的 GraalVM 偏好。")},
          {"select_java", tr("已切换本实例的 Java 选择。")},
          {"install_java", tr("已安装或复用 Java %1 并为本实例选用。")
                               .arg(outcome["major"].toInt())},
          {"switch", tr("已切换本实例的托管版本。")},
          {"install", tr("已安装并切换本实例的游戏版本。")},
          {"repair", tr("已修复依赖并重新校验。")}};
      auto message = messages.value(action);
      if (action == "repair" && outcome["localClientMismatch"].toBool())
        message = tr("已修复其余依赖。保留了与清单不符的本地客户端 JAR，请自行核对。");
      const int required = outcome["requiredMajor"].toInt();
      if ((action == "install" || action == "switch") && required > 0) {
        QStringList allowed;
        for (const auto &value : outcome["allowedMajors"].toArray())
          allowed.append(QString::number(value.toInt()));
        message += allowed.isEmpty() ? tr(" 启动前请检查 Java %1 或更高版本。").arg(required)
                                    : tr(" 启动前请检查 Java %1。").arg(allowed.join(" / "));
      }
      receipt->setText(message);
    } else if (outcome["kind"] == "run") {
      receipt->setText(action == "start"
                           ? tr("已提交启动请求，可在首页查看进度。")
                           : tr("已请求停止游戏。可在「运行管理」查看退出状态。"));
    } else if (outcome["kind"] == "worldSnapshot") {
      receipt->setText(tr("已备份单个世界。可在「首页 → 复制、备份与存档」查看快照。"));
    } else if (outcome["kind"] == "resource") {
      receipt->setText(action == "enable" ? tr("已启用资源。")
                       : action == "disable" ? tr("已禁用资源。")
                       : action == "import" ? tr("已导入资源。")
                                            : tr("已安装资源。"));
      emit instanceResourcesChanged(picker->currentData().toString());
    } else if (outcome["kind"] == "instance") {
      if (action == "restore") {
        undoPath.clear();
        undoBatchRef.clear();
        hasBatchRecord = false;
        edits = createFileEdits();
        if (outcome["scope"] == "oneWorld")
          receipt->setText(outcome["created"].toBool()
              ? tr("已恢复到新世界目录。其他存档和实例设置保持不变。")
              : tr("已恢复一个世界。可在「首页 → 复制、备份与存档」找回原进度。"));
        else if (outcome["scope"] == "configuration")
          receipt->setText(tr("已回滚配置修订版，保留了当前世界和截图。"));
        else
          receipt->setText(tr("已恢复实例。可在「首页 → 复制、备份与存档」查看恢复前的快照或配置修订版。"));
      } else if (action == "copy")
        receipt->setText(
            tr("已复制为独立实例 · %1").arg(outcome["newName"].toString()));
      else
        receipt->setText(action == "configuration" ? tr("已创建配置修订版。")
                                                   : tr("已创建实例快照。"));
    } else if (outcome["kind"] == "sync") {
      if (action == "preview" && outcome["needsRevisionChoice"].toBool())
        receipt->setText(tr("发现多个存储端版本。请先选择版本再预览，尚未同步。"));
      else if (action == "preview")
        receipt->setText(
            tr("已完成同步预览，共 %1 组变更，%2 组冲突。尚未同步。")
                .arg(locale.toString(outcome["groups"].toInteger()),
                     locale.toString(outcome["conflicts"].toInteger())));
      else if (action == "trust_mods")
        receipt->setText(tr("已确认此计划中的模组来源。同步仍需单独批准。"));
      else if (outcome["baselineOnly"].toBool())
        receipt->setText(tr("已记录同步基线，未传输实例内容。"));
      else {
        const auto dataSize = [&locale](qint64 bytes) {
          // 与同步预览一致，避免系统字节名称混入界面或出现 “1 bytes”。
          if (bytes >= 0 && bytes < 1024)
            return locale.toString(bytes) + QStringLiteral(" B");
          return locale.formattedDataSize(bytes);
        };
        receipt->setText(
            tr("同步完成。上传 %1，下载 %2。")
                .arg(dataSize(outcome["uploadBytes"].toInteger()),
                     dataSize(outcome["downloadBytes"].toInteger())) +
            (outcome["preservedCopy"].toBool() ? tr(" 已保留旧文件或冲突副本。")
                                               : QString{}) +
            (outcome["receivedManifest"].toBool()
                 ? tr(" 已另存版本清单，运行版本未更改。")
                 : QString{}));
      }
    } else if (outcome["kind"] == "configBatch") {
      undoPath.clear();
      undoBatchRef = outcome["undoRef"].toString();
      hasBatchRecord = !undoBatchRef.isEmpty();
      const auto files = locale.toString(outcome["files"].toInteger());
      receipt->setText(action == "undo"
                           ? tr("已撤销配置变更，恢复了 %1 个文件。").arg(files)
                           : tr("已保存 %1 个配置文件，可在本机撤销本批变更。").arg(files));
    } else if (path.isEmpty()) {
      const auto id =
          outcome["modId"].toString(outcome["projectId"].toString());
      const auto label = action == "enable"      ? tr("已启用")
                         : action == "disable"   ? tr("已禁用")
                         : action == "uninstall" ? tr("已卸载")
                         : action == "update"    ? tr("已更新")
                                                 : tr("已安装");
      if (action == "undo_update")
        receipt->setText(tr("已撤销上一次模组安装或更新。"));
      else if (action == "repair_dependencies")
        receipt->setText(tr("已补装缺失的必需前置。"));
      else if (action == "update" && outcome["selected"].toInteger() > 1)
        receipt->setText(
            tr("已更新 %1 个模组及所需前置。")
                .arg(locale.toString(outcome["selected"].toInteger())));
      else
        receipt->setText(label + " · " + id);
      emit instanceModsChanged(picker->currentData().toString());
    } else {
      undoBatchRef.clear();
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
  else {
    const auto error = outcome["error"].toString();
    receipt->setText(error.isEmpty() ? tr("操作未完成。")
                                     : tr("操作未完成 · %1").arg(error));
  }
  receipt->setMinimumHeight(receipt->heightForWidth(receipt->width()));
  receipt->show();
  updateControls();
}

void ChatPage::send() {
  if (active || undoing || settings.busy())
    return;
  if (!settings.configured())
    return configure();
  const auto previous = picker->currentData();
  reloadInstances();
  if (previous != picker->currentData() || readOnlySession || !sessions.selected())
    return;
  if (!sessions.selected()->scope.matches(ChatModelRef::from(settings), sessionTarget()))
    return restoreSession();
  auto next = history;
  question = input->toPlainText().trimmed();
  if (question.isEmpty() || !next.append({Role::User, question}))
    return;
  active = new Agent(settings.current().model, this);
  active->setRefreshPool(settings.refreshPool());
  auto feed = std::make_shared<AssistantToolFeed>(*messages,
                                                  history.messages().size());
  feed->canNavigate = bool(navigation);
  for (const auto &tool : std::as_const(tools))
    feed->titles.insert(tool.name, tool.title);
  const auto sync = [this, feed, agent = QPointer<Agent>(active)] {
    if (agent && agent == active)
      feed->sync(agent->history());
  };
  connect(active, &Agent::toolCallChanged, this,
          [this, feed, sync](const QUuid &message, const QString &call,
                             const QString &name, const QString &status,
                             const QString &task) {
            sync();
            feed->progress(message, call, name, status, task);
            if (status == "declared" || status == "running")
              notice->hide();
          });
  // Agent 在报告终态后才整批写入结果。排队读取必须复核所属轮次。
  connect(active, &Agent::toolCallChanged, this, sync, Qt::QueuedConnection);
  connect(active, &Agent::finished, this, sync);
  connect(active, &Agent::failed, this, sync);
  connect(active, &Agent::canceled, this, sync);
  connect(active, &Agent::reviewFinished, this, &ChatPage::showResult);
  auto options = settings.current().options();
  options.reasoningEffort = reasoning->currentData().toString();
  options.sessionId = sessions.selectedId();
  if (picker->currentIndex() > 0) {
    options.context.foreground = instanceInstructions();
    options.stillSelected = [this] { return selectionValid(); };
    options.authorize = [this, feed](const QString &name,
                                     const QJsonObject &args,
                                     ApprovalReply respond) {
      approveQuery(name, args, [feed, respond = std::move(respond)](bool ok) {
        feed->decided(ok);
        respond(ok);
      });
    };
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
    const auto &selected = targets.at(picker->currentIndex() - 1);
    const bool canRestore = selected.changeInstance || !selected.versionExtensions.isEmpty();
    if (canRestore)
      connect(
          active, &Agent::reviewFinished, this,
          [this, bindings, selected = targets.at(picker->currentIndex() - 1)](
              const QJsonObject &result) {
            const bool synced = result["kind"] == "sync" && result["action"] == "apply";
            if (result["status"] != "applied" ||
                (!synced && result["kind"] != "version" &&
                 !(result["kind"] == "instance" && result["action"] == "restore")))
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
      if (canRestore && (tool.run || tool.prepare || tool.name == "diagnose_crash" ||
                         tool.name == "jni_metrics" || tool.name == "version_catalog" ||
                         tool.name == "version_status" || tool.name == "download_tasks" ||
                         tool.name == "storage_preview")) {
        bindings->insert(tool.name, tool);
        if (tool.run)
          tool.run = [bindings, name = tool.name](const auto &args,
                                                  auto token) {
            return bindings->value(name).invoke(args, token);
          };
        else if (tool.query)
          tool.query = [bindings, name = tool.name](QObject *owner,
                                                   const QJsonObject &args,
                                                   std::stop_token token,
                                                   ToolCompletion done) {
            bindings->value(name).invokeAsync(owner, args, token, std::move(done));
          };
        else
          tool.prepare = [bindings, name = tool.name](const auto &args,
                                                      auto token) {
            return bindings->value(name).preview(args, token);
          };
      }
      if (!tool.install(*active) ||
          ((tool.name == "jni_metrics" || tool.name == "version_catalog") &&
           !active->addTaskAlias(tool.name))) {
        endReply(tr("无法加载实例工具，请重试。"));
        return;
      }
    }
  }
  if (!checkSession(sessions.begin(sessions.selectedId(), next.messages().last(),
                                   ChatModelRef::from(settings)))) {
    discardReply();
    updateControls();
    return;
  }
  draftSaver.stop();
  savedView = false;
  connect(active, &Agent::reviewRequested, this, &ChatPage::confirm);
  connect(active, &Agent::textDelta, this, [this](const QString &delta) {
    notice->hide();
    messages->appendDelta(delta);
  });
  connect(active, &Agent::finished, this, [this](const QString &text) {
    messages->finishMessage(text);
    history = active->history();
    const auto recorded = sessions.finish(sessions.selectedId(), history,
                                          ChatModelRef::from(settings));
    endReply({});
    checkSession(recorded);
  });
  connect(active, &Agent::failed, this,
          [this](const QString &reason) { endReply(reason); });
  connect(active, &Agent::canceled, this,
          [this] { endReply(tr("已停止"), true); });
  if (!active->start(std::move(next), std::move(options))) {
    endReply(tr("无法发送请求，请检查模型设置和网络连接"));
    return;
  }
  column->setStretch(1, 0);
  column->setStretch(column->count() - 1, 0);
  welcome->hide();
  messages->show();
  messages->appendMessage(AssistantTranscript::Speaker::User, question);
  messages->scrollToLatest();
  notice->setText(tr("等待模型回复…"));
  notice->show();
  input->clear();
  updateControls();
}

void ChatPage::endReply(const QString &error, bool canceled) {
  active->deleteLater();
  sessions.interrupt();
  active = nullptr;
  dismissCard();
  notice->hide();
  if (!error.isEmpty()) {
    messages->interruptReply(
        tr("%1\n本轮未加入上下文，下次提问时模型看不到这轮对话。").arg(error),
        canceled);
    welcome->hide();
    messages->show();
    if (input->toPlainText().isEmpty())
      input->setPlainText(question);
  }
  reloadInstances();
  question.clear();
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
  if (event->type() == QEvent::Resize && watched == window() && isVisible())
    updateToolbar();
  // 滚动页按最小尺寸布局，换行后为状态和回执留出完整高度。
  if (event->type() == QEvent::Resize &&
      (watched == scope || watched == receipt)) {
    auto *label = static_cast<QLabel *>(watched);
    label->setMinimumHeight(label->heightForWidth(label->width()));
  }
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
