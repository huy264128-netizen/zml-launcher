# 实例逻辑分组

`DotMinecraft` 持有 `QList<InstanceNode> instanceNodes`。每项只有 `parent`、`child`
两个字符串，表示 child 属于 parent；由 `ArrayConfigManager<InstanceNode>` 管理，
保存到游戏根目录的 `zml/instanceNodes.json`。

```json
[
  {"parent": "收藏", "child": "原版"},
  {"parent": "原版", "child": "1.21.1"},
  {"parent": "", "child": "空集合"}
]
```

假设 `1.21.1` 是真实实例，这里 `收藏`、`原版`、`空集合` 是集合。
`收藏` 没有出现在任何父节点下，自动属于根目录；没有配置关系的实例也属于根目录。
空 parent 可显式声明根节点，尤其用于保存空集合，不需要额外的集合列表或类型字段。
不存在于真实实例列表中的非空节点名称按集合解释。

集合名称不能与任何真实实例重名，真实实例不能作为父集合。
每个子节点只能出现一次，重复关系、多父节点、自引用和间接循环均拒绝。
校验会把所有未指定父节点的节点连接到唯一的隐式根目录，再从根遍历；
必须覆盖全部实例和集合，因此分离的环也会拒收。多个顶层集合是同一根目录的子节点，合法；空分组也合法。
节点名称不能是空白、`.`、`..`，也不能包含路径分隔符或 NUL。
实例名称由 `Instance::name()` 提供：版本绑定实例使用版本目录名，独立实例使用自身 `instances/<名称>` 目录名。
切换托管依赖不改变独立实例身份及其 gameDir。

```cpp
auto result = minecraft.createInstanceFolder("收藏"); // 创建根集合，只修改内存
if (!result) { /* 处理 result.error() */ return; }
result = minecraft.createInstanceFolder("原版", "收藏");
if (!result) { /* 处理错误 */ return; }
minecraft.instanceNodes.append(InstanceNode{"原版", "1.21.1"});
result = minecraft.writeInstanceNodes(); // 校验后原子保存
if (!result) { /* 处理错误 */ return; }
auto roots = minecraft.instanceChildren();
auto children = minecraft.instanceChildren("原版");
```

`instanceChildren()` 返回按名称排序的直接子节点；关系非法时返回空列表，
可用 `validateInstanceNodes()` 获得错误原因。修改关系不会移动或创建实际实例文件夹。
移出集合时可删除该子节点的关系，或把 parent 改为空；不要为同一子节点再添加一条关系。

`AppContext::initializeInstances()` 在扫描真实实例后自动读取分组，
所以 `DotMinecraft::open()`、`create()` 和应用启动恢复都能加载它；空游戏目录也支持集合。
`AppContext::writeConfig()` 会保存各目录的分组；只保存分组时调用 `writeInstanceNodes()`，
无需触发全量账号配置写入。`saveGameDirectories()` 只保存目录列表和启动模式，不保存分组。

读取失败、JSON 元素或字段类型非法、或关系不能构成树时，清空内存中的分组关系，
所有真实实例重新属于根目录；不立即改写磁盘文件。初始化和手动读取使用相同规则。
写入前校验失败不覆盖配置；配置不存在时保留当前合法列表。
自动加载失败会记录日志，直接调用 `readInstanceNodes()` 可取得错误。
## 树组件

独立组件 `InstanceTreeWidget` 持有 `DotMinecraft &`；目录对象必须比组件存活更久。
首页右侧已接入该组件。双击实例或选中后按回车，首页启动目标和「启动设置」中的「当前实例」会同步更新。选择实例不会启动游戏。

```cpp
#include "Gui/InstanceTreeWidget.hpp"
auto *tree = new InstanceTreeWidget(minecraft, parentWidget);
layout->addWidget(tree);
QObject::connect(tree, &InstanceTreeWidget::treeChanged, owner, [] {
    // 分组已保存，可以更新其他展示。
});
QObject::connect(tree, &InstanceTreeWidget::operationFailed, owner, [](const QString &error) {
    // 组件自身也会显示纯文本错误提示。
});
```

