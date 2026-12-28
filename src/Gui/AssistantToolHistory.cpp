#include "Gui/AssistantTranscript.hpp"
#include <QClipboard>
#include <QGuiApplication>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLocale>
#include <QScrollBar>
#include <QSet>
#include <QStyle>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <optional>
#include <utility>

namespace {
using State = AssistantTranscript::ToolState;

bool pending(State state) {
  return state == State::Queued || state == State::AwaitingApproval ||
         state == State::AwaitingAnswer || state == State::Running ||
         state == State::Waiting;
}

QString description(State state) {
  switch (state) {
  case State::Queued:
    return AssistantTranscript::tr("排队中");
  case State::AwaitingApproval:
    return AssistantTranscript::tr("等待批准");
  case State::AwaitingAnswer:
    return AssistantTranscript::tr("等待你的回答");
  case State::Running:
    return AssistantTranscript::tr("运行中");
  case State::Waiting:
    return AssistantTranscript::tr("等待结果");
  case State::Submitted:
    return AssistantTranscript::tr("已提交");
  case State::Succeeded:
    return AssistantTranscript::tr("成功");
  case State::Declined:
    return AssistantTranscript::tr("已拒绝");
  case State::Skipped:
    return AssistantTranscript::tr("已跳过");
  case State::Failed:
    return AssistantTranscript::tr("失败");
  case State::Canceled:
    return AssistantTranscript::tr("已取消");
  case State::Interrupted:
    return AssistantTranscript::tr("已中断");
  }
  return {};
}

State outcome(const QJsonObject &object) {
  const auto status = object["status"].toString();
  if (status == "declined" || status == "denied")
    return State::Declined;
  if (status == "skipped")
    return State::Skipped;
  if (status == "canceled" || status == "cancelled")
    return State::Canceled;
  if (status == "interrupted")
    return State::Interrupted;
  if (status == "failed" || status == "error" || object.contains("error") ||
      object["ok"] == false)
    return State::Failed;
  if (status == "submitted" || object["requestSubmitted"].toBool() ||
      object["completed"] == false)
    return State::Submitted;
  return State::Succeeded;
}

// 字段名和字段值按单行展示。显式标出换行和双向排版控制符，原始内容仍可复制。
QString visibleText(QString text) {
  QString out;
  qsizetype from = 0;
  for (qsizetype i = 0; i < text.size(); ++i) {
    const auto ch = text.at(i);
    if (ch.category() != QChar::Other_Control && ch != u'\u061c' &&
        ch != u'\u200e' && ch != u'\u200f' &&
        !(ch >= u'\u2028' && ch <= u'\u202e') &&
        !(ch >= u'\u2066' && ch <= u'\u2069'))
      continue;
    out += QStringView(text).sliced(from, i - from);
    out += QStringLiteral("\\u%1").arg(ushort(ch.unicode()), 4, 16, QChar('0'));
    from = i + 1;
  }
  if (!from)
    return text;
  out += QStringView(text).sliced(from);
  return out;
}

QString scalar(const QJsonValue &value) {
  const auto bytes =
      QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
  return visibleText(QString::fromUtf8(bytes.sliced(1, bytes.size() - 2)));
}

// 树只在展开时创建。限制深度和行数，避免深层数组在 GUI 线程生成大量控件。
bool populate(QTreeWidgetItem *parent, const QJsonValue &value, int &budget,
              int depth = 0) {
  bool truncated = false;
  const auto add = [&](const QString &key, const QJsonValue &item) {
    const bool nested = item.isArray() || item.isObject();
    const auto count =
        item.isArray() ? item.toArray().size() : item.toObject().size();
    const auto display =
        nested ? AssistantTranscript::tr("%1 项").arg(QLocale().toString(count))
               : scalar(item);
    auto *row = new QTreeWidgetItem(parent, {visibleText(key), display});
    --budget;
    if (nested && count) {
      if (depth < 7)
        truncated |= populate(row, item, budget, depth + 1);
      else
        truncated = true;
    }
  };
  if (value.isObject()) {
    const auto object = value.toObject();
    for (auto it = object.begin(); it != object.end(); ++it) {
      if (!budget)
        return true;
      add(it.key(), it.value());
    }
  } else {
    const auto array = value.toArray();
    for (qsizetype i = 0; i < array.size(); ++i) {
      if (!budget)
        return true;
      add(QStringLiteral("[%1]").arg(i), array.at(i));
    }
  }
  return truncated;
}

class CallRow final : public QFrame {
public:
  CallRow(const AssistantTranscript::Call &call, int number, QWidget *parent)
      : QFrame(parent), column(new QVBoxLayout(this)),
        toggle(new QToolButton(this)), badge(new QLabel(this)) {
    setObjectName("toolCall");
    setProperty("toolCallId", call.id);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(5);
    auto *row = new QHBoxLayout;
    column->addLayout(row);
    toggle->setObjectName("toggleToolResult");
    toggle->setArrowType(Qt::RightArrow);
    toggle->setCheckable(true);
    toggle->setEnabled(false);
    toggle->setAccessibleName(AssistantTranscript::tr("展开或收起工具结果"));
    connect(toggle, &QToolButton::toggled, this, [this](bool open) {
      toggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
      if (open && !details && result)
        buildDetails();
      if (details)
        details->setVisible(open);
    });
    row->addWidget(toggle);
    auto *name = new QLabel(this);
    name->setTextFormat(Qt::PlainText);
    name->setWordWrap(true);
    name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    name->setText(QStringLiteral("%1 · %2").arg(number).arg(call.title));
    row->addWidget(name, 1);
    using enum AssistantTranscript::Destination;
    if (call.destination != None) {
      open = new QToolButton(this);
      open->setObjectName("openToolDestination");
      open->setText(call.destination == Downloads
                        ? AssistantTranscript::tr("下载中心")
                    : call.destination == Snapshots
                        ? AssistantTranscript::tr("查看快照")
                        : AssistantTranscript::tr("查看实例"));
      open->hide();
      row->addWidget(open);
    }
    badge->setObjectName("toolCallState");
    badge->setTextFormat(Qt::PlainText);
    row->addWidget(badge);
    showState(State::Queued);
  }

