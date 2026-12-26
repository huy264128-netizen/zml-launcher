#include "Gui/AccountsSettingsSection.hpp"
#include "Account/SkinService.hpp"
#include "AppContext/AppContext.hpp"
#include <QApplication>
#include <QBoxLayout>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QIconEngine>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QTimer>
#include <utility>

namespace {
using Section = AccountsSettingsSection;

QString key(const QUuid &id) { return id.toString(QUuid::Id128); }

QUuid accountId(const QString &value) {
  if (value.size() != 32)
    return {};
  const auto id = QUuid::fromRfc4122(QByteArray::fromHex(value.toLatin1()));
  return key(id) == value ? id : QUuid{};
}

// 平台无头像图标时，按启动器当前调色板绘制。
class AccountIcon final : public QIconEngine {
public:
  QIconEngine *clone() const override { return new AccountIcon; }
  void paint(QPainter *p, const QRect &rect, QIcon::Mode mode,
             QIcon::State) override {
    const auto palette = QApplication::palette();
    const bool dark = palette.base().color().lightness() <
                      palette.text().color().lightness();
    const auto accent = palette.highlight().color();
    const auto target = dark ? QColor(Qt::white) : palette.text().color();
    const float ratio = dark ? 0.36f : 0.20f;
    const QColor selectedColor = QColor::fromRgbF(
        accent.redF() + (target.redF() - accent.redF()) * ratio,
        accent.greenF() + (target.greenF() - accent.greenF()) * ratio,
        accent.blueF() + (target.blueF() - accent.blueF()) * ratio);
    const auto color = mode == QIcon::Selected
                           ? selectedColor
                           : palette.windowText().color();
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->translate(rect.topLeft());
    p->scale(rect.width() / 16., rect.height() / 16.);
    p->setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap));
    p->setBrush(Qt::NoBrush);
    p->drawEllipse(QPointF(8, 5), 3, 3);
    p->drawArc(QRectF(2, 10, 12, 8), 0, 180 * 16);
    p->restore();
  }
};

// 名称只用于展示。即使列表重排，操作也必须重新按唯一 UUID 取资料。
const MicrosoftOnlineProfile *profile(const AppContext &context, QUuid id) {
  if (id.isNull())
    return nullptr;
  const MicrosoftOnlineProfile *match = nullptr;
  for (const auto &entry : context.OnlineProfiles) {
    if (entry.uuid != id)
      continue;
    if (match)
      return nullptr;
    match = &entry;
  }
  return match;
}

QString playerName(const MicrosoftOnlineProfile &entry) {
  // 忽略异常元数据中的换行、链接、邮件地址等。
  return OfflineProfile::isValidUsername(entry.username)
             ? entry.username
             : AccountsSettingsSection::tr("玩家 %1").arg(key(entry.uuid).left(8));
}

bool confirmed(QWidget *parent, const QString &title, const QString &prompt, const QString &action) {
  QMessageBox box(QMessageBox::Question, title, prompt,
                  QMessageBox::Yes | QMessageBox::No, parent);
  box.setTextFormat(Qt::PlainText);
  box.button(QMessageBox::Yes)->setText(action);
  box.button(QMessageBox::No)->setText(AccountsSettingsSection::tr("取消"));
  box.setDefaultButton(QMessageBox::No);
  return box.exec() == QMessageBox::Yes;
}

// Java 版展开图中的各层，与账号页正反面预览一致。旧版共用肢体纹理。
QPixmap preview(const QImage &skin, bool slim) {
  QImage canvas(36, 32, QImage::Format_ARGB32_Premultiplied);
  canvas.fill(Qt::transparent);
  QPainter p(&canvas);
  const bool old = skin.height() == 32;
  const int arm = slim ? 3 : 4;
  auto draw = [&](QRect front, QPoint base, QPoint outer, bool mirror = false) {
    const int offset = front.width() + (front.y() ? 4 : 8);
    for (bool back : {false, true}) {
      QPoint dest = front.topLeft();
      if (back)
        dest.setX(canvas.width() - front.x() - front.width());
      for (auto part : {base, outer}) {
        if (old && front.y() && part == outer)
          continue;
        if (back)
          part.rx() += offset;
        auto pixels = skin.copy(QRect(part, front.size()));
        if (mirror)
          pixels.flip(Qt::Horizontal);
        p.drawImage(dest, pixels);
      }
    }
  };
  draw({4, 0, 8, 8}, {8, 8}, {40, 8});
  draw({4, 8, 8, 12}, {20, 20}, {20, 36});
  draw({4 - arm, 8, arm, 12}, {44, 20}, {44, 36});
  draw({12, 8, arm, 12}, old ? QPoint(44, 20) : QPoint(36, 52), {52, 52}, old);
  draw({4, 20, 4, 12}, {4, 20}, {4, 36});
  draw({8, 20, 4, 12}, old ? QPoint(4, 20) : QPoint(20, 52), {4, 52}, old);
  p.end();
  return QPixmap::fromImage(
      canvas.scaled(180, 160, Qt::KeepAspectRatio, Qt::FastTransformation));
}
} // namespace

