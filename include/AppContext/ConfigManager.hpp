#pragma once

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QList>
#include <QSaveFile>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QUuid>
#include <qt6keychain/keychain.h>
#include <atomic>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

// 同一次设置操作的几个小型 JSON 文件。全部暂存后再逐个原子替换，
// 中途失败时尝试恢复已经提交的文件。不提供跨文件的断电原子性。
class ConfigWriteBatch {
  struct Entry {
    std::unique_ptr<QSaveFile> file;
    std::optional<QByteArray> previous;
    QByteArray replacement;
  };
  std::vector<Entry> files;

public:
  // 常规设置页据此提示回滚失败，避免在界面显示配置文件路径。
  static QString restoreFailurePrefix() {
    return QCoreApplication::translate("AppContext", "\n原配置未能恢复，请检查 ");
  }
  [[nodiscard]] std::expected<void, QString> stage(const QString &path, QByteArray json);
  [[nodiscard]] std::expected<void, QString> commit(const std::atomic_bool *cancelled = nullptr);
};

// 配置读写的共同接口；具体 JSON 结构由子类决定。
class ConfigManager {
public:
  virtual ~ConfigManager() = default;
  virtual void read() = 0;
  virtual void write() = 0;
};
// 将变量引用与 JSON 对象中的键绑定。调用者必须保证变量在管理器存活期间有效。
class KVConfigManager : public ConfigManager {
  std::map<QString, std::reference_wrapper<int>> intConfigs;
  std::map<QString, std::reference_wrapper<QString>> stringConfigs;
  std::map<QString, std::reference_wrapper<bool>> boolConfigs;
  std::map<QString, int> intDefaults;
  std::map<QString, QString> stringDefaults;
  std::map<QString, bool> boolDefaults;
  QString File;
  QByteArray makeJson() const;

public:
  KVConfigManager(QString configFilePath);
  // 未提供默认值时，以绑定时变量的值作为读取失败或缺失键的默认值。
  void bind(QString key, int &value);
  void bind(QString key, int &value, int defaultValue);
  void bind(QString key, QString &value);
  void bind(QString key, QString &value, QString defaultValue);
  void bind(QString key, bool &value);
  void bind(QString key, bool &value, bool defaultValue);
  // 读取配置；文件缺失时创建父目录，并将绑定的默认值写入新文件。
  void initialize();
  // 读取前先恢复默认值；文件缺失、无效或键缺失时保留默认值。
  void read() override final;
  // 将所有已绑定的值写成一个 JSON 对象。
  void write() override final;
  [[nodiscard]] std::expected<void, QString> save() const;
  [[nodiscard]] std::expected<void, QString> stage(ConfigWriteBatch &batch) const;
};
// 将 QList<T> 与 JSON 数组绑定。可选的敏感 QString 字段只写入系统 Keychain。
// T 需可默认构造和复制；被绑定的列表必须比管理器存活更久。
template <typename T> class ArrayConfigManager : public ConfigManager {
public:
  using Completion = std::function<void(bool, const QString &)>;

private:
  struct SecretBinding {
    QString field;
    QString T::*member;
    QString (*scope)(const T &);
  };
  struct SecretTask {
    int itemIndex;
    int bindingIndex;
    QString key;
  };
  struct WriteTask {
    QString key;
    QString value;
    bool removeOnFailure = false;
  };
  struct ReadState {
    QList<T> items;
    std::vector<SecretTask> tasks;
    Completion done;
  };
  struct WriteState {
    QByteArray json;
    std::vector<WriteTask> writes;
    std::vector<QString> deletions;
    QString failure;
    Completion done;
  };

  std::map<QString, int T::*> intConfigs;
  std::map<QString, QString T::*> stringConfigs;
  QSet<QString> omitEmptyStrings;
  std::map<QString, bool T::*> boolConfigs;
  std::map<QString, QUuid T::*> uuidConfigs;
  std::map<QString, QDir T::*> dirConfigs;
  std::map<QString, QStringList T::*> stringListConfigs;
  std::vector<SecretBinding> secretConfigs;
  bool rejectNonObjects = false;
  QList<T> &bindedList;
  QString File;
  std::function<T()> itemFactory;
  QString keychainService;
  QString keychainPrefix;
  QString identityKey;
  std::function<QString(const T &)> identityValue;
  bool operationPending = false;
  bool rollbackNewSecrets = false;
  bool committed = false;
  std::shared_ptr<bool> alive = std::make_shared<bool>(true);

  QString secretKey(const T &item, const SecretBinding &binding) const {
    QString field = binding.field;
    if (binding.scope) {
      const auto scope = binding.scope(item);
      if (scope.isEmpty())
        return {};
      field = QString::number(scope.size()) + ":" + scope + ":" + field;
    }
    const QString id = identityValue(item);
    // 长度前缀保证不同的 ID/字段组合不会拼成同一个 Keychain 键。
    return keychainPrefix + QStringLiteral(":") +
           QString::number(id.size()) + QStringLiteral(":") + id +
           QStringLiteral(":") + field;
  }

  bool validateSecrets(QString &error) const {
    if (secretConfigs.empty())
      return true;
    if (keychainService.isEmpty() || keychainPrefix.isEmpty() ||
        identityKey.isEmpty() || !identityValue) {
      error = QCoreApplication::translate("AppContext", "系统钥匙串配置不完整，无法读写登录凭据。");
      return false;
    }
    if (!stringConfigs.contains(identityKey) &&
        !uuidConfigs.contains(identityKey)) {
      error = QCoreApplication::translate("AppContext", "配置文件缺少与钥匙串匹配的记录编号。");
      return false;
    }
    QSet<QString> fields;
    for (const SecretBinding &secret : secretConfigs) {
      if (secret.field.isEmpty() || secret.member == nullptr ||
          fields.contains(secret.field) || intConfigs.contains(secret.field) ||
          boolConfigs.contains(secret.field) ||
          stringConfigs.contains(secret.field) ||
          uuidConfigs.contains(secret.field) || dirConfigs.contains(secret.field) ||
          stringListConfigs.contains(secret.field)) {
        error = QCoreApplication::translate("AppContext", "钥匙串配置中有重复或无效的字段。");
        return false;
      }
      fields.insert(secret.field);
      for (const auto &[key, member] : stringConfigs) {
        if (member == secret.member) {
          error = QCoreApplication::translate("AppContext", "为避免明文保存，已阻止将敏感字段写入配置文件：%1").arg(key);
          return false;
        }
      }
    }
    return true;
  }

  bool validateIds(const QList<T> &items, QString &error) const {
    QSet<QString> ids;
    for (const T &item : items) {
      const QString id = identityValue(item);
      if (id.isEmpty() || ids.contains(id)) {
        error = QCoreApplication::translate("AppContext", "记录编号缺失或重复，无法匹配钥匙串中的凭据。");
        return false;
      }
      ids.insert(id);
    }
    return true;
  }

  bool loadJson(QList<T> &items, QString &error) const {
    QFile file(File);
    if (!file.open(QIODevice::ReadOnly)) {
      error = file.errorString();
      return false;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isArray()) {
      error = parseError.error != QJsonParseError::NoError
                  ? parseError.errorString()
                  : QCoreApplication::translate("AppContext", "配置文件格式无效，应为 JSON 数组。");
      return false;
    }
    for (const QJsonValue &value : doc.array()) {
      if (!value.isObject()) {
        if (rejectNonObjects || !secretConfigs.empty()) {
          error = QCoreApplication::translate("AppContext", "配置列表中的每一项都应为 JSON 对象。");
          return false;
        }
        qWarning() << "Skipping non-object entry in config file" << File;
        continue;
      }
      const QJsonObject object = value.toObject();
      T item = itemFactory();
      for (auto field = object.constBegin(); field != object.constEnd(); ++field) {
        const auto &key = field.key();
        const QJsonValue &jsonValue = field.value();
        if (const auto binding = intConfigs.find(key);
            binding != intConfigs.end()) {
          item.*binding->second = jsonValue.toInt();
        } else if (const auto binding = stringConfigs.find(key);
                   binding != stringConfigs.end()) {
          item.*binding->second = jsonValue.toString();
        } else if (const auto binding = boolConfigs.find(key);
                   binding != boolConfigs.end()) {
          item.*binding->second = jsonValue.toBool();
        } else if (const auto binding = dirConfigs.find(key);
                   binding != dirConfigs.end()) {
          item.*binding->second = QDir(jsonValue.toString());
        } else if (const auto binding = uuidConfigs.find(key);
                   binding != uuidConfigs.end()) {
          item.*binding->second = QUuid(jsonValue.toString());
        } else if (const auto binding = stringListConfigs.find(key);
                   binding != stringListConfigs.end()) {
          if (!jsonValue.isArray()) {
            error = QCoreApplication::translate("AppContext", "此配置项应为文本列表：%1").arg(key);
            return false;
          }
          QStringList strings;
          for (const auto &entry : jsonValue.toArray()) {
            if (!entry.isString()) {
              error = QCoreApplication::translate("AppContext", "此配置项应为文本列表：%1").arg(key);
              return false;
            }
            strings.append(entry.toString());
          }
          item.*binding->second = std::move(strings);
        }
      }
      items.append(std::move(item));
    }
    return true;
  }

  QByteArray makeJson() const {
    QJsonArray array;
    for (const T &item : bindedList) {
      QJsonObject object;
      for (const auto &[key, member] : intConfigs)
        object.insert(key, item.*member);
      for (const auto &[key, member] : stringConfigs)
        if (!(item.*member).isEmpty() || !omitEmptyStrings.contains(key))
          object.insert(key, item.*member);
      for (const auto &[key, member] : boolConfigs)
        object.insert(key, item.*member);
      for (const auto &[key, member] : dirConfigs)
        object.insert(key, (item.*member).absolutePath());
      for (const auto &[key, member] : uuidConfigs)
        object.insert(key, (item.*member).toString(QUuid::WithoutBraces));
      for (const auto &[key, member] : stringListConfigs)
        object.insert(key, QJsonArray::fromStringList(item.*member));
      array.append(object);
    }
    return QJsonDocument(array).toJson();
  }

  bool saveJson(const QByteArray &json, QString &error) const {
    QSaveFile file(File);
    if (!file.open(QIODevice::WriteOnly)) {
      error = file.errorString();
      return false;
    }
    if (file.write(json) != json.size() || !file.commit()) {
      error = file.errorString();
      return false;
    }
    return true;
  }

  bool previousKeys(QSet<QString> &keys, QString &error) const {
    if (!QFile::exists(File))
      return true;
    QList<T> previous;
    if (!loadJson(previous, error) || !validateIds(previous, error))
      return false;
    for (const T &item : std::as_const(previous)) {
      for (const auto &binding : secretConfigs) {
        const auto key = secretKey(item, binding);
        if (!key.isEmpty())
          keys.insert(key);
      }
    }
    return true;
  }

  void finishRead(const std::shared_ptr<ReadState> &state, bool success,
                  const QString &error = {}) {
    if (success)
      bindedList = std::move(state->items);
    operationPending = false;
    if (state->done)
      state->done(success, error);
  }

  void startRead(const std::shared_ptr<ReadState> &state, size_t index) {
    if (index == state->tasks.size()) {
      finishRead(state, true);
      return;
    }
    const SecretTask task = state->tasks[index];
    auto *job = new QKeychain::ReadPasswordJob(keychainService);
    job->setKey(task.key);
    job->setInsecureFallback(false);
    const std::weak_ptr<bool> guard = alive;
    QObject::connect(job, &QKeychain::Job::finished, job,
                     [this, guard, state, index, task](QKeychain::Job *finished) {
      if (guard.expired())
        return;
      if (finished->error() != QKeychain::NoError &&
          finished->error() != QKeychain::EntryNotFound) {
        finishRead(state, false, finished->errorString());
        return;
      }
      auto *readJob = static_cast<QKeychain::ReadPasswordJob *>(finished);
      state->items[task.itemIndex].*(secretConfigs[task.bindingIndex].member) =
          finished->error() == QKeychain::EntryNotFound ? QString{} : readJob->textData();
      startRead(state, index + 1);
    });
    job->start();
  }

  void finishWrite(const std::shared_ptr<WriteState> &state, bool success,
                   const QString &error = {}) {
    operationPending = false;
    if (state->done)
      state->done(success, error);
  }

  void startDelete(const std::shared_ptr<WriteState> &state, size_t index) {
    if (index == state->deletions.size()) {
      finishWrite(state, state->failure.isEmpty(), state->failure);
      return;
    }
    auto *job = new QKeychain::DeletePasswordJob(keychainService);
    job->setKey(state->deletions[index]);
    job->setInsecureFallback(false);
    const std::weak_ptr<bool> guard = alive;
    QObject::connect(job, &QKeychain::Job::finished, job,
                     [this, guard, state, index](QKeychain::Job *finished) {
      if (guard.expired())
        return;
      if (finished->error() != QKeychain::NoError &&
          finished->error() != QKeychain::EntryNotFound) {
        finishWrite(state, false, finished->errorString());
        return;
      }
      startDelete(state, index + 1);
    });
    job->start();
  }

  void abortWrite(const std::shared_ptr<WriteState> &state, size_t written,
                  const QString &error) {
    if (!rollbackNewSecrets)
      return finishWrite(state, false, error);
    // 未发布 JSON 时保留旧凭据，只清理本次已经成功写入的新条目。
    state->failure = error.isEmpty() ? QCoreApplication::translate("AppContext", "无法保存配置，请检查目录写入权限和可用空间。") : error;
    state->deletions.clear();
    for (size_t i = 0; i < written; ++i)
      if (state->writes[i].removeOnFailure)
        state->deletions.push_back(state->writes[i].key);
    startDelete(state, 0);
  }

  void startWrite(const std::shared_ptr<WriteState> &state, size_t index) {
    if (index == state->writes.size()) {
      QString error;
      if (!saveJson(state->json, error)) {
        abortWrite(state, index, error);
        return;
      }
      committed = true;
      // JSON 提交后再删旧密钥，避免写入失败时丢失旧账号的敏感值。
      startDelete(state, 0);
      return;
    }
    auto *job = new QKeychain::WritePasswordJob(keychainService);
    job->setKey(state->writes[index].key);
    job->setTextData(state->writes[index].value);
    job->setInsecureFallback(false);
    const std::weak_ptr<bool> guard = alive;
    QObject::connect(job, &QKeychain::Job::finished, job,
                     [this, guard, state, index](QKeychain::Job *finished) {
      if (guard.expired())
        return;
      if (finished->error() != QKeychain::NoError) {
        abortWrite(state, index, finished->errorString());
        return;
      }
      startWrite(state, index + 1);
    });
    job->start();
  }

public:
  // T::configureConfig() 注册字段；List 必须比管理器存活更久。
  ArrayConfigManager(QString configFilePath, QList<T> &List,
                     std::function<T()> factory = [] { return T{}; })
      : bindedList{List}, File{std::move(configFilePath)}, itemFactory{std::move(factory)} {
    T::configureConfig(*this);
  }
  ~ArrayConfigManager() { *alive = false; }
  ArrayConfigManager(const ArrayConfigManager &) = delete;
  ArrayConfigManager &operator=(const ArrayConfigManager &) = delete;

  // 保存会重建整个数组，需要保留损坏条目的页面可选择拒绝读取。
  void requireObjectEntries() { rejectNonObjects = true; }

  // 仅限每次更换凭据时都分配全新、独占的 Keychain 键的配置。
  void rollbackNewSecretsOnFailure() { rollbackNewSecrets = true; }
  // 在 writeAsync 完成回调中区分提交失败与提交后清理旧凭据失败。
  [[nodiscard]] bool lastWriteCommitted() const { return committed; }

  [[nodiscard]] std::expected<void, QString> stage(ConfigWriteBatch &batch) const {
    if (!secretConfigs.empty())
      return std::unexpected(QCoreApplication::translate("AppContext", "请通过钥匙串异步保存含凭据的配置。"));
    return batch.stage(File, makeJson());
  }

  void bind(QString key, int T::*pointer) { intConfigs.emplace(key, pointer); }
  void bind(QString key, QString T::*pointer) {
    stringConfigs.emplace(key, pointer);
  }
  void bindOptionalString(QString key, QString T::*pointer) {
    bind(key, pointer);
    omitEmptyStrings.insert(key);
  }
  void bind(QString key, bool T::*pointer) {
    boolConfigs.emplace(key, pointer);
  }

  void bind(QString key, QDir T::*member) {
    dirConfigs.emplace(std::move(key), member);
  }
  void bind(QString key, QStringList T::*member) {
    stringListConfigs.emplace(std::move(key), member);
  }

  // ID 是普通 JSON 字段，必须对每个元素唯一且在账号存活期间不变。
  void bindKeychainIdentity(QString jsonKey, QString T::*member) {
    identityKey = std::move(jsonKey);
    identityValue = [member](const T &item) { return item.*member; };
    stringConfigs.insert_or_assign(identityKey, member);
  }
  // QUuid 在 JSON 中保存为不带大括号的字符串，并作为稳定的 Keychain ID。
  void bindKeychainIdentity(QString jsonKey, QUuid T::*member) {
    identityKey = std::move(jsonKey);
    identityValue = [member](const T &item) {
      const QUuid &uuid = item.*member;
      return uuid.isNull() ? QString{} : uuid.toString(QUuid::WithoutBraces);
    };
    uuidConfigs.insert_or_assign(identityKey, member);
  }
  void bind(QString key, QUuid T::*member) {
    uuidConfigs.emplace(std::move(key), member);
  }
  // service 和 prefix 共同限定密钥命名空间；同一配置文件应一直使用相同值。
  void setKeychainNamespace(QString service, QString prefix) {
    keychainService = std::move(service);
    keychainPrefix = std::move(prefix);
  }
  // 敏感字段只进入 Keychain，不会加入 JSON 字段映射。
  // 可选 scope 只能依赖持久化的非敏感字段。返回空串表示该元素不使用此密钥。
  void bindKeychain(QString field, QString T::*member,
                    QString (*scope)(const T &) = nullptr) {
    secretConfigs.push_back({std::move(field), member, scope});
  }

  // 有 Keychain 字段时操作异步完成；无 Keychain 字段时回调会立即执行。
  // 文件不存在时保留列表原有的默认值；其他读取失败也不替换当前列表。
  // 操作进行期间管理器和列表需保持有效。
  void readAsync(Completion done) {
    if (operationPending) {
      if (done) done(false, QCoreApplication::translate("AppContext", "正在读写配置，请稍后重试。"));
      return;
    }
    QString error;
    if (!validateSecrets(error)) {
      if (done) done(false, error);
      return;
    }
    if (!QFile::exists(File)) {
      if (done) done(true, {});
      return;
    }
    auto state = std::make_shared<ReadState>();
    state->done = std::move(done);
    if (!loadJson(state->items, error) ||
        (!secretConfigs.empty() && !validateIds(state->items, error))) {
      if (state->done) state->done(false, error);
      return;
    }
    if (secretConfigs.empty()) {
      bindedList = std::move(state->items);
      if (state->done) state->done(true, {});
      return;
    }
    for (int i = 0; i < state->items.size(); ++i) {
      for (int j = 0; j < static_cast<int>(secretConfigs.size()); ++j) {
        const auto key = secretKey(state->items[i], secretConfigs[j]);
        if (!key.isEmpty())
          state->tasks.push_back({i, j, key});
      }
    }
    operationPending = true;
    startRead(state, 0);
  }

  // 先写 Keychain，再原子写 JSON，最后尝试清理已删除元素的密钥。
  // Keychain 与文件无法共同事务化；若中途失败，回调报告错误。
  // 清理失败时 JSON 已提交，残留密钥需由调用者另行处理。
  // 可选参数为上次成功读写的快照，避免编辑一个账号时重写其他账号的凭据。
  void writeAsync(Completion done, const QList<T> &persisted = {}) {
    if (operationPending) {
      if (done) done(false, QCoreApplication::translate("AppContext", "正在读写配置，请稍后重试。"));
      return;
    }
    committed = false;
    QString error;
    if (!validateSecrets(error) ||
        (!secretConfigs.empty() && !validateIds(bindedList, error))) {
      if (done) done(false, error);
      return;
    }
    auto state = std::make_shared<WriteState>();
    state->done = std::move(done);
    state->json = makeJson();
    if (secretConfigs.empty()) {
      const bool ok = saveJson(state->json, error);
      committed = ok;
      if (state->done) state->done(ok, error);
      return;
    }
    QSet<QString> obsolete;
    if (!previousKeys(obsolete, error)) {
      if (state->done) state->done(false, error);
      return;
    }
    std::map<QString, QString> known;
    for (const T &item : persisted) {
      for (const auto &binding : secretConfigs) {
        const auto key = secretKey(item, binding);
        if (!key.isEmpty())
          known.emplace(key, item.*binding.member);
      }
    }
    for (const T &item : std::as_const(bindedList)) {
      for (const SecretBinding &binding : secretConfigs) {
        const auto key = secretKey(item, binding);
        if (key.isEmpty())
          continue;
        const auto previous = known.find(key);
        const bool existing = obsolete.remove(key);
        if (existing && previous != known.end() &&
            previous->second == item.*binding.member)
          continue;
        state->writes.push_back({key, item.*binding.member, !existing && previous == known.end()});
      }
    }
    state->deletions.assign(obsolete.cbegin(), obsolete.cend());
    operationPending = true;
    startWrite(state, 0);
  }

  // 兼容 ConfigManager 接口；调用者若需要结果，应使用带回调的异步版本。
  void read() override final {
    readAsync([](bool ok, const QString &error) {
      if (!ok) qWarning() << "Failed to read array config:" << error;
    });
  }
  void write() override final {
    writeAsync([](bool ok, const QString &error) {
      if (!ok) qWarning() << "Failed to write array config:" << error;
    });
  }
};
