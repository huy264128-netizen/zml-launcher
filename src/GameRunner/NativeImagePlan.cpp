#include "NativeImagePlan_p.hpp"
#include "AppContext/JvmScanner.hpp"
#include "File/ResourceZip.hpp"
#include "JvmArgManager/JvmArgParser.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QMap>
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

bool usesNeoForge13(const NativeImagePlan &image) {
    static const QRegularExpression loader(R"(.*/loader-13\.[^/]+\.jar)");
    return image.mainClass == "net.neoforged.fml.startup.Client" && image.classPath.indexOf(loader) >= 0;
}

QByteArray inputs(const NativeImagePlan &image) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const auto add = [&](const QString &text) {
        hash.addData(text.toUtf8());
        hash.addData(QByteArrayView("\0", 1));
    };
    add(QStringLiteral("zml-native-1"));
    if (usesNeoForge13(image)) {
        add(QStringLiteral("neoforge-client-1"));
        for (const auto &option : image.moduleOptions) add(option);
    }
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

// 不得已的临时兼容措施：HotSpot 按 class 46 的规则拒绝 JOML 1.10.9 的 package-info 类名。
// 已核对原版这三个包描述均无字段和方法，仅修改编译副本的版本号，禁止推广到普通类。
// 受影响的游戏版本能直接用原 JAR 构建后，移除此处理。详见 docs/NativeImage.md。
std::expected<bool, VersionError> prepareJoml(const QString &jar, const QDir &overlay) {
    QMap<QString, QByteArray> entries{{"org/joml/package-info.class", {}},
                                      {"org/joml/experimental/package-info.class", {}},
                                      {"org/joml/sampling/package-info.class", {}}};
    const auto result = ResourceZip::visit(QFileInfo(jar).canonicalFilePath(), [&](const QString &name) {
        auto it = entries.find(name);
        if (it == entries.end()) return ResourceZip::Output{};
        return ResourceZip::Output{.bytes = &it.value(), .byteLimit = 4096};
    });
    if (!result) return error(result.error(), jar);

    bool copied = false;
    for (auto [name, bytes] : entries.asKeyValueRange()) {
        if (!bytes.startsWith(QByteArray::fromHex("cafebabe0000002e"))) continue;
        bytes[7] = 49;
        QSaveFile file(overlay.filePath(name));
        if (!overlay.mkpath(QFileInfo(name).path()) || !file.open(QIODevice::WriteOnly) ||
            file.write(bytes) != bytes.size() || !file.commit())
            return error(QCoreApplication::translate("GameRunner", "无法为 Native Image 准备 JOML 包信息。"), file.fileName());
        copied = true;
    }
    return copied;
}

// LWJGL 3.4.3 的多版本 JAR 在 JDK 25 上通过 FFM 动态定义绑定类。
// 仅在编译时优先读取同一 JAR 自带的传统 JNI 实现，不修改采集或运行时的依赖。
std::expected<void, VersionError> prepareLwjgl(const QString &jar, const QDir &overlay) {
    QMap<QString, QByteArray> classes{{"org/lwjgl/system/JNI.class", {}},
                                      {"org/lwjgl/system/Upcalls.class", {}}};
    const auto result = ResourceZip::visit(QFileInfo(jar).canonicalFilePath(), [&](const QString &name) {
        auto it = classes.find(name);
        if (it == classes.end()) return ResourceZip::Output{};
        return ResourceZip::Output{.bytes = &it.value(), .byteLimit = 512 * 1024};
    });
    if (!result) return error(result.error(), jar);
    for (const auto &[name, bytes] : classes.asKeyValueRange()) {
        QSaveFile file(overlay.filePath(name));
        if (!bytes.startsWith(QByteArray::fromHex("cafebabe")) ||
            !overlay.mkpath(QFileInfo(name).path()) || !file.open(QIODevice::WriteOnly) ||
            file.write(bytes) != bytes.size() || !file.commit())
            return error(QCoreApplication::translate("GameRunner", "无法准备 LWJGL 的 JNI 绑定。"), jar);
    }
    return {};
}

