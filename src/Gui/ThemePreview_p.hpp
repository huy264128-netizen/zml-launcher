#pragma once

#include "Gui/MainWindow.hpp"
#include "LauncherIcon_p.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QGraphicsProxyWidget>
#include <QGraphicsView>
#include <QHelpEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QStackedWidget>
#include <QTabBar>
#include <QTextDocument>
#include <QTextLayout>
#include <QToolTip>
#include <QVBoxLayout>

// Qt 提示框不会自动拆分长单词。仅在显示副本中每 36 个连续非空白字素
// 插入一个可选断行点，避免长文件名或标识比屏幕还宽。
inline QString themeToolTip(QString text) {
  // 普通空格允许自然换行，旧版 QSS 文件名中的连续空格仍逐个显示。
  for (qsizetype i = 1; i < text.size(); ++i)
    if (text.at(i - 1) == ' ' && text.at(i) == ' ')
      text[i - 1] = QChar::Nbsp;
  static const QRegularExpression run(R"(((?:(?=\S)\X){36})(?=\S))");
  return Qt::convertFromPlainText(
      text.replace(run, QStringLiteral("\\1\u200b")), Qt::WhiteSpaceNormal);
}

// 导入包中的名称、标识和预览消息可能没有断词空格。只在绘制时折行或
// 省略，保留 QLabel 的完整纯文本，避免隐藏页也撑宽整个预览。
class ThemeTextLabel final : public QLabel {
public:
  enum Mode { Wrap, Title, Description, Status };
  explicit ThemeTextLabel(Mode mode = Wrap) : mode(mode) {
    setTextFormat(Qt::PlainText);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    setWordWrap(mode != Title);
    if (mode == Description || mode == Status)
      setMaximumHeight(fontMetrics().height() * 2 + 4);
  }

  int heightForWidth(int width) const override {
    if (width <= 0 || !wordWrap() || width >= minimumSizeHint().width())
      return QLabel::heightForWidth(width);
    return fontMetrics()
        .boundingRect(QRect(0, 0, width, 0), Qt::TextWrapAnywhere, text())
        .height();
  }

protected:
  bool event(QEvent *event) override {
    if (event->type() == QEvent::ToolTip && mode == Status &&
        heightForWidth(width()) > height()) {
      auto *help = static_cast<QHelpEvent *>(event);
      QToolTip::showText(help->globalPos(), themeToolTip(text()), this);
      return true;
    }
    return QLabel::event(event);
  }

  void paintEvent(QPaintEvent *event) override {
    const auto area = contentsRect();
    const bool tooTall =
        wordWrap() && heightForWidth(area.width()) > area.height();
    if (!tooTall && area.width() >= minimumSizeHint().width())
      return QLabel::paintEvent(event);
    QFrame::paintEvent(event);
    QPainter painter(this);
    auto visible = text();
    int flags = int(alignment());
    if (mode == Wrap || (mode == Status && !tooTall)) {
      flags |= Qt::TextWrapAnywhere;
    } else if (mode == Status) {
      // 特别长的文件名或标识只省略中间部分，保留操作结果及末尾说明。
      visible =
          fontMetrics().elidedText(visible, Qt::ElideMiddle, area.width());
    } else {
      const auto fm = fontMetrics();
      QString first;
      if (mode == Description && area.height() >= 2 * fm.height()) {
        QTextLayout layout(visible, font(), this);
        QTextOption option;
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        layout.setTextOption(option);
        layout.beginLayout();
        auto line = layout.createLine();
        if (line.isValid()) {
          line.setLineWidth(area.width());
          first = visible.left(line.textLength()).trimmed() + '\n';
          visible.remove(0, line.textLength());
        }
        layout.endLayout();
      }
      visible = first + fm.elidedText(visible, Qt::ElideRight, area.width());
    }
    style()->drawItemText(&painter, area, flags, palette(), isEnabled(),
                          visible, foregroundRole());
  }

private:
  const Mode mode;
};