struct AccountsSettingsSection::Form {
  enum class Action {
    Idle,
    Login,
    Refresh,
    Remove,
    SaveDefault,
    Read,
    Upload,
    Reset
  };
  AccountsSettingsSection *page;
  AppContext &context;
  Services services;
  bool loading = false;
  bool loaded = false;
  bool loadFailed = false;
  QString baseline, draft, defaultMessage;
  QUuid selected;
  Action action = Action::Idle;
  QUuid request, target;
  Error accountError = Error::None;
  Error defaultError = Error::None;
  Error skinError = Error::None;
  QImage current, candidate;
  QUuid candidateOwner;

  QListWidget *accounts;
  QComboBox *defaults, *variant;
  QLabel *accountStatus, *availability, *defaultStatus, *skinStatus, *skinHint;
  QLabel *remote, *local, *model;
  QPushButton *login, *refresh, *cancel, *remove, *retry;
  QPushButton *saveDefault, *discardDefault;
  QPushButton *read, *save, *choose, *upload, *reset, *discardSkin, *stopRead;
  QBoxLayout *panels, *accountActions, *defaultActions;

  Form(AccountsSettingsSection *page, AppContext &context, Services services)
      : page(page), context(context), services(std::move(services)) {
    build();
    connectActions();
    update();
  }

  bool hasAccess() const {
    return services.owner && services.access && services.observe;
  }
  Access access() const { return hasAccess() ? services.access() : Access{}; }
  bool dirtyDefault() const { return draft != baseline; }
  bool canSaveDefault() const {
    return services.saveDefault ||
           (context.settings.initialized && !context.requireInit);
  }
  bool permitted() const {
    const auto now = access();
    return loaded && !loading && action == Action::Idle && page->canWrite() &&
           now.writable && !now.savingProfiles;
  }
  bool skinActive() const {
    return action == Action::Read || action == Action::Upload ||
           action == Action::Reset;
  }

  void build();
  void connectActions();
  void reflow(int width);
  void update();
  void synchronize(QUuid prefer = {});
  void load(bool retrying = false);
  void select(QUuid id);
  [[nodiscard]] bool begin(Action next, QUuid id = {});
  void end();
  void authenticate(bool renewing);
  void finishAuth(AuthResult result, QUuid actual);
  void cancelAuth();
  void removeSelected();
  void commitDefault();
  void clearRemote();
  void clearCandidate();
  void chooseFile();
  void exportFile();
  void startSkin(Action next);
  void finishSkin(Error error, const QString &message);
  void failSkin(const QString &message, Error error = Error::Operation);
};

void AccountsSettingsSection::Form::build() {
  auto *column = new QVBoxLayout(page);
  column->setContentsMargins(0, 0, 4, 0);
  column->setSpacing(9);
  auto label = [this](const QString &name, const QString &text = {}) {
    auto *l = new QLabel(text, page);
    l->setObjectName(name);
    l->setTextFormat(Qt::PlainText);
    l->setWordWrap(true);
    return l;
  };
  auto button = [this](const QString &name, const QString &text) {
    auto *b = new QPushButton(text, page);
    b->setObjectName(name);
    b->setAutoDefault(false);
    return b;
  };
  availability = label("accountAvailability");
  column->addWidget(availability);
  accounts = new QListWidget(page);
  accounts->setObjectName("onlineProfiles");
  accounts->setAccessibleName(tr("微软账号列表"));
  accounts->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  accounts->setTextElideMode(Qt::ElideRight);
  accounts->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  column->addWidget(accounts);
  accountActions = new QHBoxLayout;
  column->addLayout(accountActions);
  login = button("signInMicrosoft", tr("登录微软账号"));
  refresh = button("refreshMicrosoft", tr("刷新登录"));
  cancel = button("cancelMicrosoft", tr("取消登录验证"));
  remove = button("removeMicrosoft", tr("移除账号…"));
  retry = button("retryProfiles", tr("重新读取账号"));
  for (auto *b : {login, refresh, cancel, remove, retry})
    accountActions->addWidget(b);
  accountStatus = label("accountStatus");
  column->addWidget(accountStatus);

  auto *box = new QGroupBox(tr("默认账号"), page);
  auto *options = new QVBoxLayout(box);
  options->addWidget(label(
      "defaultAccountScope",
      tr("未单独指定账号的实例会优先使用此账号。")));
  defaultActions = new QHBoxLayout;
  options->addLayout(defaultActions);
  defaults = new QComboBox(box);
  defaults->setObjectName("defaultAccountSelector");
  defaults->setAccessibleName(tr("默认微软账号"));
  defaults->setSizeAdjustPolicy(
      QComboBox::AdjustToMinimumContentsLengthWithIcon);
  defaults->setMinimumContentsLength(8);
  defaultActions->addWidget(defaults, 1);
  saveDefault = button("saveDefaultAccount", tr("保存默认账号"));
  discardDefault = button("discardDefaultAccount", tr("取消更改"));
  defaultActions->addWidget(saveDefault);
  defaultActions->addWidget(discardDefault);
  defaultStatus = label("defaultAccountStatus");
  options->addWidget(defaultStatus);
  column->addWidget(box);

  skinHint = label("skinHint");
  column->addWidget(skinHint);
  panels = new QHBoxLayout;
  column->addLayout(panels);
  auto panel = [&](const QString &title, QLabel *&surface,
                   const QString &name) {
    auto *card = new QGroupBox(title, page);
    auto *layout = new QVBoxLayout(card);
    surface = label(name);
    surface->setAccessibleName(title + tr(" · 正面和背面"));
    surface->setAlignment(Qt::AlignCenter);
    surface->setMinimumSize(184, 168);
    surface->setBackgroundRole(QPalette::AlternateBase);
    surface->setAutoFillBackground(true);
    layout->addWidget(surface, 1);
    panels->addWidget(card, 1);
    return layout;
  };
  auto *left = panel(tr("账号皮肤"), remote, "currentSkin");
  model = label("currentSkinModel");
  model->setAlignment(Qt::AlignCenter);
  left->addWidget(model);
  read = button("readSkin", tr("读取当前皮肤"));
  stopRead = button("stopSkinRead", tr("取消读取"));
  save = button("saveSkin", tr("另存为 PNG…"));
  reset = button("resetSkin", tr("恢复默认皮肤…"));
  for (auto *b : {read, stopRead, save, reset})
    left->addWidget(b);

  auto *right = panel(tr("本地预览"), local, "localSkin");
  variant = new QComboBox(page);
  variant->setObjectName("skinModel");
  variant->setAccessibleName(tr("本地皮肤模型"));
  variant->addItems({tr("经典 · 宽手臂"), tr("纤细 · 窄手臂")});
  right->addWidget(variant);
  choose = button("chooseSkin", tr("选择皮肤文件…"));
  upload = button("uploadSkin", tr("上传并使用…"));
  discardSkin = button("discardSkin", tr("放弃预览"));
  for (auto *b : {choose, upload, discardSkin})
    right->addWidget(b);
  skinStatus = label("skinStatus");
  column->addWidget(skinStatus);
  column->addStretch();
  clearRemote();
  clearCandidate();
  reflow(page->width());
}

