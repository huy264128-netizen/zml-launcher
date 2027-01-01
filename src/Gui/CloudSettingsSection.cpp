#include "AppContext/AppCredentials.hpp"
#include "Gui/CloudSettingsSection.hpp"
#include "AppContext/AppContext.hpp"
#include "CloudStorage/StorageManager.hpp"

#include "LauncherIcon_p.hpp"
#include <QBoxLayout>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTextDocument>
#include <QTimer>
#include <QTreeWidget>
#include <chrono>
#include <limits>
#include <optional>
#include <tuple>
#include <utility>

using namespace zml::storage;

namespace {
using Phase = StorageManager::State;

const QJsonObject &googleDesktopApp() {
  static const auto app = [] {
    QFile resource(":/oauth/google-desktop.json");
    if (!resource.open(QIODevice::ReadOnly))
      return QJsonObject{};
    return QJsonDocument::fromJson(resource.readAll()).object();
  }();
  return app;
}

// 只比较文件版本。配置解析、密钥和写入仍全部由共享管理器负责。
std::optional<QByteArray> revision(const QString &path) {
  const QFileInfo info(path);
  if (!info.exists() && !info.isSymLink())
    return QByteArray{};
  QFile file(path);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!info.isFile() || !file.open(QIODevice::ReadOnly) || !hash.addData(&file))
    return std::nullopt;
  return hash.result();
}

QList<QPair<QString, QString>> services() {
  return {{Provider::WebDav, "WebDAV"},
          {Provider::GoogleDrive, "Google Drive"},
          {Provider::OneDrive, "OneDrive"},
          {Provider::Dropbox, "Dropbox"},
          {Provider::S3, CloudSettingsSection::tr("S3 兼容存储")},
          {Provider::Local, CloudSettingsSection::tr("本地文件夹")}};
}

QLabel *label(QWidget *parent, const QString &text = {}, bool heading = false) {
  auto *result = new QLabel(text, parent);
  result->setTextFormat(Qt::PlainText);
  result->setWordWrap(true);
  result->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  if (heading) {
    auto font = result->font();
    font.setWeight(QFont::DemiBold);
    result->setFont(font);
  }
  return result;
}

// 名称和路径可能没有可换行的空格。保留首尾以便区分同名前缀，编辑框可查看全文。
class SummaryLabel final : public QLabel {
public:
  explicit SummaryLabel(QWidget *parent) : QLabel(parent) {
    setTextFormat(Qt::PlainText);
    setWordWrap(true);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    setTextInteractionFlags(Qt::TextSelectableByMouse);
  }

  void present(QStringList values, QString description = {}) {
    fields = std::move(values);
    hint = std::move(description);
    const auto text = fields.join('\n');
    setToolTip(text.isEmpty() ? QString{} : Qt::convertFromPlainText(text));
    setAccessibleDescription(text);
    fit();
  }

protected:
  void resizeEvent(QResizeEvent *event) override {
    QLabel::resizeEvent(event);
    fit();
  }

private:
  void fit() {
    QStringList lines;
    for (const auto &field : std::as_const(fields))
      lines << fontMetrics().elidedText(field, Qt::ElideMiddle,
                                        contentsRect().width());
    if (!hint.isEmpty())
      lines << hint;
    setText(lines.join('\n'));
  }
  QStringList fields;
  QString hint;
};

QPushButton *button(QWidget *parent, const QString &text, const char *name) {
  auto *result = new QPushButton(text, parent);
  result->setObjectName(name);
  return result;
}

bool sameMetadata(const StorageAccount &a, const StorageAccount &b) {
  const auto fields = [](const StorageAccount &item) {
    return std::tie(item.uuid, item.provider, item.name, item.isDefault,
                    item.rootDirectory, item.endpoint, item.username,
                    item.region, item.clientId, item.grantedScopes);
  };
  return fields(a) == fields(b);
}

QString grants(const StorageAccount &account) {
  // 只解释服务实际使用的权限，不把回调中的任意字符串带到界面。
  const auto &scopes = account.grantedScopes;
  QStringList result;
  if (account.provider == Provider::GoogleDrive &&
      scopes.contains("https://www.googleapis.com/auth/drive.file"))
    result << CloudSettingsSection::tr("读写应用文件");
  if (account.provider == Provider::OneDrive) {
    if (scopes.contains("Files.ReadWrite.AppFolder"))
      result << CloudSettingsSection::tr("读写应用文件夹");
    if (scopes.contains("offline_access"))
      result << CloudSettingsSection::tr("离线访问");
  }
  if (account.provider == Provider::Dropbox) {
    if (scopes.contains("files.metadata.read"))
      result << CloudSettingsSection::tr("读取元数据");
    if (scopes.contains("files.content.read"))
      result << CloudSettingsSection::tr("读取文件");
    if (scopes.contains("files.content.write"))
      result << CloudSettingsSection::tr("写入文件");
    if (scopes.contains("account_info.read"))
      result << CloudSettingsSection::tr("读取账号信息");
  }
  return result.isEmpty() ? CloudSettingsSection::tr("未找到可显示的授权范围。")
                          : CloudSettingsSection::tr("记录的授权范围包括 %1")
                                .arg(result.join(", "));
}
} // namespace

struct CloudSettingsSection::Private {
  enum class Action { None, Reload, Save, Authorize, Check, Remove };

  CloudSettingsSection &page;
  StorageManager &manager;
  Access access;
  Action action = Action::None;
  QUuid target;
  bool submitted = false;
  bool cancelling = false;
  bool externalWrite = false;
  bool commitStarted = false;
  bool compact = false;
  const QString metadataPath;
  std::optional<QByteArray> knownRevision;
  bool reloading = false;
  quint64 recordRevision = 0;
  bool reloadRequired = false;

