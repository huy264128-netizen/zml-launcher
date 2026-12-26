#include "NativeImagePlan_p.hpp"
#include "AppContext/JvmScanner.hpp"
#include "JvmArgManager/JvmArgParser.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <algorithm>
#include <stdexcept>

namespace {
QString imageName(bool embedded) {
#ifdef Q_OS_WIN
    return embedded ? "game.dll" : "game.exe";
#else
    return embedded ? "game.so" : "game";
#endif
}

QByteArray digest(const QString &path) {
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file) || file.error() != QFile::NoError)
        return {};
    return hash.result().toHex();
}

QByteArray inputs(const NativeImagePlan &image) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const auto add = [&](const QString &text) {
        hash.addData(text.toUtf8());
        hash.addData(QByteArrayView("\0", 1));
    };
    add(QStringLiteral("zml-native-1"));
    add(QSysInfo::kernelType());
    add(QSysInfo::currentCpuArchitecture());
    add(image.embedded ? "shared" : "executable");
    add(image.version);
    add(image.mainClass);
    const auto addFile = [&](const QString &path) {
        const auto bytes = digest(path);
        if (bytes.isEmpty()) return false;
        add(path);
        hash.addData(bytes);
        return true;
    };
    for (const auto &path : image.classPath)
        if (!addFile(path)) return {};
    add(QStringLiteral("mods"));
    // 重新枚举磁盘，不能依赖上次扫描的模组索引。
    const QDir mods(image.mods.absolutePath());
    if (mods.exists() && !mods.isReadable()) return {};
    for (const auto &file : mods.entryInfoList({"*.jar"}, QDir::Files | QDir::Hidden, QDir::Name))
        if (!addFile(file.absoluteFilePath())) return {};
    return hash.result().toHex();
}

QJsonObject readCurrent(const QDir &cache) {
    QFile manifest(cache.filePath("current.json"));
    if (!manifest.open(QIODevice::ReadOnly) || manifest.size() > 4096) return {};
    const auto object = QJsonDocument::fromJson(manifest.readAll()).object();
    static const QRegularExpression generation(QStringLiteral(R"(\Aimage-[A-Za-z0-9]{6}\z)"));
    const auto name = object["directory"].toString();
    if (!generation.match(name).hasMatch()) return {};
    const QFileInfo directory(cache.filePath(name));
    if (!directory.isDir() || directory.isSymLink() || directory.isJunction()) return {};
    return object;
}

bool validProgram(const NativeImagePlan &image) {
    const QFileInfo info(image.program);
    return info.isFile() && !info.isSymLink() && info.size() > 0 && (image.embedded || info.isExecutable());
}

std::unexpected<VersionError> error(const QString &message, const QString &path = {}) {
    return std::unexpected(VersionError{VersionErrorCode::InvalidContext, path, message});
}
}