void AccountsSettingsSection::Form::reflow(int width) {
  const int unit = qMax(16, page->fontMetrics().height());
  auto direction = [width](int threshold) {
    return width < threshold ? QBoxLayout::TopToBottom
                             : QBoxLayout::LeftToRight;
  };
  panels->setDirection(direction(qMax(550, unit * 28)));
  defaultActions->setDirection(direction(unit * 24));
  accountActions->setDirection(direction(unit * 22));
}

void AccountsSettingsSection::Form::connectActions() {
  connect(page, &SettingsSection::refreshRequested, page, [this] {
    if (!page->state().dirty && !page->state().busy)
      load();
  });
  connect(retry, &QPushButton::clicked, page, [this] { load(true); });
  connect(accounts, &QListWidget::currentItemChanged, page,
          [this](QListWidgetItem *item) {
            if (action == Action::Idle && candidate.isNull()) {
              select(item ? item->data(Qt::UserRole).toUuid() : QUuid{});
              update();
            }
          });
  connect(login, &QPushButton::clicked, page, [this] { authenticate(false); });
  connect(refresh, &QPushButton::clicked, page, [this] { authenticate(true); });
  connect(cancel, &QPushButton::clicked, page, [this] { cancelAuth(); });
  connect(remove, &QPushButton::clicked, page, [this] { removeSelected(); });
  connect(defaults, &QComboBox::currentIndexChanged, page, [this](int index) {
    if (index < 0 || !defaults->currentData().isValid() || !permitted() ||
        !canSaveDefault())
      return synchronize();
    draft = defaults->currentData().toString();
    defaultError = Error::None;
    defaultMessage.clear();
    if (!dirtyDefault() && baseline != context.settings.defaultAccount)
      return synchronize();
    update();
  });
  connect(saveDefault, &QPushButton::clicked, page,
          [this] { commitDefault(); });
  connect(discardDefault, &QPushButton::clicked, page, [this] {
    if (action != Action::Idle)
      return;
    baseline = draft = context.settings.defaultAccount;
    defaultError = Error::None;
    defaultMessage.clear();
    synchronize();
  });
  connect(choose, &QPushButton::clicked, page, [this] { chooseFile(); });
  connect(save, &QPushButton::clicked, page, [this] { exportFile(); });
  connect(variant, &QComboBox::currentIndexChanged, page, [this](int index) {
    if (!candidate.isNull())
      local->setPixmap(
          preview(candidate, index == 1 && candidate.height() == 64));
  });
  connect(discardSkin, &QPushButton::clicked, page, [this] {
    if (action != Action::Idle)
      return;
    clearCandidate();
    skinStatus->clear();
    skinError = Error::None;
    synchronize();
  });
  connect(read, &QPushButton::clicked, page,
          [this] { startSkin(Action::Read); });
  connect(upload, &QPushButton::clicked, page,
          [this] { startSkin(Action::Upload); });
  connect(reset, &QPushButton::clicked, page,
          [this] { startSkin(Action::Reset); });
  connect(stopRead, &QPushButton::clicked, page, [this] {
    if (action == Action::Read && services.skins) {
      services.skins->cancel();
      finishSkin(Error::None, tr("已取消读取。"));
    }
  });

  if (auto *skins = services.skins.data()) {
    connect(skins, &SkinService::loaded, page,
            [this](const QImage &image, bool slim) {
              if (action != Action::Read)
                return;
              const auto *entry = profile(context, target);
              const auto now = access();
              if (!entry || target != selected || !entry->launchAccount() ||
                  !now.writable || now.savingProfiles)
                return finishSkin(Error::Operation,
                                  tr("账号或权限已更改，请刷新登录后重新读取皮肤。"));
              current = image;
              if (image.isNull()) {
                remote->setText(tr("当前没有自定义皮肤"));
                model->clear();
              } else {
                remote->setPixmap(preview(image, slim));
                model->setText(variant->itemText(slim ? 1 : 0));
              }
              finishSkin(Error::None,
                         image.isNull() ? tr("没有可另存的皮肤。")
                                        : tr("已读取当前皮肤。"));
            });
    connect(skins, &SkinService::changed, page, [this](bool restored) {
      if (action != (restored ? Action::Reset : Action::Upload))
        return;
      clearRemote();
      if (!restored)
        clearCandidate();
      finishSkin(Error::None, restored
                                  ? tr("已恢复默认皮肤。")
                                  : tr("上传成功。游戏内显示可能稍有延迟。"));
    });
    connect(skins, &SkinService::failed, page, [this](const QString &message) {
      if (skinActive())
        finishSkin(Error::Operation,
                   message); // SkinService 已限制为本地生成的错误。
    });
    connect(skins, &QObject::destroyed, page, [this] {
      services.skins.clear();
      clearRemote();
      if (skinActive())
        finishSkin(Error::Operation,
                   tr("皮肤服务已断开。重新连接后，请点击「读取当前皮肤」核对更改是否生效。"));
      else
        update();
    });
  }
  if (services.owner) {
    connect(services.owner, &QObject::destroyed, page, [this] {
      services.owner.clear();
      if (skinActive()) {
        if (services.skins)
          services.skins->cancel();
        return finishSkin(Error::Operation,
                          tr("账号服务已断开。请重新读取皮肤，确认更改是否生效。"));
      }
      if (action != Action::Idle) {
        if (action == Action::SaveDefault)
          defaultMessage.clear();
        end();
        accountError = Error::Operation;
        accountStatus->setText(tr("账号服务已断开，请稍后核对操作结果。"));
      }
      clearRemote();
      update();
    });
  }
  if (hasAccess()) {
    services.observe(page, [this, guard = QPointer(page)] {
      if (guard)
        synchronize();
    });
  }
  // 会话可能在页面打开期间自然过期。只检查内存，不发起网络请求。
  auto *expiry = new QTimer(page);
  expiry->setInterval(30000);
  connect(expiry, &QTimer::timeout, page, [this] {
    if (!page->isVisible() || action != Action::Idle || !loaded)
      return;
    // 避免在用户浏览账号或展开下拉列表时反复重建模型。
    for (int i = 0; i < accounts->count(); ++i) {
      const auto *item = accounts->item(i);
      if (!item->data(Qt::UserRole + 1).toBool())
        continue;
      const auto *entry = profile(context, item->data(Qt::UserRole).toUuid());
      if (!entry || !entry->launchAccount())
        return synchronize();
    }
  });
  expiry->start();
}