未分组的实例和顶层分组直接显示在树的最外层。界面把上文的集合称为「分组」，用文件夹图标表示。右键菜单提供「新建分组…」「重命名分组…」「移至分组…」和「删除空分组」。
只有不含实例和子分组时才能删除分组。删除子分组后选中上一级，删除顶层分组后清除树行选择。两种操作都会保留当前启动实例和所有实例文件。

实例和分组都可以拖到目标分组下。拖到树的空白区域可以移回顶层。
只能在同一棵树内移动。不能拖到真实实例上，也不能将分组移入自身或后代。
悬停合法目标时会高亮并展开分组，非法目标显示禁止放置的光标。
拖放不直接修改 Qt 模型。完成数据校验和保存后才重建树，保存失败保留原关系。
右键选择「移至分组…」也能选择目标。选择框会显示完整层级，例如「所有实例 / 收藏 / 原版」。
右键实例时新建的是同级分组。右键空白区域可新建顶层分组。
重命名分组只更新分组关系中的父、子字段。[重命名或删除实例](next-wave/01-instance-operations.md)会更新实际目录及其关联记录。删除分组内最后一个实例后，空分组会保留。

也可以调用组件的 `createFolder(name, parent)`、`renameFolder(name, newName)`、
`moveNode(name, parent)`、`removeEmptyFolder(name)`；返回 bool 表示成功与否。每次操作先在候选副本上调用
`DotMinecraft` 的对应方法，再用 `setInstanceNodes()` 校验并原子保存；保存成功后才
提交原目录对象的内存关系、刷新界面并发送 `treeChanged`。失败只提示错误，数据和树保持不变。
禁止重名、目标不存在、实例作为父节点、移动到自身或后代，以及其他非树结构。
移走或删除集合的最后一个子节点后，原集合仍保留为空集合。

`DotMinecraft::renameInstanceFolder()`、`moveInstanceNode()`、`removeEmptyInstanceFolder()` 与 `createInstanceFolder()` 一样，
只校验并修改内存；调用方可以组合编辑后保存。`setInstanceNodes(candidate)` 则是保存后提交的接口。
`instanceFolderNames()` 返回排序后的集合名称。

外部扫描或修改 `minecraft` 后调用组件 `refresh()`；刷新会尽量保持展开状态和选择。
如果外部数据非法，刷新显示错误并禁用编辑，不能把非法关系显示为合法树。

## 筛选与排序

搜索框下方可按实例类型、原版或加载器、是否打开过筛选。列表也会列出当前目录实际使用的加载器。
搜索与筛选同时生效。搜索分组名可查看组内符合筛选条件的实例。

同级分组排在实例前。实例默认按最近打开时间倒序排列，未打开过的排在后面，时间相同时按名称排序。
也可按名称、Minecraft 版本、加载器或实例类型排序。排序只影响当前树的显示，不修改分组文件。
悬停在实例上可查看版本、加载器和最近打开时间。

游戏进程启动后，启动控制器记录 `Instance::lastOpenedMs`，在实例目录的 `zml/usage.json` 中以十进制字符串保存 Unix 毫秒时间。
缺少记录时默认为 0。选择实例、启动准备失败或在进程创建前取消都不计入打开记录。

## 双击选择实例

双击真实实例时，组件调用 `DotMinecraft::selectInstance(name)`，原子保存成功后才更新
`selectedInstance` 并发送 `instanceSelected(const QString &name)`；选中的实例名称加粗，
组件上方显示当前实例。单击只改变当前树行，双击分组只会展开或收起，不改变所选实例，
双击不会启动游戏。

选择以实例名称保存在 `<游戏根>/zml/instanceSelection.json` 的 `selectedInstance` 字段，
不保存可能失效的指针，也不触发账号配置读写。初始化扫描后通过 `readSelectedInstance()`
恢复；名称不存在、配置损坏或读取失败时清空选择。保存失败保留原选择并显示错误。
重新创建组件会定位已选实例。调整实例的分组或重命名其所属分组不会改变选择。