std::expected<std::shared_ptr<NativeImagePlan>, VersionError>
NativeImagePlan::prepare(LaunchPlan &launch, LaunchModes::Backend mode, const QDir &profile,
                         const Version &version, const GraalVMSearch &search) {
    auto image = std::make_shared<NativeImagePlan>();
    image->embedded = mode == LaunchModes::Backend::Jni;
    image->version = version.id();
    image->mainClass = QString(launch.mainClass).replace('/', '.');
    static const QRegularExpression mainName(QStringLiteral(R"(\A[\p{L}_$][\p{L}\p{N}_$]*(?:\.[\p{L}_$][\p{L}\p{N}_$]*)*\z)"));
    if (!mainName.match(image->mainClass).hasMatch())
        return error(QCoreApplication::translate("GameRunner", "Native Image 需要有效的 Java 主类名。"));
    QStringList runtimeOptions;
    try {
        for (const auto &arg : parseJvmArgList(launch.jvmArguments)) {
            const auto &token = arg.argContent.first();
            if (arg.identity == "--class-path") {
                const auto value = arg.argContent.size() == 2 ? arg.argContent.last() : token.section('=', 1);
                for (const auto &part : value.split(QDir::listSeparator())) {
                    const QFileInfo file(launch.workingDirectory, part);
                    if (part.isEmpty() || !file.isFile() || part.contains(QChar::Null) ||
                        part.contains('\n') || part.contains('\r'))
                        return error(QCoreApplication::translate("GameRunner", "Native Image 的 classpath 仅支持明确的 JAR 文件。"));
                    image->classPath.append(file.absoluteFilePath());
                }
            } else if (token.startsWith("-agentlib:native-image-agent") ||
                       (token.startsWith("-agentpath:") && token.contains("native-image-agent"))) {
                return error(QCoreApplication::translate("GameRunner", "ZML 会自动添加采集 Agent，请移除重复的 native-image-agent 参数。"));
            } else if (token.startsWith("-D") || token.startsWith("-Xmx") ||
                       token.startsWith("-Xms") || token.startsWith("-Xss")) {
                runtimeOptions.append(token);
            }
        }
    } catch (const std::invalid_argument &) {
        return error(QCoreApplication::translate("GameRunner", "Native Image 的 JVM 参数缺少参数值。"));
    }
    if (image->classPath.isEmpty()) return error(QCoreApplication::translate("GameRunner", "Native Image 缺少 classpath。"));

    // 原生程序与导入的游戏文件分开存放，按真实实例路径和宿主类型隔离。
    const auto instance = launch.workingDirectory.canonicalPath();
    if (instance.isEmpty()) return error(QCoreApplication::translate("GameRunner", "实例目录不存在。"));
    const auto key = QCryptographicHash::hash(instance.toUtf8(), QCryptographicHash::Sha256).toHex();
    image->cache = QDir(profile.absoluteFilePath("native-images/" + QString::fromLatin1(key)
                                              + (image->embedded ? "/shared" : "/process")));
    const auto &cache = image->cache;
    if (!cache.mkpath(".")) return error(QCoreApplication::translate("GameRunner", "无法创建 Native Image 目录。"), cache.path());
    image->lock = std::make_unique<QLockFile>(cache.filePath("image.lock"));
    image->lock->setStaleLockTime(0);
    if (!image->lock->tryLock())
        return error(QCoreApplication::translate("GameRunner", "无法锁定原生镜像目录，请检查权限或等待其他启动结束。"), cache.path());
    image->mods = QDir(launch.workingDirectory.filePath("mods"));
    image->fingerprint = inputs(*image);
    if (image->fingerprint.isEmpty()) return error(QCoreApplication::translate("GameRunner", "无法校验游戏依赖或模组。"));
    const auto current = readCurrent(cache);
    if (current.isEmpty()) {
        image->buildReason = QCoreApplication::translate("GameRunner", "当前实例和运行方式还没有可用的原生镜像。");
    } else if (current["inputs"].toString() != QString::fromLatin1(image->fingerprint)) {
        image->buildReason = QCoreApplication::translate("GameRunner", "版本、依赖或模组已变化。");
    } else {
        image->program = cache.filePath(current["directory"].toString() + '/' + imageName(image->embedded));
        const auto hash = current["sha256"].toString();
        if (hash.size() == 64 && validProgram(*image) && QString::fromLatin1(digest(image->program)) == hash) {
            image->mode = Mode::RunImage;
            launch.jvmArguments = std::move(runtimeOptions);
            return image;
        }
        image->buildReason = QCoreApplication::translate("GameRunner", "原生镜像缺失或校验失败。");
    }

    const int required = std::max(8, version.requiredJavaMajorVersion());
    const auto runtime = search.find(required);
    if (!runtime)
        return error(image->buildReason + QCoreApplication::translate("GameRunner", "构建需要包含 native-image 和采集 Agent 的 GraalVM（Java %1+）。请在“设置 → Java 运行时”中添加，或关闭 GraalVM 启动。").arg(required));
    launch.javaHome = runtime->path.absolutePath();
    image->compiler = JvmScanner::nativeImageBuilder(runtime->path);
    if (image->compiler.isEmpty()) return error(QCoreApplication::translate("GameRunner", "GraalVM 编译工具不可用。"), launch.javaHome);
    image->staging = std::make_unique<QTemporaryDir>(cache.filePath("image-XXXXXX"));
    if (!image->staging->isValid()) return error(QCoreApplication::translate("GameRunner", "无法创建构建临时目录。"), cache.path());
    const auto metadata = image->staging->filePath("metadata");
    if (metadata.contains(',') || metadata.contains("{pid}") || metadata.contains("{datetime}"))
        return error(QCoreApplication::translate("GameRunner", "采集目录含有 Native Image Agent 的保留字符。"), metadata);
    image->program = image->staging->filePath(imageName(image->embedded));
    launch.jvmArguments.prepend("-agentlib:native-image-agent=config-output-dir=" + metadata);
    return image;
}