void AccountsSettingsSection::Form::load(bool retrying) {
  if (loading || action != Action::Idle || page->state().dirty)
    return;
  if (retrying &&
      (!loadFailed || !access().canRetryLoad || !services.retryLoad))
    return update();
  loading = true;
  update();
  QPointer guard(page);
  if (retrying && !services.retryLoad()) {
    if (guard) {
      loading = false;
      update();
    }
    return;
  }
  if (!guard)
    return;
  context.whenOnlineProfilesReady([this, guard](bool ok, const QString &) {
    if (!guard)
      return;
    loading = false;
    loaded = ok;
    loadFailed = !ok;
    if (!ok) {
      const QSignalBlocker b1(accounts), b2(defaults);
      accounts->clear();
      defaults->clear();
      select({});
      accountStatus->clear();
    }
    synchronize();
  });
}

void AccountsSettingsSection::Form::select(QUuid id) {
  if (id == selected)
    return;
  selected = id;
  clearRemote();
  skinError = Error::None;
  skinStatus->clear();
}

void AccountsSettingsSection::Form::synchronize(QUuid prefer) {
  if (action == Action::Read && services.skins) {
    const auto *entry = profile(context, target);
    const auto now = access();
    if (!entry || !entry->launchAccount() || !now.writable ||
        now.savingProfiles) {
      services.skins->cancel();
      return finishSkin(Error::Operation,
                        tr("账号或权限已更改，请刷新登录后重新读取皮肤。"));
    }
  }
  // 共享页面可能正在暂存列表。等钥匙串写入或回滚完成后再展示。
  if (!loaded || loading || action != Action::Idle || access().savingProfiles)
    return update();
  if (!dirtyDefault() && baseline != context.settings.defaultAccount) {
    baseline = draft = context.settings.defaultAccount;
    defaultMessage.clear();
    defaultError = Error::None;
  }
  QUuid wanted = prefer.isNull() ? selected : prefer;
  if (!candidate.isNull())
    wanted = candidateOwner;
  const QSignalBlocker b1(accounts), b2(defaults);
  accounts->clear();
  defaults->clear();
  defaults->addItem(tr("不指定默认账号"), QString{});
  int row = -1;
  int preferred = -1;
  for (const auto &entry : std::as_const(context.OnlineProfiles)) {
    const bool saved = key(entry.uuid) == context.settings.defaultAccount;
    const bool verified = entry.launchAccount().has_value();
    const auto status = verified                       ? tr("已验证")
                        : entry.refreshToken.isEmpty() ? tr("需重新登录")
                                                       : tr("需刷新登录");
    const auto name = playerName(entry);
    auto *item = new QListWidgetItem(tr("%1 · %2").arg(name, status) +
                                         (saved ? tr(" · 默认") : QString{}),
                                     accounts);
    item->setData(Qt::UserRole, entry.uuid);
    item->setData(Qt::UserRole + 1, verified);
    defaults->addItem(name, key(entry.uuid));
    if (entry.uuid == wanted)
      row = accounts->count() - 1;
    if (saved)
      preferred = accounts->count() - 1;
  }
  if (accounts->count()) {
    accounts->ensurePolished();
    accounts->setFixedHeight(3 * accounts->sizeHintForRow(0) + 2 * accounts->frameWidth());
  }
  if (row < 0 && candidate.isNull() && accounts->count())
    row = qMax(0, preferred);
  accounts->setCurrentRow(row);
  select(row >= 0 ? accounts->currentItem()->data(Qt::UserRole).toUuid()
                  : QUuid{});
  auto index = defaults->findData(draft);
  if (index < 0) {
    index = defaults->count();
    defaults->addItem(tr("账号已失效，请重新选择"),
                      accountId(draft).isNull() ? QVariant{} : QVariant(draft));
  }
  defaults->setCurrentIndex(index);
  const auto *entry = profile(context, selected);
  if (!entry || !entry->launchAccount())
    clearRemote();
  update();
}

