#include "Gui/GraalVMPage.hpp"
#include "AppContext/AppContext.hpp"
#include <QCheckBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QSignalBlocker>
#include <QVBoxLayout>

GraalVMPage::GraalVMPage(AppContext &context, QWidget *parent) : QWidget(parent) {
    setObjectName("graalVMPage");
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(32, 64, 32, 32);
    auto *panel = new QFrame(this);
    panel->setObjectName("graalVMPanel");
    panel->setMaximumWidth(680);
    panel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    panel->setStyleSheet("QFrame#graalVMPanel { background: palette(base); border: 1px solid palette(mid); border-radius: 10px; }");
    auto *content = new QVBoxLayout(panel);
    content->setContentsMargins(32, 28, 32, 28);
    content->setSpacing(18);
    const auto label = [panel, content](const QString &text) {
        auto *line = new QLabel(text, panel);
        line->setTextFormat(Qt::PlainText);
        line->setWordWrap(true);
        auto font = line->font();
        font.setPointSize(font.pointSize() + 1);
        line->setFont(font);
        content->addWidget(line);
        return line;
    };
    auto *title = label(tr("GraalVM Native Image"));
    auto font = title->font();
    font.setPointSize(font.pointSize() + 4);
    font.setBold(true);
    title->setFont(font);
    auto *toggle = new QCheckBox(tr("使用 GraalVM 启动"), panel);
    toggle->setObjectName("useGraalVM");
    toggle->setChecked(context.settings.useGraalVM);
    toggle->setCursor(Qt::PointingHandCursor);
    auto toggleFont = toggle->font();
    toggleFont.setPointSize(toggleFont.pointSize() + 2);
    toggleFont.setWeight(QFont::DemiBold);
    toggle->setFont(toggleFont);
    content->addWidget(toggle, 0, Qt::AlignLeft);
    label(tr("对所有实例生效。回到首页点击“启动游戏”即可。"));
    label(tr("首次运行时自动采集，正常退出后构建原生镜像。后续启动会复用镜像，依赖或模组变化时自动重建。"));
    label(tr("实验功能需要带 Native Image 的 GraalVM 和本地 C 编译工具。部分游戏版本或模组可能不兼容。"));
    auto *error = label({});
    error->setObjectName("graalVMSaveError");
    error->hide();
    auto *row = new QHBoxLayout;
    row->addStretch(1);
    row->addWidget(panel, 4);
    row->addStretch(1);
    layout->addLayout(row);
    layout->addStretch();

    connect(toggle, &QCheckBox::toggled, this, [this, &context, toggle, error](bool checked) {
        if (auto saved = context.setUseGraalVM(checked); !saved) {
            const QSignalBlocker blocker(toggle);
            toggle->setChecked(context.settings.useGraalVM);
            error->setText(tr("无法保存启动偏好，%1").arg(saved.error()));
            error->show();
            return;
        }
        error->hide();
        emit settingsChanged();
    });
}