  // baseline 来自 accounts()，只持有元数据。密码等只在输入框和提交值中出现。
  StorageAccount baseline;
  QUuid previousDefault;
  bool editing = false;
  bool dirty = false;
  bool conflict = false;
  Error error = Error::None;
  QString notice;

  QBoxLayout *columns;
  QWidget *accountsPanel, *details, *editor, *inputs;
  QListWidget *list;
  QLabel *title, *report, *note, *status, *editorTitle, *hint, *privacy;
  SummaryLabel *summary;
  QPushButton *add, *edit, *remove, *check, *retry, *cancel, *save, *authorize,
      *discard;
  QTreeWidget *features;
  QTimer expiry;
  QFormLayout *form;
  QComboBox *provider;
  QCheckBox *preferred, *customApp;
  QWidget *folder;
  QLineEdit *name, *path, *endpoint, *username, *password, *region, *keyId,
      *secretKey, *client, *clientSecret;

  Private(CloudSettingsSection &page, AppContext &context, Access access);
  void checkRevision();
  void buildEditor();
  void adapt();
  QUuid selection() const;
  StorageAccount lookup(const QUuid &id) const;
  void refreshList(const QUuid &preferredId);
  void showDetails();
  void editAccount(const StorageAccount &account);
  void clearFields();
  void updateFields();
  bool hasDefaultApp() const;
  void changeDraft();
  void discardDraft();
  void resetEditor();
  StorageAccount candidate() const;
  bool stale() const;
  void update();
  bool permitted(Action request) const;
  bool canCancel() const;
  void stop();
  void submit(bool login);
  void confirm(Action request);
  void start(Action request, StorageAccount account = {});
  void finished(const QUuid &id, const QString &failure);
};

CloudSettingsSection::Private::Private(CloudSettingsSection &page,
                                       AppContext &context, Access access)
    : page(page), manager(context.storageAccounts()), access(std::move(access)),
      metadataPath(context.launcherProfileDir.filePath("storageAccounts.json")),
      knownRevision(revision(metadataPath)),
      reloading(manager.state() == Phase::Loading) {
  auto *layout = new QVBoxLayout(&page);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(12);
  layout->addWidget(label(&page, tr("在这里添加存储账号。要同步实例，请到「首页 → 基本设置 → 云同步」选择账号和同步内容。")));
  columns = new QBoxLayout(QBoxLayout::LeftToRight);
  columns->setSpacing(18);
  layout->addLayout(columns, 1);

  accountsPanel = new QWidget(&page);
  auto *left = new QVBoxLayout(accountsPanel);
  left->setContentsMargins(0, 0, 0, 0);
  auto *header = new QHBoxLayout;
  header->addWidget(label(accountsPanel, tr("存储账号"), true), 1);
  add = button(accountsPanel, tr("添加账号"), "addStorage");
  header->addWidget(add);
  left->addLayout(header);
  list = new QListWidget(accountsPanel);
  list->setObjectName("storageAccountList");
  list->setAccessibleName(tr("存储账号"));
  list->setTextElideMode(Qt::ElideRight);
  list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  left->addWidget(list, 1);
  columns->addWidget(accountsPanel, 2);

  auto *right = new QVBoxLayout;
  right->setContentsMargins(0, 0, 0, 0);
  columns->addLayout(right, 5);
  auto *feedback = new QHBoxLayout;
  status = label(&page);
  status->setObjectName("storageStatus");
  feedback->addWidget(status, 1);
  retry = button(&page, tr("重新加载账号"), "reloadStorage");
  cancel = button(&page, tr("取消检测"), "cancelStorage");
  feedback->addWidget(retry);
  feedback->addWidget(cancel);
  details = new QWidget(&page);
  auto *info = new QVBoxLayout(details);
  info->setContentsMargins(0, 0, 0, 0);
  info->setSpacing(10);
  title = label(details, {}, true);
  title->setObjectName("storageTitle");
  info->addWidget(title);
  summary = new SummaryLabel(details);
  summary->setObjectName("storageSummary");
  info->addWidget(summary);
  auto *actions = new QHBoxLayout;
  edit = button(details, tr("编辑账号"), "editStorage");
  remove = button(details, tr("断开账号…"), "removeStorage");
  check = button(details, tr("检测支持的功能"), "checkStorage");
  actions->addWidget(edit);
  actions->addWidget(remove);
  actions->addStretch();
  actions->addWidget(check);
  info->addLayout(actions);
  report = label(details);
  report->setObjectName("storageReport");
  info->addWidget(report);
  features = new QTreeWidget(details);
  features->setObjectName("storageFeatures");
  features->setAccessibleName(tr("存储服务功能检测结果"));
  features->setRootIsDecorated(false);
  features->setHeaderLabels({tr("功能"), tr("检测结果")});
  features->header()->setSectionResizeMode(QHeaderView::Stretch);
  features->setSelectionMode(QAbstractItemView::NoSelection);
  features->setUniformRowHeights(true);
  info->addWidget(features, 1);
  note = label(details, tr("「服务声明」表示服务商称支持该功能，启动器尚未验证。检测不会更改游戏文件。"));
  info->addWidget(note);
  info->addStretch();
  buildEditor();
  right->addWidget(editor);
  right->addLayout(feedback);
  right->addWidget(details, 1);
  right->addStretch();
  editor->hide();

  connect(add, &QPushButton::clicked, &page, [this] { editAccount({}); });
  connect(edit, &QPushButton::clicked, &page, [this] {
    const auto account = lookup(selection());
    if (!account.uuid.isNull())
      editAccount(account);
  });
  connect(remove, &QPushButton::clicked, &page,
          [this] { confirm(Action::Remove); });
  connect(check, &QPushButton::clicked, &page,
          [this] { confirm(Action::Check); });
  connect(retry, &QPushButton::clicked, &page, [this] {
    if (reloadRequired || manager.state() == Phase::LoadError)
      start(Action::Reload);
    else
      this->page.refreshAccess();
  });
  connect(cancel, &QPushButton::clicked, &page, [this] { stop(); });
  connect(list, &QListWidget::currentRowChanged, &page, [this] {
    if (editing || action != Action::None)
      return;
    error = Error::None;
    notice.clear();
    showDetails();
    update();
  });
  expiry.setSingleShot(true);
  expiry.setTimerType(Qt::PreciseTimer);
  connect(&expiry, &QTimer::timeout, &page, [this] { showDetails(); });
  connect(&manager, &StorageManager::capabilitiesChanged, &page,
          [this](const QUuid &id) {
            if (id == selection())
              showDetails();
          });
  connect(&manager, &StorageManager::stateChanged, &page, [this] {
    if (manager.state() == Phase::Loading || manager.state() == Phase::Saving)
      ++recordRevision;
    if (manager.state() == Phase::Loading)
      reloading = true;
    if (manager.state() == Phase::Saving) {
      if (submitted)
        commitStarted = true;
      else
        externalWrite = true;
    }
    showDetails();
    update();
  });
  connect(&manager, &StorageManager::finished, &page,
          [this](const QUuid &id, const QString &failure) {
            finished(id, failure);
          });
  connect(&page, &SettingsSection::refreshRequested, &page, [this] {
    if (action != Action::None || dirty)
      return;
    checkRevision();
    refreshList(selection());
    update();
  });
  refreshList(manager.defaultAccountId());
  adapt();
  update();
}

