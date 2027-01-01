# 导出 Modrinth 整合包

在首页选择实例，打开右侧「复制、备份与存档 → 复制与迁移」，点击「导出 Modrinth 整合包…」。「安装时下载」列出接收方需要下载的文件，「待处理」列出需要手动核对或补装的项目。在「配置文件」中选择要分享的内容，再选择游戏目录以外的新 `.mrpack` 文件。导出前请检查配置是否含有私人信息。

## 文件与 API

| 新文件 | 职责 |
| --- | --- |
| [include/InstallVersion/PackExport.hpp](../../include/InstallVersion/PackExport.hpp) | 只读预览结果、核对范围、选择与导出 API |
| [src/InstallVersion/PackExport_p.hpp](../../src/InstallVersion/PackExport_p.hpp) | 内部扫描快照、摘要、解析接口和测试专用端口 |
| [src/InstallVersion/PackExport.cpp](../../src/InstallVersion/PackExport.cpp) | 构造清单、生成处理说明、写 ZIP、回读与原子发布 |
| [src/InstallVersion/PackExportFiles.cpp](../../src/InstallVersion/PackExportFiles.cpp) | 读实例版本与来源、筛选可导出内容、核对实际文件和共享资源库链接 |
| [src/InstallVersion/PackExportModrinth.cpp](../../src/InstallVersion/PackExportModrinth.cpp) | 按 SHA-512 批量查询版本，再校验项目、文件、环境和直接必需前置 |
| [include/Gui/PackExportDialog.hpp](../../include/Gui/PackExportDialog.hpp)、[src/Gui/PackExportDialog.cpp](../../src/Gui/PackExportDialog.cpp) | 独立 Qt 对话框，后台预览和导出，取消、重试和确认 |
| [tests/packexport/CMakeLists.txt](../../tests/packexport/CMakeLists.txt)、[Fixture.hpp](../../tests/packexport/Fixture.hpp) | 共享本地模拟服务 `tests/resources/MockApi.hpp`，独立构建和临时实例 |
| [tests/packexport/PackExportTest.cpp](../../tests/packexport/PackExportTest.cpp)、[PackExportDialogTest.cpp](../../tests/packexport/PackExportDialogTest.cpp) | 核心与真实导入往返、Qt 离屏交互回归 |

`PackExport::preview(game, lookup, stopToken)` 和 `plan.write(selection, absolutePath, stopToken)` 返回 `std::expected<..., QString>`，同步执行，请放入工作线程。持有 `InstanceModLock` 扫描和写出，不在等待联网或用户确认期间占锁。对话框只捕获目录、选择和快照的值，取消使用 `std::stop_source`。成功导出后保留对话框，方便复制清单。关闭返回值不表示是否导出。

- `dependencies()` 提供 Minecraft 和至多一个加载器的精确版本。独立实例取 `zml/config.json`，版本绑定实例取 `zml/version.json` 并检查入口 JSON。支持原版、Fabric、Quilt、Forge、NeoForge。缺失明确记录、托管依赖、多加载器或不支持的加载器会报错，不按目录名猜版本。
- `files()` 给出已核实路径、项目 ID、发布 ID、展示版本和原始文件条目。按 [Modrinth .mrpack 格式](https://support.modrinth.com/en/articles/8802351-modrinth-modpack-format-mrpack) 生成 UTF-8 根清单 `modrinth.index.json`。用户填写包名和包版本号。下载引用含相对路径、SHA-1、SHA-512、字节数、HTTPS URL、客户端和服务端标记。可用 `manifest(name, versionId)` 预览将写入的清单。
- `candidates()` 是仅限本次快照的可选 UTF-8 配置及其原文。将审核过的相对路径填入 `Selection::overrides`，默认空。仅接受 `config/` 和 `defaultconfigs/` 下的 cfg、conf、properties、toml、ini、json、json5、jsonc、yml、yaml。归档路径固定为 `overrides/<相对路径>`。单项上限 1 MiB，候选合计 32 MiB。剔除隐藏项、链接、凭据相关路径、二进制、可识别的敏感内容。`excluded()` 列出扫描范围内被略过的项目。存档、日志、截图、账号、JVM、启动器私有文件及本机游戏设置不会写入 ZIP。人工检查仍是必要步骤，无法识别所有第三方配置中的隐私。
- `unresolved()` 列出未核实来源、已知受限文件、缺失文件、必需前置或不支持的资源。界面可复制 `manualChecklist()`，只含相对路径和处理说明，已知的 CurseForge 数字编号也可用于人工查找。默认拒绝有待办项的导出。用户逐次确认 `Selection::allowIncomplete` 后，包名带“[不完整]”，标准 `summary` 声明缺项数。处理清单不写入归档，没有强制打包 JAR 的选项。
- 目标必须为游戏根目录外的绝对路径和新 `.mrpack` 文件。先写同目录 `QTemporaryFile`，回读与预览逐字节比较，重新扫描实例并复核目标目录与暂存文件身份，最后用平台 `moveFileNoReplace` 发布。取消、校验失败、实例变化和目标重名均保留原文件，不写实例。

## 联网与兼容范围

1. `Lookup::Offline` 为默认值，预览不联网，下载项会标为待处理。`Lookup::Modrinth` 仅核对有来源记录的文件，包括实例索引、共享资源库及导入清单中可复核的引用。`Lookup::IncludeUnknown` 还允许核对本地未知来源的 JAR / ZIP。已知的 CurseForge 及其他受限来源不发给 Modrinth。不读取 API Key，不上传文件、实例路径、账号或配置。
2. 仅向官方 API [按哈希查询版本](https://docs.modrinth.com/api/operations/versionsfromhashes/) 和 [查询项目](https://docs.modrinth.com/api/operations/getprojects/)，每批最多 50 个。响应上限 8 MiB，不跟随 API 重定向。失败会停止后续请求并列出未核实项。正式构建中没有自定义服务地址。导出只引用已核对的 `cdn.modrinth.com` 发布文件，不下载文件，不把 JAR、资源包 ZIP 或光影包 ZIP 原件塞进归档。
3. 核对公开项目/发布状态、发布 ID 与版本号、项目类型、当前 Minecraft、模组加载器、文件大小和双摘要。不接受含凭据、签名参数或片段的 URL。按[版本环境](https://modrinth.com/news/article/new-environments/)映射到两端标记，缺少新版字段才回退旧项目的 `client_side/server_side`。专用服务端文件标记客户端不支持，现有导入器会跳过。可单机使用的服务端模组标记客户端可选，两端任一可用的模组标记两端可选。未知环境列入待处理。
4. 只处理 `mods/*.jar`、`resourcepacks/*.zip`、`shaderpacks/*.zip` 和上述配置范围。脚本等其他已知内容目录会提醒人工处理。最多扫描 20000 个条目，单个下载文件上限 4 GiB，清单上限 16 MiB。没有待办项也不代表游戏兼容性、所有间接依赖或分发许可都已证明。

## 测试

在仓库根目录运行以下命令。

```sh
cmake -S tests/packexport -B build/packexport-tests
cmake --build build/packexport-tests -j2
ctest --test-dir build/packexport-tests --output-on-failure
```

测试使用模拟服务核对导出清单、文件哈希和重新导入结果。导出成功不保证游戏兼容性或分发许可。