void AccountsSettingsSection::Form::update() {
  const auto now = access();
  const bool idle = action == Action::Idle;
  const bool canAuth = services.authenticate && services.cancel;
  const bool writable =
      loaded && !loading && now.writable && !now.savingProfiles &&
      (canAuth || services.remove || services.skins || canSaveDefault());
  const bool edit = idle && writable;
  const auto *entry =
      loaded && !now.savingProfiles ? profile(context, selected) : nullptr;
  const bool valid = entry && entry->launchAccount().has_value();
  const bool authenticating =
      action == Action::Login || action == Action::Refresh;
  const bool cancellable = authenticating && services.owner &&
                           services.cancel && !now.savingProfiles &&
                           now.cancellableRequest == request;
  const bool skinDraft = !candidate.isNull();
  const bool skinReady = edit && services.skins && valid;
  accounts->setEnabled(loaded && idle && !skinDraft && !now.savingProfiles);
  accounts->setVisible(accounts->count() > 0);
  login->setEnabled(edit && canAuth);
  refresh->setEnabled(edit && canAuth && entry &&
                      !entry->refreshToken.isEmpty());
  cancel->setVisible(cancellable);
  cancel->setEnabled(cancellable);
  login->setVisible(!cancellable);
  refresh->setVisible(!cancellable);
  remove->setVisible(!cancellable);
  remove->setEnabled(edit && services.remove && entry && !skinDraft);
  retry->setVisible(loadFailed);
  retry->setEnabled(loadFailed && !loading && now.canRetryLoad &&
                    services.retryLoad);

  QStringList reasons;
  if (loading || (!loaded && !loadFailed)) {
    reasons << tr("正在读取微软账号…");
  } else if (loadFailed) {
    reasons << tr("账号读取失败。请检查账号配置文件 onlineProfiles.json 和系统钥匙串后重试。");
    if (!services.retryLoad || !hasAccess())
      reasons << tr("暂时无法重新读取账号。解决问题后请重启启动器。");
    else if (!now.canRetryLoad)
      reasons << tr("请等启动器空闲后重试。");
  } else if (!hasAccess()) {
    reasons << tr("账号服务未连接，当前仅可浏览。");
  } else if (now.savingProfiles) {
    reasons << tr("正在保存账号，登录凭据将存入系统钥匙串。");
  } else if (!now.writable && idle) {
    reasons << tr(
        "当前无法更改账号，请稍后再试。");
  } else if (idle) {
    if (!accounts->count())
      reasons << tr("请使用拥有 Minecraft Java 版的微软账号登录。");
    else if (entry && !valid)
      reasons << (entry->refreshToken.isEmpty()
                      ? tr("请重新登录后再启动游戏。")
                      : tr("请点击「刷新登录」验证此账号，或重新登录。"));
    if (!canAuth)
      reasons << tr("暂时无法登录或刷新微软账号。");
    if (!services.remove)
      reasons << tr("当前无法从启动器移除账号。");
  }
  availability->setText(reasons.join(' '));
  availability->setVisible(!reasons.isEmpty());
  accountStatus->setVisible(!now.savingProfiles &&
                            !accountStatus->text().isEmpty());

  const bool conflict = dirtyDefault() &&
                        baseline != context.settings.defaultAccount &&
                        action != Action::SaveDefault;
  const bool missing = !now.savingProfiles && !draft.isEmpty() &&
                       !profile(context, accountId(draft));
  const bool invalid = conflict || (dirtyDefault() && missing);
  defaults->setEnabled(edit && canSaveDefault());
  saveDefault->setEnabled(edit && canSaveDefault() && dirtyDefault() &&
                          !invalid);
  discardDefault->setEnabled(idle && dirtyDefault());
  QString defaultHint = defaultMessage;
  if (conflict)
    defaultHint =
        tr("其他页面已更改默认账号。点击「取消更改」查看最新设置，再重新选择。");
  else if (!canSaveDefault())
    defaultHint = tr("请先在「常规」中完成首次设置，再保存默认账号。");
  else if (missing)
    defaultHint = tr("此账号已移除。请选择其他账号，或选择「不指定默认账号」。");
  defaultStatus->setText(defaultHint);
  defaultStatus->setVisible(!defaultHint.isEmpty());

  read->setVisible(action != Action::Read);
  stopRead->setVisible(action == Action::Read);
  read->setEnabled(skinReady);
  save->setEnabled(skinReady && !current.isNull());
  reset->setEnabled(skinReady);
  choose->setEnabled(skinReady);
  variant->setEnabled(skinReady && candidate.height() == 64);
  upload->setEnabled(skinReady && skinDraft && candidateOwner == selected);
  discardSkin->setEnabled(idle && skinDraft);
  QString hint;
  if (!services.skins)
    hint = tr("皮肤服务未连接。");
  else if (skinDraft && (!entry || selected != candidateOwner))
    hint = tr("预览皮肤所用的账号已不可用。请重新登录该账号或放弃预览。");
  else if (valid)
    hint = tr("更改「%1」的 Java 版皮肤会影响使用此账号的所有实例。")
               .arg(playerName(*entry));
  if (skinDraft)
    hint += tr(" 上传或放弃预览后可以切换账号。");
  skinHint->setText(hint);
  skinHint->setVisible(!hint.isEmpty());
  skinStatus->setVisible(!skinStatus->text().isEmpty());
  const auto error = loadFailed                    ? Error::Load
                     : invalid                     ? Error::Validation
                     : defaultError != Error::None ? defaultError
                     : accountError != Error::None ? accountError
                                                   : skinError;
  page->setState({.writable = writable,
                  .dirty = dirtyDefault() || skinDraft,
                  .busy = !idle,
                  .error = error});
}