void CloudSettingsSection::Private::buildEditor() {
  editor = new QWidget(&page);
  editor->setObjectName("storageAccountEditor");
  auto *layout = new QVBoxLayout(editor);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(10);
  editorTitle = label(editor, {}, true);
  layout->addWidget(editorTitle);
  inputs = new QWidget(editor);
  layout->addWidget(inputs);
  form = new QFormLayout(inputs);
  form->setContentsMargins(0, 0, 0, 0);
  form->setRowWrapPolicy(QFormLayout::WrapLongRows);
  form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
  provider = new QComboBox(inputs);
  provider->setObjectName("storageProvider");
  for (const auto &[key, text] : services())
    provider->addItem(text, key);
  form->addRow(tr("服务"), provider);
  const auto field = [this](const QString &text, const char *id,
                            bool secret = false) {
    auto *line = new QLineEdit(inputs);
    line->setObjectName(id);
    line->setAccessibleName(text);
    if (secret)
      line->setEchoMode(QLineEdit::Password);
    form->addRow(text, line);
    return line;
  };
  name = field(tr("名称"), "storageName");
  name->setPlaceholderText(tr("给账号取个容易识别的名称"));
  folder = new QWidget(inputs);
  auto *local = new QHBoxLayout(folder);
  local->setContentsMargins(0, 0, 0, 0);
  path = new QLineEdit(folder);
  path->setObjectName("storagePath");
  path->setAccessibleName(tr("本地目录"));
  local->addWidget(path, 1);
  auto *browse = button(folder, tr("浏览…"), "browseStorage");
  local->addWidget(browse);
  form->addRow(tr("本地目录"), folder);
  connect(browse, &QPushButton::clicked, &page, [this] {
    auto *dialog = new QFileDialog(&page, tr("选择存储目录"), path->text());
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setFileMode(QFileDialog::Directory);
    dialog->setOption(QFileDialog::ShowDirsOnly);
    connect(dialog, &QFileDialog::fileSelected, &page,
            [this](const QString &dir) {
              if (editing && permitted(Action::Save) && !dir.isEmpty() &&
                  provider->currentData() == Provider::Local)
                path->setText(QDir::toNativeSeparators(dir));
            });
    dialog->open();
  });
  endpoint = field(tr("服务地址"), "storageEndpoint");
  username = field(tr("用户名"), "storageUsername");
  password = field(tr("密码"), "storagePassword", true);
  region = field(tr("区域"), "storageRegion");
  keyId = field(tr("访问密钥 ID（Access Key ID）"), "storageAccessKeyId", true);
  secretKey = field(tr("访问密钥（Secret Access Key）"), "storageSecretKey", true);
  customApp = new QCheckBox(tr("使用自定义应用"), inputs);
  customApp->setObjectName("storageCustomApp");
  form->addRow(QString{}, customApp);
  connect(customApp, &QCheckBox::toggled, &page, [this] {
    const QSignalBlocker blockId(client), blockSecret(clientSecret);
    client->setText({});
    clientSecret->setText({});
    updateFields();
    changeDraft();
  });
  client = field(tr("应用 ID（Client ID）"), "storageClientId");
  clientSecret = field(tr("应用密钥（Client Secret）"), "storageClientSecret", true);
  preferred = new QCheckBox(tr("设为默认存储账号"), inputs);
  preferred->setObjectName("storagePreferred");
  form->addRow(QString{}, preferred);
  hint = label(editor);
  hint->setObjectName("storageHint");
  layout->addWidget(hint);
  privacy = label(editor);
  privacy->setObjectName("storagePrivacyPolicy");
  privacy->setTextFormat(Qt::RichText);
  privacy->setTextInteractionFlags(Qt::TextBrowserInteraction);
  privacy->setOpenExternalLinks(true);
  privacy->setText(QStringLiteral(R"(<a href="https://zml.aaa000111.top/privacy/">%1</a>)")
                       .arg(tr("ZML Launcher 隐私政策").toHtmlEscaped()));
  layout->addWidget(privacy);
  auto *actions = new QHBoxLayout;
  discard = button(editor, tr("取消编辑"), "discardStorage");
  authorize = button(editor, tr("授权并保存"), "authorizeStorage");
  save = button(editor, tr("保存"), "saveStorage");
  for (auto *primary : {save, authorize})
    primary->setProperty("primary", true);
  actions->addWidget(discard);
  actions->addStretch();
  actions->addWidget(authorize);
  actions->addWidget(save);
  layout->addLayout(actions);
  connect(discard, &QPushButton::clicked, &page, [this] { discardDraft(); });
  connect(authorize, &QPushButton::clicked, &page, [this] { submit(true); });
  connect(save, &QPushButton::clicked, &page, [this] { submit(false); });
  connect(provider, &QComboBox::currentIndexChanged, &page, [this] {
    if (!editing)
      return;
    clearFields();
    changeDraft();
  });
  for (auto *line : {name, path, endpoint, username, password, region, keyId,
                     secretKey, client, clientSecret})
    connect(line, &QLineEdit::textChanged, &page, [this] { changeDraft(); });
  connect(preferred, &QCheckBox::toggled, &page, [this] { changeDraft(); });
}

void CloudSettingsSection::Private::adapt() {
  const int unit = qMax(16, page.fontMetrics().height());
  const bool narrow = page.width() < qMax(660, 35 * unit);
  if (narrow != compact) {
    compact = narrow;
    columns->setDirection(compact ? QBoxLayout::TopToBottom
                                  : QBoxLayout::LeftToRight);
    columns->setStretch(0, compact ? 0 : 2);
    refreshList(selection());
  }
  list->setMinimumHeight((unit + 14) * (compact ? 2 : 4));
  list->setMaximumHeight(compact ? list->minimumHeight() : QWIDGETSIZE_MAX);
  features->setMinimumHeight(unit * 7 + 60);
}

QUuid CloudSettingsSection::Private::selection() const {
  return list->currentItem() ? list->currentItem()->data(Qt::UserRole).toUuid()
                             : QUuid{};
}

StorageAccount CloudSettingsSection::Private::lookup(const QUuid &id) const {
  for (const auto &account : manager.accounts())
    if (account.uuid == id)
      return account;
  return {};
}

void CloudSettingsSection::Private::refreshList(const QUuid &preferredId) {
  const QSignalBlocker block(list);
  list->clear();
  int selected = -1;
  int fallback = 0;
  for (const auto &account : manager.accounts()) {
    const auto type = provider->itemText(provider->findData(account.provider));
    auto *item =
        new QListWidgetItem(account.name + (compact ? " · " : "\n") + type +
                                (account.isDefault ? tr(" · 默认") : QString{}),
                            list);
    item->setData(Qt::UserRole, account.uuid);
    item->setToolTip(Qt::convertFromPlainText(item->text()));
    if (account.uuid == preferredId)
      selected = list->count() - 1;
    if (account.isDefault)
      fallback = list->count() - 1;
  }
  list->setCurrentRow(selected < 0 ? fallback : selected);
  list->setVisible(list->count() != 0);
  if (editing && baseline.uuid.isNull())
    list->clearSelection();
  accountsPanel->setVisible(!editing || (!compact && list->count() > 0));
  columns->setAlignment(accountsPanel,
                        list->count() ? Qt::Alignment{} : Qt::AlignTop);
  showDetails();
}

void CloudSettingsSection::Private::showDetails() {
  expiry.stop();
  features->clear();
  features->hide();
  note->hide();
  report->hide();
  report->setToolTip({});
  if (reloadRequired || manager.state() == Phase::LoadError ||
      manager.state() == Phase::Loading) {
    title->setText(tr("账号详情暂不可用"));
    summary->present({}, tr("读取完成后可查看账号与检测结果。"));
    return;
  }
  const auto account = lookup(selection());
  if (account.uuid.isNull()) {
    title->setText(tr("尚未添加存储账号"));
    summary->present({},
                     tr("点击「添加账号」连接网盘或选择本地文件夹。登录凭据会存入系统钥匙串。"));
    return;
  }
  const auto type = provider->itemText(provider->findData(account.provider));
  title->setText(type + (account.isDefault ? tr(" · 默认账号") : QString{}));
  QStringList lines{account.name};
  QString description;
  if (account.provider == Provider::Local)
    lines << QDir::toNativeSeparators(account.rootDirectory);
  else if (account.usesOAuth()) {
    description = grants(account);
    if (account.provider == Provider::OneDrive)
      description += tr("\n首次检测时 OneDrive 可能会创建应用文件夹。");
  } else {
    lines << account.endpoint;
    lines << (account.provider == Provider::WebDav
                  ? tr("用户名：%1").arg(account.username)
                  : tr("区域：%1").arg(account.region));
  }
  summary->present(lines, description);
  if (manager.busy())
    return;
  const auto result = manager.capabilities(account.uuid);
  report->show();
  if (!result) {
    report->setText(tr("尚未检测支持的功能。保存账号不会自动同步游戏文件。"));
    return;
  }
  if (!result->expiry.isForever())
    expiry.start(std::chrono::milliseconds(result->expiry.remainingTime() + 1));
  const QLocale locale;
  const auto checked = result->checkedAt.toLocalTime();
  description = tr("检测于 %1").arg(locale.toString(checked.time(), QLocale::ShortFormat));
  report->setToolTip(locale.toString(checked, QLocale::LongFormat));
  if (result->availableBytes) {
    const auto bytes = *result->availableBytes;
    // 避免英文单数显示为 “1 bytes”，也不截断超出有符号范围的容量。
    const auto size = bytes == 1 || bytes > quint64(std::numeric_limits<qint64>::max())
                          ? locale.toString(bytes) + QStringLiteral(" B")
                          : locale.formattedDataSize(qint64(bytes));
    description += tr(" · 剩余空间 %1").arg(size);
  }
  using enum Capability;
  const auto plan = result->negotiate(
      {{List, Download, Upload, Remove, MakeDirectory}, {ConditionalWrite}});
  if (!plan.ready())
    description += tr("\n尚未确认此服务能否读取和写入单个文件。");
  if (!plan.allows(ConditionalWrite))
    description += tr("\n尚未确认能否防止文件被覆盖，请避免多台设备同时上传。");
  report->setText(description);
  const QList<QPair<Capability, QString>> names{
      {List, tr("列出文件和文件夹")},
      {Download, tr("下载")},
      {Upload, tr("上传")},
      {Remove, tr("删除")},
      {MakeDirectory, tr("创建文件夹")},
      {RangeDownload, tr("分段下载")},
      {ResumableUpload, tr("断点续传（上传）")},
      {ServerSideCopy, tr("在云端复制文件")},
      {AtomicRename, tr("重命名时只显示旧名称或新名称")},
      {ConditionalWrite, tr("写入前检查文件状态")},
      {RemoteChecksum, tr("获取云端文件校验值")},
      {QuotaQuery, tr("查询剩余空间")},
      {CaseSensitive, tr("文件名区分大小写")}};
  for (const auto &[key, text] : names) {
    const auto support = result->support(key);
    const auto value = support == Support::Verified      ? tr("已验证支持")
                       : support == Support::Advertised  ? tr("服务商声明支持，尚未验证")
                       : support == Support::Unsupported ? tr("不支持")
                                                         : tr("尚未确认");
    auto *row = new QTreeWidgetItem(features, {text, value});
    row->setToolTip(0, text);
    row->setToolTip(1, value);
  }
  features->show();
  note->show();
}

void CloudSettingsSection::Private::clearFields() {
  // setText 同时清空撤销记录。切换服务时绝不把上一种服务的值带入新请求。
  for (auto *line : {path, endpoint, username, password, region, keyId,
                     secretKey, client, clientSecret}) {
    const QSignalBlocker block(line);
    line->setText({});
  }
  const QSignalBlocker block(customApp);
  customApp->setChecked(false);
  updateFields();
}

bool CloudSettingsSection::Private::hasDefaultApp() const {
  if (!baseline.uuid.isNull())
    return false;
  const auto service = provider->currentData().toString();
  if (service == Provider::OneDrive)
    return !AppCredentials::Microsoft::clientId.isEmpty();
  if (service != Provider::GoogleDrive)
    return false;
  const auto &app = googleDesktopApp();
  return !app.value("client_id").toString().isEmpty() &&
         !app.value("client_secret").toString().isEmpty();
}

void CloudSettingsSection::Private::updateFields() {
  const auto service = provider->currentData().toString();
  const bool local = service == Provider::Local;
  const bool dav = service == Provider::WebDav;
  const bool s3 = service == Provider::S3;
  const bool google = service == Provider::GoogleDrive;
  const bool oauth = !local && !dav && !s3;
  form->setRowVisible(folder, local);
  form->setRowVisible(endpoint, dav || s3);
  form->setRowVisible(username, dav);
  form->setRowVisible(password, dav);
  form->setRowVisible(region, s3);
  form->setRowVisible(keyId, s3);
  form->setRowVisible(secretKey, s3);
  const bool available = hasDefaultApp();
  const bool builtin = available && !customApp->isChecked();
  form->setRowVisible(customApp, available);
  form->setRowVisible(client, oauth && !builtin);
  form->setRowVisible(clientSecret, google && !builtin);
  privacy->setVisible(google);
  endpoint->setPlaceholderText(s3 ? "https://storage.example.org/bucket"
                                  : "https://example.org/dav/");
  if (local)
    hint->setText(
        tr("请选择已有的本地文件夹或挂载目录。"));
  else if (dav)
    hint->setText(
        tr("请输入 WebDAV 文件夹的 HTTPS 地址，不能使用跳转链接。更改地址或用户名后请重新输入密码。"));
  else if (s3)
    hint->setText(
        tr("HTTPS 地址需包含存储桶名称。更改地址或区域后，请重新填写 Access Key ID 和 Secret Access Key。"));
  else if (builtin && google)
    hint->setText(tr("使用 ZML 授权。仅请求访问本应用创建或你选定的文件。"));
  else if (builtin)
    hint->setText(tr("使用 ZML 授权个人 OneDrive。云盘授权与游戏登录相互独立。"));
  else if (google)
    hint->setText(tr("请填写已启用 Drive API 的桌面应用凭据。"
                     "仅请求访问本应用创建或你选定的文件。"));
  else if (service == Provider::Dropbox)
    hint->setText(tr("请在 Client ID 栏填写 Dropbox 的 App key。应用需使用 "
                     "App Folder 权限，回调地址设为 "
                     "http://localhost:53683/。"));
  else
    hint->setText(tr(
        "请填写桌面应用的 Client ID，回调地址设为 http://localhost/。OneDrive 需单独授权，登录游戏账号不会自动授权。"));
  if (!local)
    hint->setText(hint->text() + tr("\n凭据仅保存在系统钥匙串中。"));
}

void CloudSettingsSection::Private::editAccount(const StorageAccount &account) {
  if (editing || !permitted(Action::Save))
    return update();
  baseline = account;
  previousDefault = manager.defaultAccountId();
  const bool adding = account.uuid.isNull();
  const bool empty = manager.accounts().isEmpty();
  editorTitle->setText(adding ? tr("添加存储账号") : tr("编辑存储账号"));
  const QSignalBlocker blockProvider(provider), blockDefault(preferred);
  provider->setCurrentIndex(adding ? 0 : provider->findData(account.provider));
  provider->setEnabled(adding);
  clearFields();
  const auto fill = [](QLineEdit *field, const QString &text) {
    const QSignalBlocker block(field);
    field->setText(text);
  };
  fill(name, account.name);
  fill(path, QDir::toNativeSeparators(account.rootDirectory));
  fill(endpoint, account.endpoint);
  fill(username, account.username);
  fill(region, account.region);
  fill(client, account.clientId);
  preferred->setChecked(account.isDefault || empty);
  preferred->setEnabled(!empty);
  if (adding) {
    baseline.provider = provider->currentData().toString();
    baseline.isDefault = empty;
  }
  editing = true;
  if (adding)
    list->clearSelection();
  notice.clear();
  error = Error::None;
  update();
  (adding ? static_cast<QWidget *>(provider) : name)->setFocus();
}

void CloudSettingsSection::Private::changeDraft() {
  if (!editing || action != Action::None)
    return;
  auto draft = candidate();
  draft.grantedScopes = baseline.grantedScopes;
  dirty = !sameMetadata(baseline, draft) || !draft.password.isEmpty() ||
          !draft.clientSecret.isEmpty() || !draft.accessKeyId.isEmpty() ||
          !draft.secretAccessKey.isEmpty();
  error = Error::None;
  notice.clear();
  update();
}

void CloudSettingsSection::Private::discardDraft() {
  if (!editing || action != Action::None)
    return;
  resetEditor();
  refreshList(selection());
  update();
}

void CloudSettingsSection::Private::resetEditor() {
  editing = dirty = conflict = false;
  baseline = {};
  clearFields();
  const QSignalBlocker block(name);
  name->setText({});
  error = Error::None;
  notice.clear();
}

StorageAccount CloudSettingsSection::Private::candidate() const {
  StorageAccount item;
  item.uuid = baseline.uuid;
  item.provider = provider->currentData().toString();
  item.name = name->text().trimmed();
  item.isDefault = preferred->isChecked();
  if (item.provider == Provider::Local) {
    item.rootDirectory = QDir::fromNativeSeparators(path->text().trimmed());
  } else if (item.usesOAuth()) {
    item.clientId = client->text().trimmed();
    if (item.provider == Provider::GoogleDrive)
      item.clientSecret = clientSecret->text();
  } else {
    item.endpoint = endpoint->text().trimmed();
    if (item.provider == Provider::WebDav) {
      item.username = username->text().trimmed();
      item.password = password->text();
    } else {
      item.region = region->text().trimmed();
      item.accessKeyId = keyId->text().trimmed();
      item.secretAccessKey = secretKey->text();
    }
  }
  return item;
}

bool CloudSettingsSection::Private::stale() const {
  if (!editing)
    return false;
  if (!baseline.uuid.isNull() && !sameMetadata(baseline, lookup(baseline.uuid)))
    return true;
  return preferred->isChecked() &&
         manager.defaultAccountId() != previousDefault;
}

void CloudSettingsSection::Private::checkRevision() {
  if (manager.state() != Phase::Ready)
    return;
  const bool changed =
      !knownRevision || revision(metadataPath) != knownRevision;
  if (reloadRequired != changed) {
    reloadRequired = changed;
    showDetails();
  }
}

bool CloudSettingsSection::Private::permitted(Action request) const {
  if (action != Action::None)
    return false;
  if (request == Action::Reload)
    return !manager.busy() &&
           (reloadRequired || manager.state() == Phase::LoadError);
  if (!page.canWrite() || manager.state() != Phase::Ready ||
      !access.canManage || !access.canManage())
    return false;
  const bool oauth =
      request == Action::Authorize ||
      (request == Action::Check && lookup(selection()).usesOAuth());
  return !oauth || (access.canAuthorize && access.canAuthorize());
}

bool CloudSettingsSection::Private::canCancel() const {
  return submitted &&
         (action == Action::Check || action == Action::Authorize) &&
         (manager.state() == Phase::Authorizing ||
          manager.state() == Phase::Checking);
}

void CloudSettingsSection::Private::stop() {
  if (!canCancel())
    return;
  cancelling = true;
  manager.cancel();
}

void CloudSettingsSection::Private::update() {
  const auto phase = manager.state();
  const bool busy = action != Action::None;
  const bool loaded = phase != Phase::LoadError && !reloadRequired;
  const bool allowed = access.canManage && access.canManage();
  const bool login = access.canAuthorize && access.canAuthorize();
  if (!busy && phase == Phase::Ready && stale())
    conflict = true;
  const bool writable =
      allowed && loaded && !conflict && (!manager.busy() || busy);
  const bool enabled = writable && !busy;
  const auto item = editing ? candidate() : lookup(selection());
  const bool selected = !item.uuid.isNull();
  const bool oauth = item.usesOAuth();
  const bool reuse = editing && selected &&
                     item.credentialScope() == baseline.credentialScope();
  const bool needsLogin = oauth && (!reuse || !item.clientSecret.isEmpty());

  accountsPanel->setVisible(!editing || (!compact && list->count() > 0));
  list->setEnabled(!busy && !editing);
  edit->setVisible(selected);
  remove->setVisible(selected);
  check->setVisible(selected);
  add->setEnabled(enabled && !editing);
  details->setVisible(!editing);
  editor->setVisible(editing);
  edit->setEnabled(enabled && selected);
  remove->setEnabled(enabled && selected);
  check->setEnabled(enabled && selected && (!oauth || login));
  inputs->setEnabled(enabled);
  customApp->setEnabled(enabled && login);
  client->setEnabled(enabled && login);
  clientSecret->setEnabled(enabled && login);
  discard->setEnabled(!busy);
  authorize->setVisible(oauth);
  authorize->setText(selected ? tr("重新授权并保存") : tr("授权并保存"));
  authorize->setEnabled(enabled && login);
  save->setVisible(!needsLogin);
  save->setEnabled(enabled && !needsLogin);
  for (auto *line : {password, keyId, secretKey, clientSecret})
    line->setPlaceholderText(reuse ? tr("留空沿用原凭据") : QString{});
  const bool checkAccess = (!allowed && access.canManage) ||
                           (allowed && oauth && !login && access.canAuthorize);
  retry->setText(loaded ? tr("重新检查权限") : tr("重新加载账号"));
  retry->setVisible(!loaded || checkAccess);
  retry->setEnabled(!busy && !manager.busy());
  cancel->setVisible(canCancel());
  cancel->setText(action == Action::Authorize ? tr("取消授权")
                                              : tr("取消检测"));

  QStringList messages;
  Error stateError = error;
  if (reloadRequired && phase == Phase::Ready) {
    stateError = Error::Load;
    messages << tr(
        "账号配置文件已更改或无法读取。请点击「重新加载账号」后核对，当前编辑内容会保留。");
  } else if (phase == Phase::LoadError) {
    stateError = Error::Load;
    messages << tr(
        "无法读取账号。请检查 storageAccounts.json 和系统钥匙串，再点击「重新加载账号」。");
  } else if (phase == Phase::Loading) {
    messages << tr("正在读取存储账号…");
  } else if (phase == Phase::Saving) {
    messages << tr("正在保存账号和登录信息…");
  } else if (manager.busy() && !submitted) {
    messages << tr("云存储正忙，请稍候。");
  } else if (phase == Phase::Authorizing) {
    messages << (action == Action::Authorize ? tr("请在浏览器中完成授权。")
                                             : tr("正在刷新账号授权…"));
  } else if (phase == Phase::Checking) {
    messages << tr("正在检测存储服务支持的功能…");
  } else if (conflict) {
    stateError = Error::Save;
    if (error == Error::Save && !notice.isEmpty())
      messages << notice;
    messages << tr("账号记录或默认选择已变更。请取消编辑后核对最新记录，避免覆"
                   "盖已有修改。");
  } else if (!notice.isEmpty()) {
    messages << notice;
  }
  if (!allowed)
    messages << (access.canManage ? tr("当前没有管理存储账号的权限。")
                                  : tr("无法确认管理权限，存储账号暂时只读。"));
  else if (oauth && !login)
    messages << tr("暂时无法通过浏览器授权或刷新登录（OAuth）。请稍后重试。");
  status->setText(messages.join('\n'));
  status->setVisible(!messages.isEmpty());
  page.setState({.writable = writable,
                 .dirty = dirty,
                 .busy = busy,
                 .error = stateError});
}

void CloudSettingsSection::Private::submit(bool login) {
  const auto request = login ? Action::Authorize : Action::Save;
  if (!editing || !permitted(request) || stale())
    return update();
  auto account = candidate();
  const bool adding = account.uuid.isNull();
  const bool reuse =
      !adding && baseline.credentialScope() == account.credentialScope();
  if (login && hasDefaultApp() && !customApp->isChecked()) {
    if (account.provider == Provider::OneDrive) {
      account.clientId = AppCredentials::Microsoft::clientId;
    } else {
      const auto &app = googleDesktopApp();
      account.clientId = app.value("client_id").toString();
      account.clientSecret = app.value("client_secret").toString();
    }
  }
  if (login && !account.usesOAuth())
    return;
  if (!login && account.usesOAuth() &&
      (!reuse || !account.clientSecret.isEmpty()))
    return;
  // validate 需要非空标识，真实新账号的 UUID 仍由 StorageManager 分配。
  if (adding)
    account.uuid = QUuid::createUuid();
  const auto valid = account.validate(!login && !reuse);
  if (!valid || (login && account.provider == Provider::GoogleDrive && !reuse &&
                 account.clientSecret.isEmpty())) {
    error = Error::Validation;
    notice =
        valid ? tr("请填写 Google 桌面应用的 Client Secret。") : valid.error();
    return update();
  }
  if (adding)
    account.uuid = QUuid{};
  start(request, std::move(account));
}

void CloudSettingsSection::Private::confirm(Action request) {
  if (editing || !permitted(request))
    return update();
  const auto account = lookup(selection());
  if (account.uuid.isNull())
    return;
  if (request == Action::Check && account.provider != Provider::OneDrive)
    return start(request, account);
  const bool disconnect = request == Action::Remove;
  auto *dialog =
      new QMessageBox(QMessageBox::Question,
                      disconnect ? tr("断开存储账号") : tr("检测 OneDrive"), {},
                      QMessageBox::Yes | QMessageBox::No, &page);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setDefaultButton(QMessageBox::No);
  dialog->button(QMessageBox::Yes)->setText(disconnect ? tr("断开账号") : tr("继续检测"));
  dialog->button(QMessageBox::No)->setText(tr("取消"));
  dialog->setTextFormat(Qt::PlainText);
  dialog->setText(
      disconnect
          ? tr("确定从本机移除存储账号「%1」及其登录凭据吗？云端文件和服务商处的授权都会保留。"
               "关联的实例需重新选择存储账号。")
                .arg(account.name)
          : tr("首次检测时 OneDrive 可能在云端创建应用文件夹。继续检测“%1”吗？")
                .arg(account.name));
  connect(dialog, &QMessageBox::finished, &page,
          [this, request, account, atOpen = recordRevision](int result) {
            if (result != QMessageBox::Yes || editing || action != Action::None)
              return;
            if (atOpen != recordRevision || selection() != account.uuid ||
                !sameMetadata(account, lookup(account.uuid))) {
              error = Error::Operation;
              notice = tr("账号已变更，请核对后重新操作。");
              return update();
            }
            start(request, account);
          });
  dialog->open();
}

void CloudSettingsSection::Private::start(Action request,
                                          StorageAccount account) {
  if (!permitted(request))
    return update();
  error = Error::None;
  notice.clear();
  action = request;
  target = account.uuid;
  update();

  // setState 会同步通知宿主。它可能在请求交给服务之前改变权限或账号。
  const bool reload = request == Action::Reload;
  const bool oauth = request == Action::Authorize ||
                     (request == Action::Check && account.usesOAuth());
  if (!reload)
    checkRevision();
  const bool ready =
      reload ? !manager.busy() &&
                   (reloadRequired || manager.state() == Phase::LoadError)
             : !reloadRequired && manager.state() == Phase::Ready &&
                   access.canManage && access.canManage() &&
                   (!oauth || (access.canAuthorize && access.canAuthorize())) &&
                   !conflict && !stale() &&
                   (editing || (selection() == target &&
                                sameMetadata(account, lookup(target))));
  if (ready) {
    // 先标记所有权，再调用可能同步发出 finished 的方法。检测不申请同步令牌。
    submitted = true;
    bool accepted = false;
    switch (request) {
    case Action::Reload:
      accepted = manager.reload();
      break;
    case Action::Save:
    case Action::Authorize:
      accepted = manager.save(std::move(account), request == Action::Authorize);
      break;
    case Action::Check:
      accepted = manager.check(target);
      break;
    case Action::Remove:
      accepted = manager.remove(target);
      break;
    case Action::None:
      break;
    }
    if (accepted)
      return;
  }
  submitted = false;
  action = Action::None;
  error = editing ? Error::Save : Error::Operation;
  notice = tr("无法开始操作。请核对存储账号及其访问权限后重试。");
  update();
}

void CloudSettingsSection::Private::finished(const QUuid &id,
                                             const QString &failure) {
  const bool wasWrite = std::exchange(externalWrite, false);
  const bool didLoad = std::exchange(reloading, false);
  if ((wasWrite || commitStarted || didLoad) &&
      manager.state() == Phase::Ready) {
    knownRevision = revision(metadataPath);
    reloadRequired = !knownRevision;
  }
  if (!submitted || (!target.isNull() && target != id) ||
      ((action == Action::Reload) != id.isNull())) {
    // 其他入口可能只替换了凭据，accounts() 的元数据看不出这种变化。
    if (wasWrite && editing && !id.isNull() && id == baseline.uuid)
      conflict = true;
    refreshList(selection());
    update();
    return;
  }
  const auto completed = std::exchange(action, Action::None);
  submitted = false;
  const bool cancelled = std::exchange(cancelling, false);
  auto selected = selection();
  if (cancelled) {
    notice = completed == Action::Authorize ? tr("已取消授权。")
                                            : tr("已取消检测。");
  } else if (!failure.isEmpty()) {
    // 错误可能来自系统钥匙串或远端。只输出本地生成的纯文本提示。
    if (completed == Action::Check) {
      error = Error::Operation;
      if (lookup(id).provider == Provider::Local)
        notice = tr("无法检测本地目录，请检查目录是否存在并可读。");
      else if (failure ==
                   QObject::tr("存储账号未授权或没有访问该目录的权限。") ||
               failure == QObject::tr("存储账号授权已失效。"))
        notice = tr("服务拒绝访问，请检查账号授权和目录权限。");
      else
        notice = tr("检测失败，请检查服务地址、网络和账号授权后重试。");
    } else if (completed == Action::Save && !commitStarted) {
      error = Error::Validation;
      notice = baseline.provider == Provider::S3
                   ? tr("请核对密钥。更换 S3 密钥 ID 时，请同时填写新密钥。")
                   : tr("请核对账号凭据，必要时重新授权或输入密码。");
    } else if (completed == Action::Authorize && !commitStarted) {
      error = Error::Operation;
      notice = tr("授权未完成，请检查桌面应用注册、回调端口和浏览器后重试。");
    } else {
      error = Error::Save;
      notice = tr("部分更改未保存。请检查配置目录和系统钥匙串，核对账号信息后重试。");
      // JSON 已提交但旧凭据清理失败时，重新读取的结果优先。避免重复添加。
      if (editing && baseline.uuid.isNull() && !lookup(id).uuid.isNull()) {
        conflict = true;
        selected = id;
      }
    }
  } else if (completed == Action::Save || completed == Action::Authorize) {
    selected = id;
    resetEditor();
    notice = tr("账号已保存。");
  } else if (completed == Action::Remove) {
    selected = manager.defaultAccountId();
    notice = tr("已从本机移除存储账号。存储位置的文件已保留。");
  } else if (completed == Action::Reload) {
    notice = tr("已重新加载账号。");
  }
  commitStarted = false;
  refreshList(selected);
  update();
}

SettingsPage::Page CloudSettingsSection::makePage(AppContext &context,
                                                  Access access) {
  return {"cloud", tr("云存储"),
          LauncherIcon::make(LauncherIcon::Cloud), 60,
          [&context, access = std::move(access)](QWidget *parent) {
            return new CloudSettingsSection(context, access, parent);
          }};
}

CloudSettingsSection::CloudSettingsSection(AppContext &context, Access access,
                                           QWidget *parent)
    : SettingsSection(SaveMode::Managed, parent) {
  ui = std::make_unique<Private>(*this, context, std::move(access));
  setObjectName("cloudSettingsSection");
  if (ui->access.watch)
    ui->access.watch(*this);
}

CloudSettingsSection::~CloudSettingsSection() {
  // 正常关闭由 SettingsPage 保护。宿主直接销毁控件时只终止本页的可取消请求。
  if (ui->canCancel()) {
    disconnect(&ui->manager, nullptr, this, nullptr);
    ui->manager.cancel();
  }
}

void CloudSettingsSection::refreshAccess() {
  ui->update();
  if (ui->canCancel() &&
      (!ui->access.canManage || !ui->access.canManage() ||
       ((ui->action == Private::Action::Authorize ||
         ui->lookup(ui->target).usesOAuth()) &&
        (!ui->access.canAuthorize || !ui->access.canAuthorize()))))
    ui->stop();
}

void CloudSettingsSection::changeEvent(QEvent *event) {
  SettingsSection::changeEvent(event);
  if (!ui)
    return;
  if (event->type() == QEvent::FontChange ||
      event->type() == QEvent::DevicePixelRatioChange)
    ui->adapt();
}

void CloudSettingsSection::resizeEvent(QResizeEvent *event) {
  SettingsSection::resizeEvent(event);
  if (ui)
    ui->adapt();
}