std::expected<void, VersionError> prepareCompilerInputs(NativeImagePlan &image) {
    // 在准备线程处理依赖。采集、输入指纹和发布前校验始终使用原始 classpath。
    auto paths = image.classPath;
    if (usesNeoForge13(image)) {
        const auto lwjgl = paths.indexOf(QRegularExpression(R"(.*/lwjgl-3\.4\.3-mojang\.jar)"));
        if (lwjgl >= 0) {
            const auto result = prepareLwjgl(paths[lwjgl], QDir(image.staging->filePath("lwjgl-jni")));
            if (!result) return std::unexpected(result.error());
            paths.insert(lwjgl, "lwjgl-jni");
        }
        // FML 的 GameLocator 用这四个标记判断开发环境。镜像内的 resource:
        // URL 无法像原版 JAR 一样被认领，保留它们会阻止查找磁盘上的补丁 JAR。
        image.compilerOptions << "-Ob" << "-H:+UnlockExperimentalVMOptions"
                              << R"(-H:ExcludeResources=^(net/minecraft/(DetectedVersion|client/Minecraft)\.class|(assets|data)/\.mcassetsroot)$)"
                              // 成功采集通常不会覆盖命令行解析失败时的提示资源。
                              << "-H:IncludeResourceBundles=joptsimple.ExceptionMessages,joptsimple.HelpFormatterMessages"
                              << "-H:+RuntimeClassLoading" << "-H:+JNIRegistrationFallback";
        // CoreMod、Mixin 和变换后的客户端在运行时才加载，静态分析看不到它们
        // 调用的重载和读取的字段（如 Map.of、StandardCharsets.UTF_8、Netty Level）。
        const QStringList packages{
            "java.util", "java.util.concurrent", "java.util.concurrent.atomic", "java.util.function",
            "java.util.regex", "java.util.stream", "java.lang", "java.lang.annotation", "java.lang.invoke",
            "java.lang.reflect", "java.lang.runtime", "java.io", "java.math", "java.net", "java.nio",
            "java.nio.charset", "java.nio.file", "java.nio.file.spi", "java.security", "java.text",
            "java.time", "java.time.format", "java.time.temporal",
            "net.neoforged.*", "org.objectweb.asm.*", "org.spongepowered.asm.*", "joptsimple.*",
            "com.google.common.base", "com.google.common.collect", "com.google.common.escape",
            "com.google.common.io", "com.google.common.util.concurrent", "com.google.gson.*",
            "com.mojang.authlib.*", "com.mojang.brigadier.*", "com.mojang.datafixers.*",
            "com.mojang.jtracy", "com.mojang.logging", "com.mojang.serialization.*",
            "io.netty.buffer", "io.netty.util", "org.apache.commons.io", "org.apache.commons.lang3",
            "org.apache.commons.lang3.math", "org.apache.logging.log4j", "org.slf4j.*",
            "org.joml", "org.lwjgl.openal", "org.lwjgl.sdl", "org.lwjgl.stb", "org.lwjgl.system"
        };
        image.compilerOptions << "-H:Preserve=package=" + packages.join(",package=")
                              << image.moduleOptions
                              << "-H:-UnlockExperimentalVMOptions";
    }
    const auto joml = paths.indexOf(QRegularExpression(R"(.*/joml-1\.10\.9\.jar)"));
    if (joml >= 0) {
        const auto overlay = prepareJoml(paths[joml], QDir(image.staging->filePath("joml-packages")));
        if (!overlay) return std::unexpected(overlay.error());
        if (*overlay) paths.insert(joml, "joml-packages");
    }
    // 这些 netty-codec-http 版本要求整个 io.netty 在构建期初始化，会把运行期
    // Log4jLogger 放进镜像堆。仅排除该属性文件，其余模块和反射配置照常参与构建。
    const QString netty = QStringLiteral(R"(netty-codec-http-4\.(1\.118|2\.(7|15|16|19))\.Final\.jar)");
    if (paths.indexOf(QRegularExpression(".*/" + netty)) >= 0 &&
        paths.indexOf(QRegularExpression(R"(.*/log4j-slf4j2-impl-[^/]+\.jar)")) >= 0) {
        image.compilerOptions << "--exclude-config" << ".*" + netty
                              << R"(META-INF/native-image/io\.netty/netty-codec-http/native-image\.properties)";
    }
    // Minecraft 的 classpath 可能超过系统命令行长度限制。
    auto value = paths.join(QDir::listSeparator());
    value.replace("\\", "\\\\").replace("\"", "\\\"");
    const auto bytes = ("-cp\n\"" + value + "\"\n").toUtf8();
    QSaveFile file(image.staging->filePath("classpath.args"));
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return error(QCoreApplication::translate("GameRunner", "无法写入 Native Image 的 classpath 参数文件。"));
    return {};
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
            } else if (token.startsWith("--add-opens") || token.startsWith("--add-exports")) {
                // Native Image 在构建时固化模块关系。只转交启动参数中已声明的已知选项，
                // 不能把任意 JVM 参数或运行时系统属性送入构建器。
                const auto option = arg.argContent.join('=');
                if (option == "--add-opens=java.base/java.lang.invoke=ALL-UNNAMED" ||
                    option == "--add-exports=java.base/jdk.internal.misc=ALL-UNNAMED" ||
                    option == "--add-exports=jdk.naming.dns/com.sun.jndi.dns=java.naming")
                    image->moduleOptions.append(option);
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
            // FML 直接读取 java.class.path 枚举磁盘上的服务 JAR。编译用的
            // @classpath.args 不会设置这个运行时属性，也可能含有仅供编译的覆盖目录。
            runtimeOptions.append("-Djava.class.path=" + image->classPath.join(QDir::listSeparator()));
            launch.jvmArguments = std::move(runtimeOptions);
            return image;
        }
        image->buildReason = QCoreApplication::translate("GameRunner", "原生镜像缺失或校验失败。");
    }

    const int required = std::max(8, version.requiredJavaMajorVersion());
    const auto runtime = search.find(required);
    if (!runtime)
        return error(QCoreApplication::translate("GameRunner",
            "%2构建需要包含 native-image 和采集 Agent 的 GraalVM（Java %1+）。请在“设置 → Java 运行时”中添加，或关闭 GraalVM 启动。")
            .arg(QString::number(required), image->buildReason));
    launch.javaHome = runtime->path.absolutePath();
    image->compiler = JvmScanner::nativeImageBuilder(runtime->path);
    if (image->compiler.isEmpty()) return error(QCoreApplication::translate("GameRunner", "GraalVM 编译工具不可用。"), launch.javaHome);
    image->staging = std::make_unique<QTemporaryDir>(cache.filePath("image-XXXXXX"));
    if (!image->staging->isValid()) return error(QCoreApplication::translate("GameRunner", "无法创建构建临时目录。"), cache.path());
    const auto metadata = image->staging->filePath("metadata");
    if (metadata.contains(',') || metadata.contains("{pid}") || metadata.contains("{datetime}"))
        return error(QCoreApplication::translate("GameRunner", "采集目录含有 Native Image Agent 的保留字符。"), metadata);
    image->program = image->staging->filePath(imageName(image->embedded));
    if (JvmScanner::parseMajorVersion(runtime->version) < 25)
        image->compilerOptions.append("--no-fallback");
    if (auto result = prepareCompilerInputs(*image); !result)
        return std::unexpected(result.error());
    launch.jvmArguments.prepend("-agentlib:native-image-agent=config-output-dir=" + metadata);
    return image;
}

std::expected<QStringList, QString> NativeImagePlan::compilerArguments() const {
    const QDir metadata(staging->filePath("metadata"));
    if (metadata.entryList({"reachability-metadata.json", "*-config.json"}, QDir::Files | QDir::NoSymLinks).isEmpty())
        return std::unexpected(QCoreApplication::translate("GameRunner", "没有采集到 Native Image 元数据，已取消构建。"));
    auto args = compilerOptions;
    args << "-H:ConfigurationFileDirectories=metadata" << "@classpath.args" << "-o" << "game";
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
