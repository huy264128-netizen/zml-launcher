# 设置页接入约定

[LauncherPages.cpp](../src/Gui/LauncherPages.cpp) 中的 `registerLauncherPages()` 将九个分类注册到同一个 [SettingsPage](../include/Gui/SettingsPage.hpp)。[SettingsPage.cpp](../src/Gui/SettingsPage.cpp) 负责导航、状态显示和关闭保护。

`SettingsPage` 与 `HomePage` 一样继承 `QWidget`。`TabManager` 只注册一个“设置”一级入口。左栏是带图标的 `QListWidget`，点击或用方向键、Home、End 切换分类。右侧使用 `QStackedWidget`，各分类独立滚动。窄窗会收缩左栏，省略的标题仍可通过提示、辅助功能名称和右侧标题读取。子页直接提供控件，无需另建标签栏、设置对话框或自己的滚动外壳。

## 公共接口

包含 `#include "Gui/SettingsPage.hpp"`。下列声明在各自类的作用域内。`Page` 是注册描述，`SettingsSection` 是承载表单的 QWidget，可直接构造、组合已有控件或派生业务类。

```cpp
// SettingsPage
struct Page {
  QString key;
  QString title;
  QIcon icon;
  int order = 0;
  std::function<SettingsSection *(QWidget *parent)> create;
};

explicit SettingsPage(QWidget *parent = nullptr);
[[nodiscard]] bool registerPage(Page page);
[[nodiscard]] bool selectPage(const QString &key);
[[nodiscard]] QString currentPageKey() const;
[[nodiscard]] QStringList pageKeys() const;
[[nodiscard]] QStringList pendingPageKeys() const;
void refreshCurrentPage();

signals:
  void currentPageChanged(const QString &key);
  void closeBlocked(const QString &key);
```

```cpp
// SettingsSection
enum class SaveMode { Immediate, Explicit, Managed };
enum class Error { None, Load, Validation, Save, Operation };
struct State {
  bool writable = false;
  bool dirty = false;
  bool busy = false;
  Error error = Error::None;
  bool operator==(const State &) const = default;
};

explicit SettingsSection(SaveMode mode, QWidget *parent = nullptr);
[[nodiscard]] SaveMode saveMode() const;
[[nodiscard]] State state() const;
[[nodiscard]] bool canWrite() const;
void setState(State state);

signals:
  void stateChanged();
  void refreshRequested();
  void applyRequested();
  void discardRequested();
```

### 注册、激活与释放

- `key` 使用稳定的、区分大小写的常量。空键、首尾空白、重复键、全空白标题和空工厂返回 `false`，保留原注册。标题可翻译，同名不影响寻址。
- 分类图标统一用 [LauncherIcon](../src/Gui/LauncherIcon_p.hpp) 创建，例如 `LauncherIcon::make(LauncherIcon::Downloads)`。未提供图标时显示内置四格图形。保留 `QIcon` 到绘制时再取色，切换主题和跨屏时不需要重新注册分类。
- `order` 升序，同序保持注册顺序。首次显示默认选排序首项。显式选择或显示后，新增分类不会抢走当前选择。空容器的当前键为空。`selectPage` 对未知键返回 `false`，不改变当前页。返回 `true` 表示键存在，隐藏时只记选择。
- 工厂在首次实际显示分类时于 GUI 线程调用，传入给定的 `parent` 创建新子页。返回 `nullptr` 时显示错误与重试。只在创建成功后缓存实例。切换、隐藏、最小化均保留表单。Qt 父子关系负责随容器释放，不要复用另一个父对象的页面、手动删除或设置 `WA_DeleteOnClose`。
- 当前项切换时发 `currentPageChanged`。进入分类、重新显示容器或对可见容器调用 `refreshCurrentPage()` 时，只有当前页在 `!dirty && !busy` 下收到 `refreshRequested`。加载控件用 `QSignalBlocker` 或区分用户事件，避免程序填值触发保存。后台结果和服务通知也要检查草稿及其基线。
- 共享服务由工厂明确注入。`AppContext`、唯一的 `DownloadManager` 和 `TabManager` 要比窗口存活更久。延迟工厂不能以引用捕获已经返回的注册函数局部变量。跨页面回调使用接收者上下文或 `QPointer`，异步任务只携带必要的值快照。业务页无需获取容器或查找其内部控件。

### 保存、权限和关闭

| 模式 | 子页责任 | 容器动作 |
| --- | --- | --- |
| `Immediate` | 明示生效范围和时长，只在用户触发且有权时执行。失败恢复已确认值并说明错误。 | 显示即时生效状态，不提供外层按钮。 |
| `Explicit` | 首次编辑即置 `dirty`。连接 `applyRequested` 校验并提交，连接 `discardRequested` 恢复上次有效值。 | 提供本页“应用”和“取消更改”。按钮只发请求，不替页面写入或清掉草稿。 |
| `Managed` | 为多动作服务提供自己的保存、仅本次使用、放弃或取消入口。仍须报告未提交的编辑和在途提交。 | 显示操作状态，不重复提供通用按钮。 |