// 清空子控件的样式表仍会继承主窗 QSS。仅在有样式的主窗中预览原生控件时，
// 用独立场景承载同一组示例控件，保留交互和输入，外层滚动仍由 QScrollArea 处理。
class NativePreviewView final : public QGraphicsView {
public:
  explicit NativePreviewView(QWidget *sample) {
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setScene(new QGraphicsScene(this));
    proxy = scene()->addWidget(sample);
    sample->show();
  }

protected:
  void resizeEvent(QResizeEvent *event) override {
    QGraphicsView::resizeEvent(event);
    proxy->resize(viewport()->size());
    setSceneRect(proxy->geometry());
  }

private:
  QGraphicsProxyWidget *proxy;
};

// 仅使用本地示例数据。所有控件属于这个子树，不连接启动、账号或网络服务。
class ThemePreview final : public QWidget {
  Q_DECLARE_TR_FUNCTIONS(ThemePreview)

public:
  ThemePreview() {
    setObjectName("launcherWindow");
    setAttribute(Qt::WA_StyledBackground);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto *bar = new QWidget(this);
    bar->setObjectName("launcherBar");
    bar->setAttribute(Qt::WA_StyledBackground);
    auto *navigation = new QHBoxLayout(bar);
    navigation->setContentsMargins(8, 8, 8, 8);
    auto *tabs = new QTabBar(bar);
    tabs->setObjectName("launcherTabs");
    tabs->setAccessibleName(tr("预览导航"));
    tabs->setExpanding(false);
    tabs->setUsesScrollButtons(true);
    tabs->addTab(tr("首页"));
    tabs->addTab(tr("助手"));
    tabs->addTab(tr("设置"));
    navigation->addWidget(tabs);
    layout->addWidget(bar);
    auto *pages = new QStackedWidget(this);
    pages->setObjectName("launcherPages");
    pages->addWidget(home());
    pages->addWidget(chat());
    pages->addWidget(settings());
    connect(tabs, &QTabBar::currentChanged, pages,
            &QStackedWidget::setCurrentIndex);
    layout->addWidget(pages, 1);
    for (auto *button : findChildren<QPushButton *>())
      button->setAutoDefault(false);
  }

  void setBackdrop(QColor color) {
    backdrop = color;
    update();
  }

  void setIconTheme(const ThemeColors *colors) {
    const auto icon = LauncherIcon::preview(LauncherIcon::Instance, colors, this);
    for (int row = 0; row < instances->count(); ++row)
      instances->item(row)->setIcon(icon);
    // 候选样式的行距、图标尺寸和平台字体都会影响列表的实际高度。
    instances->ensurePolished();
    instances->setFixedHeight(instances->sizeHintForRow(0) * instances->count() +
                              instances->contentsMargins().top() +
                              instances->contentsMargins().bottom());
  }

private:
  QColor backdrop;
  void paintEvent(QPaintEvent *event) override {
    QWidget::paintEvent(event);
    if (backdrop.isValid())
      QPainter(this).fillRect(rect(), backdrop);
  }

  QListWidget *instances = nullptr;

  static QLabel *label(const QString &text, const QString &name = {}) {
    auto *result = new QLabel(text);
    result->setTextFormat(Qt::PlainText);
    result->setWordWrap(true);
    result->setObjectName(name);
    return result;
  }