  void progress(State next, const QString &id) {
    // 后台查询先回填提交凭据，之后只有同一任务的真实终态可以更新它。
    const bool backgroundFinished = state == State::Submitted &&
                                    !task.isEmpty() && task == id &&
                                    !pending(next);
    if (!pending(state) && !backgroundFinished)
      return;
    if (!id.isEmpty())
      task = id;
    showState(next);
  }

  void complete(const QString &value) {
    if (result)
      return;
    // 仅展示回填到模型历史的结果，不保留参数、请求头、预览或执行闭包。
    const auto json = value.size() <= 65536
                          ? QJsonDocument::fromJson(value.toUtf8())
                          : QJsonDocument{};
    if (json.isNull()) {
      result = QJsonDocument(QJsonObject{
          {"error", AssistantTranscript::tr(
                        "无法显示结果。返回的内容过长或 JSON 格式无效。")}});
    } else {
      result = json;
    }
    const auto reported = outcome(result->object());
    if (pending(state) ||
        (state == State::Succeeded && reported != State::Submitted))
      showState(reported);
    toggle->setEnabled(true);
    if (open)
      open->setVisible(state != State::Declined && state != State::Skipped);
  }

  State state = State::Queued;
  QToolButton *open = nullptr;

private:
  void showState(State next) {
    state = next;
    setProperty("toolState", int(state));
    badge->setText(description(state));
    const auto tone = state == State::Succeeded ? "success"
                      : state == State::Failed  ? "failure"
                      : pending(state)          ? "active"
                                                : "quiet";
    if (badge->property("tone").toString() != tone) {
      badge->setProperty("tone", tone);
      badge->style()->unpolish(badge);
      badge->style()->polish(badge);
    }
  }

  void buildDetails() {
    details = new QWidget(this);
    auto *box = new QVBoxLayout(details);
    box->setContentsMargins(10, 0, 10, 8);
    auto *row = new QHBoxLayout;
    auto *caption = new QLabel(details);
    caption->setTextFormat(Qt::PlainText);
    caption->setWordWrap(true);
    caption->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    caption->setText(task.isEmpty()
                         ? AssistantTranscript::tr("工具结果")
                         : AssistantTranscript::tr("任务 · %1").arg(task));
    row->addWidget(caption, 1);
    auto *copy = new QToolButton(details);
    copy->setObjectName("copyToolResult");
    copy->setText(AssistantTranscript::tr("复制结果（JSON）"));
    connect(copy, &QToolButton::clicked, this, [this] {
      QGuiApplication::clipboard()->setText(
          QString::fromUtf8(result->toJson(QJsonDocument::Compact)));
    });
    row->addWidget(copy);
    box->addLayout(row);
    auto *tree = new QTreeWidget(details);
    tree->setObjectName("toolResult");
    tree->setAccessibleName(AssistantTranscript::tr("工具返回的结构化数据"));
    tree->setHeaderLabels(
        {AssistantTranscript::tr("字段"), AssistantTranscript::tr("值")});
    tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tree->setUniformRowHeights(true);
    tree->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    tree->header()->setStretchLastSection(false);
    tree->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    tree->header()->setMinimumSectionSize(50);
    tree->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    int budget = 256;
    const auto data = result->isArray() ? QJsonValue(result->array())
                                        : QJsonValue(result->object());
    const bool truncated = populate(tree->invisibleRootItem(), data, budget);
    if (tree->topLevelItemCount() == 0)
      new QTreeWidgetItem(
          tree, {AssistantTranscript::tr("未返回内容"), scalar(data)});
    if (truncated)
      new QTreeWidgetItem(
          tree,
          {AssistantTranscript::tr("只显示部分结果"),
           AssistantTranscript::tr("点击「复制结果（JSON）」可获取完整内容")});
    const int lines = qBound(2, 256 - budget, 6);
    tree->ensurePolished();
    tree->setFixedHeight(lines * tree->sizeHintForRow(0) +
                         tree->header()->sizeHint().height() + 2 * tree->frameWidth() +
                         tree->horizontalScrollBar()->sizeHint().height());
    box->addWidget(tree);
    column->addWidget(details);
  }

