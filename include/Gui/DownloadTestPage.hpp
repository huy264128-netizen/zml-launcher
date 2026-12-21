#pragma once

#include <QWidget>

// 使用独立的演示后端预览下载卡片，不启动 aria2 或访问网络。
class DownloadTestPage : public QWidget {
  Q_OBJECT
public:
  explicit DownloadTestPage(QWidget *parent = nullptr);
};