  QWidget *home() {
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(16, 14, 16, 14);
    auto *title = new QHBoxLayout;
    title->addWidget(label(tr("游戏实例"), "resourceSectionHeading"));
    title->addStretch();
    auto *search = new QLineEdit;
    search->setPlaceholderText(tr("搜索示例实例"));
    search->setAccessibleName(search->placeholderText());
    title->addWidget(search, 2);
    layout->addLayout(title);
    instances = new QListWidget;
    instances->setObjectName("previewInstances");
    instances->setAccessibleName(tr("示例实例"));
    instances->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    instances->addItems({tr("生存世界"), tr("创造模式"), tr("测试存档")});
    instances->setCurrentRow(0);
    layout->addWidget(instances);
    connect(search, &QLineEdit::textChanged, instances,
            [list = instances](const QString &query) {
              for (int row = 0; row < list->count(); ++row)
                list->item(row)->setHidden(!list->item(row)->text().contains(
                    query, Qt::CaseInsensitive));
            });
    auto *task = new QFrame;
    task->setObjectName("downloadTaskCard");
    auto *taskLayout = new QVBoxLayout(task);
    taskLayout->setContentsMargins(12, 12, 12, 12);
    auto *info = new QHBoxLayout;
    info->addWidget(label(tr("游戏资源"), "downloadTaskTitle"));
    info->addStretch();
    auto *state = label(tr("下载中"), "downloadTaskStatus");
    info->addWidget(state);
    taskLayout->addLayout(info);
    auto *progress = new QProgressBar;
    progress->setAccessibleName(tr("示例进度"));
    progress->setValue(65);
    taskLayout->addWidget(progress);
    layout->addWidget(task);
    auto *launch = new QPushButton(tr("启动游戏"));
    launch->setObjectName("launchGame");
    launch->setProperty("stopMode", false);
    connect(launch, &QPushButton::clicked, progress, [progress, state] {
      progress->setValue(progress->value() == 100 ? 65 : 100);
      state->setText(progress->value() == 100 ? tr("已完成") : tr("下载中"));
    });
    layout->addWidget(launch);
    layout->addStretch();
    return page;
  }

  static QWidget *chat() {
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(16, 14, 16, 14);
    auto *card = new QFrame;
    card->setObjectName("chatAssistantMessage");
    auto *content = new QVBoxLayout(card);
    content->addWidget(label(tr("助手"), "chatSpeaker"));
    content->addWidget(label(tr("可以在这里试试消息气泡和输入框。")));
    layout->addWidget(card);
    auto *reply = new QFrame;
    reply->setObjectName("chatUserMessage");
    auto *body = new QVBoxLayout(reply);
    auto *message = new ThemeTextLabel;
    message->setText(tr("预览这款主题。"));
    body->addWidget(message);
    layout->addWidget(reply);
    layout->addStretch();
    auto *composer = new QFrame;
    composer->setObjectName("composer");
    auto *row = new QHBoxLayout(composer);
    auto *input = new QLineEdit;
    input->setMaxLength(80);
    input->setPlaceholderText(tr("仅在预览中显示"));
    input->setAccessibleName(input->placeholderText());
    auto *send = new QPushButton(tr("发送"));
    send->setObjectName("send");
    row->addWidget(input, 1);
    row->addWidget(send);
    connect(send, &QPushButton::clicked, message, [input, message] {
      if (!input->text().trimmed().isEmpty()) {
        message->setText(input->text());
        input->clear();
      }
    });
    connect(input, &QLineEdit::returnPressed, send, &QPushButton::click);
    layout->addWidget(composer);
    return page;
  }

  static QWidget *settings() {
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(16, 14, 16, 14);
    layout->addWidget(label(tr("启动设置"), "settingsTitle"));
    auto *mode = new QComboBox;
    mode->setAccessibleName(tr("运行方式"));
    mode->addItems({tr("标准启动"), tr("独立进程")});
    layout->addWidget(mode);
    auto *scan = new QCheckBox(tr("启动时扫描 Java"));
    scan->setChecked(true);
    layout->addWidget(scan);
    auto *warning = label(tr("示例警告：未找到可用的 Java。"), "toolCallState");
    warning->setProperty("tone", "warning");
    layout->addWidget(warning);
    auto *remove = new QPushButton(tr("移除示例"));
    remove->setProperty("danger", true);
    remove->setObjectName("previewDanger");
    remove->setCheckable(true);
    layout->addWidget(remove);
    connect(remove, &QPushButton::toggled, warning,
            [warning, remove](bool removed) {
              warning->setProperty("tone", removed ? "success" : "warning");
              warning->setText(removed ? tr("示例已移除。")
                                       : tr("示例警告：未找到可用的 Java。"));
              warning->style()->unpolish(warning);
              warning->style()->polish(warning);
              remove->setText(removed ? tr("还原示例") : tr("移除示例"));
            });
    layout->addStretch();
    return page;
  }
};