std::expected<QStringList, QString> NativeImagePlan::compilerArguments() const {
    const QDir metadata(staging->filePath("metadata"));
    if (metadata.entryList({"reachability-metadata.json", "*-config.json"}, QDir::Files | QDir::NoSymLinks).isEmpty())
        return std::unexpected(QCoreApplication::translate("GameRunner", "没有采集到 Native Image 元数据，已取消构建。"));
    // Minecraft 的 classpath 可能超过系统命令行长度限制。参数文件只写入编译所需的路径。
    auto paths = classPath.join(QDir::listSeparator());
    paths.replace("\\", "\\\\").replace("\"", "\\\"");
    const auto bytes = ("-cp\n\"" + paths + "\"\n").toUtf8();
    QSaveFile file(staging->filePath("classpath.args"));
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return std::unexpected(QCoreApplication::translate("GameRunner", "无法写入 Native Image 的 classpath 参数文件。"));
    QStringList args{"--no-fallback", "-H:ConfigurationFileDirectories=metadata", "@classpath.args", "-o", "game"};
    if (embedded) args.append("--shared");
    args.append(mainClass);
    return args;
}

std::expected<QByteArray, QString> NativeImagePlan::verifyBuild() const {
    if (!validProgram(*this)) return std::unexpected(QCoreApplication::translate("GameRunner", "编译器没有生成预期的原生镜像。"));
    if (embedded) {
        // 在发布前核对生成的 C 接口，避免在启动器进程内加载待验证的共享库。
        QFile header(staging->filePath("game.h"));
        if (!header.open(QIODevice::ReadOnly) || !header.read(1024 * 1024).contains("run_main("))
            return std::unexpected(QCoreApplication::translate("GameRunner", "原生库未声明 run_main 入口，请检查 GraalVM 版本或使用外部进程。"));
    }
    if (inputs(*this) != fingerprint)
        return std::unexpected(QCoreApplication::translate("GameRunner", "采集或构建期间依赖发生变化，请重新构建。"));
    const auto hash = digest(program);
    if (hash.isEmpty()) return std::unexpected(QCoreApplication::translate("GameRunner", "无法读取生成的原生镜像。"));
    return hash;
}

bool NativeImagePlan::publish(const QByteArray &hash) {
    const auto previous = readCurrent(cache)["directory"].toString();
    const auto name = QDir(staging->path()).dirName();
    const QJsonObject manifest{{"directory", name}, {"inputs", QString::fromLatin1(fingerprint)},
                               {"sha256", QString::fromLatin1(hash)}};
    const auto bytes = QJsonDocument(manifest).toJson();
    QSaveFile file(cache.filePath("current.json"));
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) return false;
    staging->setAutoRemove(false);
    if (!previous.isEmpty() && previous != name) QDir(cache.filePath(previous)).removeRecursively();
    return true;
}