bool AccountsSettingsSection::Form::begin(Action next, QUuid id) {
  QPointer guard(page);
  action = next;
  request = QUuid::createUuid();
  target = id;
  update();
  // stateChanged 连接可以同步改变权限、默认账号、服务或当前操作。
  if (!guard || action != next)
    return false;
  const auto now = access();
  if (!now.writable || now.savingProfiles ||
      (!id.isNull() && !profile(context, id)) ||
      (next == Action::SaveDefault &&
       baseline != context.settings.defaultAccount)) {
    const auto message = tr("账号或权限已变化，请重新确认。");
    if (skinActive()) {
      skinError = Error::Operation;
      skinStatus->setText(message);
    } else if (next == Action::SaveDefault) {
      defaultError = Error::Operation;
      defaultMessage = message;
    } else {
      accountError = Error::Operation;
      accountStatus->setText(message);
    }
    end();
    synchronize();
    return false;
  }
  return true;
}

void AccountsSettingsSection::Form::end() {
  action = Action::Idle;
  request = QUuid{};
  target = QUuid{};
}

void AccountsSettingsSection::Form::authenticate(bool renewing) {
  const QUuid id = renewing ? selected : QUuid{};
  const auto *entry = profile(context, id);
  if (!permitted() || !services.authenticate || !services.cancel ||
      (renewing && (!entry || entry->refreshToken.isEmpty())))
    return synchronize();
  accountError = Error::None;
  accountStatus->setText(renewing ? tr("正在重新验证账号和游戏所有权…")
                                  : tr("请在系统浏览器中完成微软授权。"));
  if (!begin(renewing ? Action::Refresh : Action::Login, id))
    return;
  const QUuid ticket = request;
  QPointer guard(page);
  auto done = [this, guard, ticket](AuthResult result, QUuid actual) {
    if (guard && request == ticket)
      finishAuth(result, actual);
  };
  const bool accepted = services.authenticate(ticket, id, done);
  if (!guard || request != ticket)
    return;
  if (!accepted)
    done(AuthResult::Failed, {});
  else
    update();
}

void AccountsSettingsSection::Form::finishAuth(AuthResult result,
                                               QUuid actual) {
  const auto *entry = profile(context, actual);
  if (result == AuthResult::Saved && ((!target.isNull() && target != actual) ||
                                      !entry || !entry->launchAccount()))
    result = AuthResult::Failed;
  end();
  switch (result) {
  case AuthResult::Saved:
    accountStatus->setText(tr("已验证并保存微软账号。"));
    break;
  case AuthResult::Cancelled:
    accountStatus->setText(tr("已取消本次认证。"));
    break;
  case AuthResult::Failed:
    accountError = Error::Operation;
    accountStatus->setText(
        tr("认证未完成。请检查网络、账号和游戏所有权后重新登录。"));
    break;
  case AuthResult::SaveFailed:
    accountError = Error::Save;
    accountStatus->setText(
        tr("无法保存账号。请检查系统钥匙串后重试。登录凭据不会以明文保存。"));
    break;
  }
  synchronize(result == AuthResult::Saved ? actual : QUuid{});
}

void AccountsSettingsSection::Form::cancelAuth() {
  const auto now = access();
  if ((action != Action::Login && action != Action::Refresh) ||
      !services.cancel || now.cancellableRequest != request ||
      now.savingProfiles)
    return update();
  QPointer guard(page);
  const auto ticket = request;
  const bool cancelled = services.cancel(ticket);
  if (!guard || request != ticket)
    return;
  if (cancelled)
    finishAuth(AuthResult::Cancelled, {});
  else {
    accountStatus->setText(tr("未能取消，请等待本次认证的最终结果。"));
    update();
  }
}