  QVBoxLayout *column;
  QToolButton *toggle;
  QLabel *badge;
  QString task;
  std::optional<QJsonDocument> result;
  QWidget *details = nullptr;
};
} // namespace

class AssistantTranscript::ToolHistory final : public QFrame {
public:
  ToolHistory(const QUuid &batch, const QList<Call> &calls, QWidget *parent)
      : QFrame(parent), summary(new QLabel(this)) {
    setObjectName("toolHistory");
    setProperty("toolMessageId", batch);
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(16, 10, 16, 10);
    column->setSpacing(5);
    auto *header = new QHBoxLayout;
    auto *toggle = new QToolButton(this);
    toggle->setObjectName("toggleToolHistory");
    toggle->setCheckable(true);
    toggle->setText(
        AssistantTranscript::tr("工具调用（%1 次）").arg(calls.size()));
    toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    header->addWidget(toggle);
    header->addStretch();
    summary->setObjectName("toolHistorySummary");
    summary->setTextFormat(Qt::PlainText);
    header->addWidget(summary);
    column->addLayout(header);
    auto *body = new QWidget(this);
    auto *rows = new QVBoxLayout(body);
    rows->setContentsMargins(4, 0, 4, 0);
    rows->setSpacing(4);
    for (const auto &call : calls) {
      auto *row = new CallRow(call, entries.size() + 1, body);
      entries.insert(call.id, row);
      rows->addWidget(row);
    }
    column->addWidget(body);
    connect(toggle, &QToolButton::toggled, this,
            [this, body, toggle](bool open) {
              toggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
              body->setVisible(open);
              summary->setVisible(!open || entries.size() > 1);
            });
    toggle->setChecked(true);
    updateSummary();
  }

  void updateSummary() {
    int active = 0, failed = 0, success = 0;
    for (const auto *row : std::as_const(entries)) {
      active += pending(row->state);
      failed += row->state == State::Failed;
      success += row->state == State::Succeeded;
    }
    if (entries.size() == 1)
      summary->setText(description(entries.constBegin().value()->state));
    else if (active)
      summary->setText(AssistantTranscript::tr("%1 项进行中").arg(active));
    else if (failed)
      summary->setText(AssistantTranscript::tr("%1 项失败").arg(failed));
    else
      summary->setText(AssistantTranscript::tr("成功 %1 项，共 %2 项")
                           .arg(success)
                           .arg(entries.size()));
  }

  QHash<QString, CallRow *> entries;
  QLabel *summary;
};

void AssistantTranscript::beginTools(const QUuid &batch,
                                     const QString &preamble,
                                     const QList<Call> &calls) {
  if (batch.isNull() || histories.contains(batch) || calls.isEmpty())
    return;
  QSet<QString> ids;
  for (const auto &call : calls) {
    if (call.id.isEmpty() || ids.contains(call.id))
      return;
    ids.insert(call.id);
  }
  finishMessage(preamble);
  auto *group = new ToolHistory(batch, calls, widget());
  for (const auto &call : calls) {
    if (auto *button = group->entries.value(call.id)->open)
      connect(button, &QToolButton::clicked, this,
              [this, destination = call.destination] { emit navigate(destination); });
  }
  // 用户主动展开历史时保留当前阅读位置，避免结果把刚点击的标题推离视口。
  for (auto *toggle : group->findChildren<QToolButton *>())
    connect(toggle, &QToolButton::pressed, this, [this, toggle] {
      if (!toggle->isChecked())
        follow = false;
    });
  histories.insert(batch, group);
  column->addWidget(group);
}

void AssistantTranscript::setToolState(const QUuid &batch, const QString &call,
                                       ToolState state, const QString &task) {
  if (auto *group = histories.value(batch)) {
    if (auto *row = group->entries.value(call)) {
      row->progress(state, task);
      group->updateSummary();
    }
  }
}

void AssistantTranscript::finishTool(const QUuid &batch, const QString &call,
                                     const QString &result) {
  if (auto *group = histories.value(batch)) {
    if (auto *row = group->entries.value(call)) {
      row->complete(result);
      group->updateSummary();
    }
  }
}

void AssistantTranscript::interruptReply(const QString &notice, bool canceled) {
  for (auto *group : std::as_const(histories)) {
    for (auto *row : std::as_const(group->entries))
      row->progress(canceled ? State::Canceled : State::Interrupted, {});
    group->updateSummary();
  }
  appendMessage(Speaker::Notice, notice);
}