1. 初始只读。`canWrite()` 要求 `writable && !busy && error != Error::Load`。子页按真实服务状态更新 `setState`，禁用对应编辑控件，并在执行每个写操作前复核业务权限、目标身份及锁。列表浏览、重试、取消授权可以保留。容器不会代替服务授权。无权限、未加载或无服务时不能模拟成功。
2. 显式应用还要求 `dirty` 且无 `Validation` 错误。异步操作开始前置 `busy`，写入确认前保留 `dirty`。先连接完成回调，再提交请求，兼容同步完成和拒绝受理。失败保留草稿、解除忙碌并报告 `Save` 等错误，允许重试。只要当前未忙，即使权限刚被撤回，仍可取消本地草稿。取消不撤销其他已完成的安装、登录或服务写入。
3. `setState` 一次替换四个字段，仅值变化时发 `stateChanged`。公共状态只传标志和错误枚举。详细错误留在子页并脱敏，使用纯文本。令牌、口令、API Key、认证请求和实际账号对象不能进入注册描述、公共状态、动态属性、工具提示或日志。
4. `pendingPageKeys()` 按显示顺序列出所有 `dirty || busy` 的分类。这里的 `busy` 用于必须在退出前处理的操作。长任务要有结束、失败或适用的取消路径，可安全离开的只读轮询不必锁住退出。切换分类和一级导航不提交、不丢弃。
5. 关闭设置页或宿主窗口时，容器优先定位当前待处理页，否则定位第一项，发出 `closeBlocked` 并弹出退出提示。提示列出其他待处理分类，默认返回设置。`Managed` 页继续使用页内操作。已有任务运行时，提示用户等待完成后再退出。
6. `Explicit` 页可以在提示中保存或放弃本页更改，沿用页内按钮的权限检查和请求信号。提交后等子页报告 `!busy && !dirty && error == Error::None`，再通过宿主 `close()` 检查其余分类和游戏会话。保存失败保留草稿，允许重试。保存中取消退出不会中断写入。直接销毁对象或强制终止进程不产生可拦截的关闭请求。

## 分类与服务

| 顺序 | 键 | 界面与实现 | 保存范围 |
| --- | --- | --- | --- |
| 10 | `general` | [常规](settings-pages/general.md) | 默认目录、新目录的运行方式、界面语言与首次设置。主题由[主题中心](themes/THEME-CENTER.md)独立保存 |
| 20 | `java` | [Java 运行时](settings-pages/java.md) | Java 列表、首选运行时、扫描和自动管理选项 |
| 30 | `accounts` | [游戏账号](settings-pages/accounts.md) | 微软登录、默认账号和皮肤 |
| 40 | `downloads` | [下载与网络](settings-pages/downloads.md) | 本次运行的并发上限 |
| 45 | `mirrors` | [镜像源](settings-pages/downloads.md#镜像源) | 下载源优先级、本次运行的 CurseForge 密钥 |
| 50 | `assistant` | [AI 助手](settings-pages/assistant.md) | 模型配置、连接测试与凭据 |
| 60 | `cloud` | [云存储](settings-pages/cloud.md) | 存储账号、凭据和服务能力检测 |
| 70 | `storage` | [存储与备份](settings-pages/storage.md) | 空间占用、回收预览和实例备份 |
| 80 | `updates` | [启动器更新](settings-pages/updates.md) | 启动检查、下载、校验和安装 |

各分类共享 `AppContext`。保存时以最新设置为基础，只更新本页字段。待保存的字段与其他页面的修改冲突时，表单保留草稿。首次设置由常规页完成。Java 列表、默认账号和启动检查偏好分别通过 `saveJavaSettings`、`saveDefaultAccount` 和 `saveCheckLauncherUpdates` 保存，不改变首次设置状态。

首页的 `settingsRequested` 和助手的模型设置按钮会选中对应分类。窗口关闭受到阻止时，`closeBlocked` 将导航切回待处理的设置页。各页通过 `QPointer` 或带接收者的信号连接跟踪其他页面的生命周期。

## 测试

[容器测试](../tests/settings-page/)覆盖分类顺序、延迟创建、草稿、异步提交和关闭保护。[启动流程测试](../tests/offline/)覆盖首次设置、首页导航和共享服务。

```sh
cmake -S tests/settings-page -B build/settings-page-tests
cmake --build build/settings-page-tests -j2
ctest --test-dir build/settings-page-tests --output-on-failure
```