void AccountsSettingsSection::Form::removeSelected() {
  const auto id = selected;
  const auto *entry = profile(context, id);
  if (!permitted() || !services.remove || !entry || !candidate.isNull())
    return synchronize();
  const QString name = playerName(*entry);
  const auto previousDefault = context.settings.defaultAccount;
  const bool clear =
      previousDefault == key(id) && !dirtyDefault() && canSaveDefault();
  auto prompt = tr("从此启动器移除「%1」及其已保存的登录信息？\n使用此账号的实例仍保留原选择。"
                   "下次启动时，请重新登录或选择其他账号。")
                    .arg(name);
  if (clear)
    prompt += tr("\n同时会清除默认账号设置。");
  else if (previousDefault == key(id))
    prompt += tr("\n请单独保存新的默认账号。");
  if (!confirmed(page, tr("移除微软账号"), prompt, tr("移除账号")))
    return;
  // 确认框有嵌套事件循环，不能沿用进入确认框前的权限或列表引用。
  entry = profile(context, id);
  if (!permitted() || selected != id || !entry || playerName(*entry) != name ||
      previousDefault != context.settings.defaultAccount ||
      !candidate.isNull() || (clear && (!canSaveDefault() || dirtyDefault()))) {
    accountError = Error::Operation;
    accountStatus->setText(tr("账号、默认选择或权限已变化，请重新确认。"));
    return synchronize();
  }
  accountError = Error::None;
  accountStatus->setText(tr("正在移除账号并更新系统钥匙串…"));
  if (!begin(Action::Remove, id))
    return;
  auto done = [this, guard = QPointer(page), ticket = request, id,
               clear](bool ok) {
    if (!guard || request != ticket)
      return;
    end();
    if (!ok || profile(context, id)) {
      accountError = Error::Save;
      accountStatus->setText(
          tr("移除未完成。请检查账号列表与系统钥匙串后重试。"));
      return synchronize();
    }
    accountStatus->setText(tr("已移除账号。使用此账号的实例需重新登录或选择其他账号。"));
    if (clear && context.settings.defaultAccount == key(id) &&
        baseline == key(id)) {
      draft.clear();
      defaultMessage = tr("该账号已移除。请点击「保存默认账号」清除原来的选择。");
      synchronize();
      if (permitted() && canSaveDefault())
        commitDefault();
    } else {
      synchronize();
    }
  };
  if (!services.remove(id, done))
    done(false);
}

void AccountsSettingsSection::Form::commitDefault() {
  if (!permitted() || !dirtyDefault() || !canSaveDefault() ||
      context.settings.defaultAccount != baseline)
    return synchronize();
  const auto id = accountId(draft);
  if (!draft.isEmpty() && !profile(context, id))
    return synchronize();
  defaultError = Error::None;
  defaultMessage = tr("正在保存默认账号…");
  if (!begin(Action::SaveDefault, id))
    return;
  QPointer guard(page);
  const bool initialized = context.settings.initialized;
  bool saved = false;
  if (services.saveDefault) {
    saved = services.saveDefault(baseline, draft);
  } else if (initialized && !context.requireInit) {
    auto candidateSettings = context.settings;
    candidateSettings.defaultAccount = draft;
    saved =
        context.saveLauncherSettings(std::move(candidateSettings)).has_value();
  }
  if (!guard || action != Action::SaveDefault)
    return;
  end();
  if (!saved || context.settings.defaultAccount != draft ||
      context.settings.initialized != initialized) {
    defaultError = Error::Save;
    defaultMessage =
        tr("默认账号保存失败。请检查配置目录的写入权限后重试，或点击「取消更改」。");
    return synchronize();
  }
  baseline = draft;
  defaultMessage = tr("已保存默认账号。");
  synchronize();
  emit page->defaultAccountSaved();
}

void AccountsSettingsSection::Form::clearRemote() {
  current = {};
  remote->setText(tr("暂无皮肤预览"));
  model->clear();
}

void AccountsSettingsSection::Form::clearCandidate() {
  candidate = {};
  candidateOwner = QUuid{};
  const QSignalBlocker block(variant);
  variant->setCurrentIndex(0);
  local->setText(tr("64×64 或旧版 64×32 PNG\n最大 256 KiB"));
}

void AccountsSettingsSection::Form::failSkin(const QString &message,
                                             Error error) {
  skinStatus->setText(message);
  skinError = error;
  synchronize();
}

void AccountsSettingsSection::Form::chooseFile() {
  const auto id = selected;
  const auto *before = profile(context, id);
  if (!permitted() || !services.skins || !before || !before->launchAccount())
    return failSkin(tr("请先登录或刷新所选账号的登录状态，再管理皮肤。"));
  const auto path = QFileDialog::getOpenFileName(page, tr("选择皮肤"), {},
                                                 tr("PNG 图片 (*.png *.PNG)"));
  if (path.isEmpty())
    return;
  const auto *entry = profile(context, id);
  if (!permitted() || !services.skins || id != selected || !entry ||
      !entry->launchAccount())
    return failSkin(tr("账号或权限已变化，请重新选择。"));
  QFile file(path);
  if (!QFileInfo(file).isFile() || !file.open(QIODevice::ReadOnly))
    return failSkin(tr("无法打开皮肤文件。"), Error::Validation);
  auto image = SkinService::decode(file.read(SkinService::maxPngSize + 1));
  if (!image)
    return failSkin(image.error() + (candidate.isNull()
                                         ? QString{}
                                         : tr("已保留上一次的预览。")),
                    Error::Validation);
  candidate = *image;
  candidateOwner = id;
  if (candidate.height() == 32) {
    const QSignalBlocker block(variant);
    variant->setCurrentIndex(0);
  }
  local->setPixmap(preview(candidate, variant->currentIndex() == 1));
  skinError = Error::None;
  skinStatus->setText(
      candidate.height() == 32
          ? tr("仅在本地预览。旧版皮肤只支持经典模型。")
          : tr("仅在本地预览。请核对手臂宽度，确认上传后才会发送皮肤。"));
  update();
}

void AccountsSettingsSection::Form::exportFile() {
  const auto id = selected;
  const auto imageKey = current.cacheKey();
  if (!permitted() || current.isNull())
    return synchronize();
  const auto path = QFileDialog::getSaveFileName(
      page, tr("保存当前皮肤"), "skin.png", tr("PNG 图片 (*.png)"));
  if (path.isEmpty())
    return;
  const auto *entry = profile(context, id);
  if (!permitted() || !entry || !entry->launchAccount() || selected != id ||
      current.isNull() || imageKey != current.cacheKey())
    return failSkin(tr("账号或皮肤已变化，请重新读取后另存。"));
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly) || !current.save(&file, "png") ||
      !file.commit())
    return failSkin(tr("无法保存 PNG。请检查目标目录权限和剩余空间。"),
                    Error::Save);
  skinError = Error::None;
  skinStatus->setText(tr("已保存当前皮肤。"));
  update();
}

void AccountsSettingsSection::Form::startSkin(Action next) {
  const auto id = selected;
  const auto *entry = profile(context, id);
  if (!permitted() || !services.skins || !entry || !entry->launchAccount())
    return failSkin(tr("请先登录或刷新所选账号的登录状态。"));
  const auto name = playerName(*entry);
  const bool slim = variant->currentIndex() == 1;
  const auto imageKey = candidate.cacheKey();
  if (next == Action::Upload && (candidate.isNull() || candidateOwner != id ||
                                 (slim && candidate.height() != 64)))
    return failSkin(tr("请重新选择皮肤并检查模型。"), Error::Validation);
  if (next != Action::Read) {
    const auto prompt = next == Action::Reset
                            ? tr("将「%1」恢复为默认皮肤？").arg(name)
                            : tr("将这张 PNG 上传到 Minecraft "
                                 "Services，替换「%1」的皮肤？\n模型为%2。")
                                  .arg(name, variant->currentText());
    if (!confirmed(page, tr("确认更改皮肤"), prompt,
                   next == Action::Reset ? tr("恢复默认皮肤") : tr("上传并使用")))
      return;
  }
  entry = profile(context, id);
  if (!permitted() || !services.skins || !entry || playerName(*entry) != name ||
      id != selected ||
      (next == Action::Upload &&
       (candidateOwner != id || imageKey != candidate.cacheKey() ||
        slim != (variant->currentIndex() == 1))))
    return failSkin(tr("账号、皮肤或权限已变化，请重新确认。"));
  skinError = Error::None;
  skinStatus->setText(next == Action::Read
                          ? tr("正在读取当前皮肤…")
                          : tr("正在更改皮肤。若网络中断，请重新读取皮肤，确认更改是否生效。"));
  if (!begin(next, id))
    return;
  // 令牌只存在于这次同步交给 SkinService 的快照中。
  entry = profile(context, id);
  if (!services.skins || !access().writable || !entry)
    return finishSkin(Error::Operation, tr("账号或权限已变化，请稍后重试。"));
  const auto account = entry->launchAccount();
  if (!account || account->uuid != id)
    return finishSkin(Error::Operation, tr("登录已失效，请点击「刷新登录」。"));
  if (next == Action::Read) {
    clearRemote();
    services.skins->load(*account);
  } else if (next == Action::Upload) {
    services.skins->upload(*account, candidate, slim);
  } else {
    services.skins->reset(*account);
  }
}

void AccountsSettingsSection::Form::finishSkin(Error error,
                                               const QString &message) {
  if (error != Error::None)
    clearRemote();
  end();
  skinError = error;
  skinStatus->setText(message);
  synchronize();
}

AccountsSettingsSection::AccountsSettingsSection(AppContext &context,
                                                 Services services,
                                                 QWidget *parent)
    : SettingsSection(SaveMode::Managed, parent),
      form(std::make_unique<Form>(this, context, std::move(services))) {
  setObjectName("accountsSettingsSection");
}

AccountsSettingsSection::~AccountsSettingsSection() {
  if (form->skinActive() && form->services.skins)
    form->services.skins->cancel();
}

void AccountsSettingsSection::resizeEvent(QResizeEvent *event) {
  SettingsSection::resizeEvent(event);
  form->reflow(event->size().width());
}

void AccountsSettingsSection::showEvent(QShowEvent *event) {
  SettingsSection::showEvent(event);
  // 容器会跳过有草稿的页面，返回时仍应复核会话有效期和基线。
  if (state().dirty && !state().busy)
    form->synchronize();
}

SettingsPage::Page
makeAccountsSettingsPage(AppContext &context,
                         AccountsSettingsSection::Services services) {
  return {QStringLiteral("accounts"), AccountsSettingsSection::tr("游戏账号"),
          QIcon::fromTheme(QStringLiteral("avatar-default"),
                           QIcon(new AccountIcon)),
          30, [&context, services = std::move(services)](QWidget *parent) {
            return new Section(context, services, parent);
          }};
}
