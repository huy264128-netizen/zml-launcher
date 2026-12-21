#include "../FixtureAccount.hpp"
#include "GameInstance/version.hpp"
#include "GameRunner/JvmGameRunner.hpp"
#include "JvmArgManager/JvmArgParser.hpp"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <archive.h>
#include <archive_entry.h>

AppContext::AppContext() {}

namespace {
bool write(const QString &path, const QByteArray &bytes) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
QJsonObject descriptor(const QByteArray &bytes, const QString &path = {}) {
    QJsonObject result{{"size", bytes.size()},
        {"sha1", QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex())}};
    if (!path.isEmpty()) result.insert("path", path);
    return result;
}
QByteArray read(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}
QJsonObject conditional(const QJsonArray &rules, const QJsonValue &value) {
    return {{"rules", rules}, {"value", value}};
}
bool zip(const QString &path, const QMap<QString, QByteArray> &files, bool link = false) {
    archive *writer = archive_write_new();
    archive_write_set_format_zip(writer);
    QByteArray bytes(1024 * 1024, Qt::Uninitialized);
    size_t size = 0;
    if (archive_write_open_memory(writer, bytes.data(), bytes.size(), &size) != ARCHIVE_OK) {
        archive_write_free(writer);
        return false;
    }
    bool ok = true;
    for (auto i = files.begin(); i != files.end(); ++i) {
        archive_entry *entry = archive_entry_new();
        archive_entry_set_pathname_utf8(entry, i.key().toUtf8().constData());
        archive_entry_set_filetype(entry, link ? AE_IFLNK : AE_IFREG);
        archive_entry_set_perm(entry, 0644);
        archive_entry_set_size(entry, link ? 0 : i.value().size());
        if (link) archive_entry_set_symlink(entry, "../outside");
        ok &= archive_write_header(writer, entry) == ARCHIVE_OK;
        if (!link) ok &= archive_write_data(writer, i.value().constData(), i.value().size()) == i.value().size();
        archive_entry_free(entry);
    }
    ok &= archive_write_close(writer) == ARCHIVE_OK;
    archive_write_free(writer);
    return ok && write(path, bytes.first(size));
}
}

class VersionTest : public QObject {
    Q_OBJECT
    AppContext app;
    std::unique_ptr<QTemporaryDir> root;
    QDir minecraft;
    LaunchContext context;
    QJsonObject base;

    QString versionPath(const QString &id) const { return minecraft.absoluteFilePath("versions/" + id + '/' + id + ".json"); }
    bool save(const QString &id, const QJsonObject &json) {
        return write(versionPath(id), QJsonDocument(json).toJson());
    }
    Version version(const QString &id) {
        Version v(app);
        v.directory = QDir(minecraft.absoluteFilePath("versions/" + id));
        return v;
    }
    QJsonObject artifact(const QString &name, const QString &path, const QByteArray &bytes) {
        if (!write(minecraft.absoluteFilePath("libraries/" + path), bytes)) return {};
        return {{"name", name}, {"downloads", QJsonObject{{"artifact", descriptor(bytes, path)}}}};
    }
    QJsonObject native(const QString &path) {
        auto metadata = descriptor(read(minecraft.absoluteFilePath("libraries/" + path)), path);
        return {{"name", "test:native:1"},
            {"downloads", QJsonObject{{"classifiers", QJsonObject{{"natives-linux-64", metadata}, {"natives-windows-64", metadata}}}}},
            {"natives", QJsonObject{{"linux", "natives-linux-${arch}"}, {"windows", "natives-windows-${arch}"}}},
            {"extract", QJsonObject{{"exclude", QJsonArray{"ignored/"}}}}};
    }
private slots:
    void init() {
        root = std::make_unique<QTemporaryDir>();
        QVERIFY(root->isValid());
        minecraft = QDir(root->filePath("minecraft 中文"));
        QVERIFY(minecraft.mkpath("versions/base"));
        QVERIFY(QDir().mkpath(root->filePath("game with spaces")));
        const auto javaHome = root->filePath("java home");
#ifdef Q_OS_WIN
        const auto executable = javaHome + "/bin/java.exe";
#else
        const auto executable = javaHome + "/bin/java";
#endif
        QVERIFY(write(executable, "fake Java, scanner must not execute"));
        QVERIFY(QFile::setPermissions(executable, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(write(javaHome + "/release", "JAVA_VERSION=\"21.0.2\"\nOS_ARCH=\"amd64\"\n"));
        context = LaunchContext{};
        context.minecraftDirectory = minecraft;
        context.gameDirectory = QDir(root->filePath("game with spaces"));
        context.javaHome = javaHome;
        context.platform.arch = "x86_64";
        context.account = FixtureAccount::make("User 中文", QUuid("{12345678-1234-5678-9abc-123456789abc}"), "secret-test-token");
        base = {{"id", "base"}, {"mainClass", "game.Main"}, {"type", "release"},
                {"javaVersion", QJsonObject{{"majorVersion", 17}}},
                {"downloads", QJsonObject{{"client", descriptor("client")}}},
                {"arguments", QJsonObject{{"jvm", QJsonArray{"-Xmx1G", "-cp", "${classpath}"}},
                    {"game", QJsonArray{"--username", "${auth_player_name}", "--version", "${version_name}",
                       "--uuid", "${auth_uuid}", "--accessToken", "${auth_access_token}"}}}}};
        QVERIFY(write(minecraft.absoluteFilePath("versions/base/base.jar"), "client"));
        QVERIFY(save("base", base));
    }

    void inheritanceAndRules() {
        auto old = artifact("test:core:1", "test/core/1/core-1.jar", "old");
        auto windows = artifact("test:win:1", "test/win/1/win-1.jar", "windows");
        windows.insert("rules", QJsonArray{QJsonObject{{"action", "allow"}, {"os", QJsonObject{{"name", "windows"}}}}});
        base.insert("libraries", QJsonArray{old, windows});
        QVERIFY(save("base", base));
        auto replacement = artifact("test:core:2", "test/core/2/core-2.jar", "new");
        QVERIFY(QFile::remove(minecraft.absoluteFilePath("libraries/test/core/1/core-1.jar")));
        QJsonObject child{{"id", "child"}, {"inheritsFrom", "base"}, {"mainClass", "loader.Main"},
            {"libraries", QJsonArray{replacement}},
            {"arguments", QJsonObject{{"jvm", QJsonArray{"-Xmx2G"}}, {"game", QJsonArray{
                conditional(QJsonArray{QJsonObject{{"action", "allow"}, {"features", QJsonObject{{"has_custom_resolution", true}}}}},
                            QJsonArray{"--width", "${resolution_width}"})}}}}};
        QVERIFY(save("child", child));
        QVERIFY(save("grandchild", {{"id", "grandchild"}, {"inheritsFrom", "child"}}));
        auto v = version("grandchild");
        QVERIFY(v.loadJson());
        QCOMPARE(v.id(), "grandchild");
        QCOMPARE(v.mainClassName(), "loader.Main");
        QCOMPARE(v.spec.minecraftVersion, "base");
        QCOMPARE(v.requiredJavaMajorVersion(), 17);
        context.platform.osName = "linux";
        context.platform.features.insert("has_custom_resolution", true);
        auto plan = v.prepareLaunch(context);
        QVERIFY2(plan.has_value(), plan ? "" : qPrintable(plan.error().message));
        QVERIFY(plan->jvmArguments.contains("-Xmx2G"));
        QVERIFY(!plan->jvmArguments.contains("-Xmx1G"));
        const auto cp = plan->jvmArguments.at(plan->jvmArguments.indexOf("-cp") + 1);
        QVERIFY(cp.contains("core-2.jar"));
        QVERIFY(!cp.contains("core-1.jar"));
        QVERIFY(!cp.contains("win-1.jar"));
        QVERIFY(cp.contains("base.jar"));
        QCOMPARE(plan->gameArguments, QStringList({"--username", "User 中文", "--version", "grandchild", "--uuid",
            "12345678123456789abc123456789abc", "--accessToken", "secret-test-token", "--width", "854"}));
        context.instanceJvmArguments = parseJvmArgs({"-Xmx4G"});
        auto overridden = v.prepareLaunch(context);
        QVERIFY(overridden);
        QVERIFY(overridden->jvmArguments.contains("-Xmx4G"));
        QVERIFY(!overridden->jvmArguments.contains("-Xmx2G"));
        context.platform.osName = "windows";
        auto win = v.prepareLaunch(context);
        QVERIFY(win);
        QVERIFY(win->jvmArguments.join(' ').contains("win-1.jar"));
        QVERIFY(win->jvmArguments.at(win->jvmArguments.indexOf("-cp") + 1).contains(';'));
    }

    void parseFailureIsTransactional() {
        auto v = version("base");
        QVERIFY(v.loadJson());
        QVERIFY(write(versionPath("base"), "{broken"));
        auto invalid = v.loadJson();
        QVERIFY(!invalid);
        QCOMPARE(invalid.error().code, VersionErrorCode::InvalidJson);
        QCOMPARE(v.id(), "base");
        QVERIFY(v.prepareLaunch(context));
        QVERIFY(save("a", {{"id", "a"}, {"inheritsFrom", "b"}}));
        QVERIFY(save("b", {{"id", "b"}, {"inheritsFrom", "a"}}));
        auto cycle = version("a").loadJson();
        QVERIFY(!cycle);
        QCOMPARE(cycle.error().code, VersionErrorCode::InheritanceCycle);
        QVERIFY(save("missing", {{"id", "missing"}, {"inheritsFrom", "absent"}}));
        auto missing = version("missing").loadJson();
        QVERIFY(!missing);
        QCOMPARE(missing.error().code, VersionErrorCode::MissingParent);
        QVERIFY(save("escape", {{"id", "escape"}, {"inheritsFrom", "../outside"}}));
        QVERIFY(!version("escape").loadJson());
        base.insert("libraries", QJsonArray{QJsonObject{{"name", "test:bad:1"}, {"rules", QJsonArray{QJsonObject{{"action", "maybe"}}}}}});
        QVERIFY(save("base", base));
        QVERIFY(!version("base").loadJson());
    }

    void missingAndCorruptFiles() {
        auto v = version("base");
        auto notLoaded = v.prepareLaunch(context);
        QVERIFY(!notLoaded);
        QCOMPARE(notLoaded.error().code, VersionErrorCode::NotLoaded);
        QVERIFY(v.loadJson());
        QVERIFY(write(minecraft.absoluteFilePath("versions/base/base.jar"), "wrong!"));
        const auto corrupt = v.prepareLaunch(context);
        QVERIFY(!corrupt);
        QCOMPARE(corrupt.error().code, VersionErrorCode::ChecksumMismatch);
        QVERIFY(!corrupt.error().message.contains(context.account.accessToken));
        context.verifyHashes = false;
        QVERIFY(write(minecraft.absoluteFilePath("versions/base/base.jar"), "short"));
        QVERIFY(!v.prepareLaunch(context)); // 声明的大小仍须一致。
        QVERIFY(QFile::remove(minecraft.absoluteFilePath("versions/base/base.jar")));
        auto missing = v.prepareLaunch(context);
        QVERIFY(!missing);
        QCOMPARE(missing.error().code, VersionErrorCode::MissingFile);
        QVERIFY(missing.error().path.endsWith("base.jar"));
    }

    void nativesAndLease() {
        const QString path = "test/native/1/native-1-natives.jar";
        QVERIFY(zip(minecraft.absoluteFilePath("libraries/" + path),
            {{"libtest.so", "native"}, {"META-INF/MANIFEST.MF", "manifest"}, {"ignored/file.txt", "ignored"}}));
        base.insert("libraries", QJsonArray{native(path)});
        QVERIFY(save("base", base));
        auto v = version("base");
        QVERIFY(v.loadJson());
        auto plan = v.prepareLaunch(context);
        QVERIFY2(plan.has_value(), plan ? "" : qPrintable(plan.error().message));
        QCOMPARE(read(plan->nativesDirectory.filePath("libtest.so")), QByteArray("native"));
        QVERIFY(!QFileInfo::exists(plan->nativesDirectory.filePath("META-INF/MANIFEST.MF")));
        QVERIFY(!QFileInfo::exists(plan->nativesDirectory.filePath("ignored/file.txt")));
        auto copy = *plan;
        const auto extracted = copy.nativesDirectory.path();
        auto second = v.prepareLaunch(context);
        QVERIFY(second);
        QVERIFY(second->nativesDirectory.path() != extracted);
        plan = std::unexpected(VersionError{});
        QVERIFY(QFileInfo::exists(extracted));
        copy.nativeWorkspace.reset();
        QVERIFY(!QFileInfo::exists(extracted));
    }

    void unsafeNatives_data() {
        QTest::addColumn<QString>("entry");
        QTest::addColumn<bool>("link");
        QTest::newRow("parent") << "../escape.so" << false;
        QTest::newRow("absolute") << "/escape.so" << false;
        QTest::newRow("windows") << "C:/escape.dll" << false;
        QTest::newRow("backslash") << "..\\escape.dll" << false;
        QTest::newRow("symlink") << "link.so" << true;
    }
    void unsafeNatives() {
        QFETCH(QString, entry);
        QFETCH(bool, link);
        const QString path = "test/native.jar";
        QVERIFY(zip(minecraft.absoluteFilePath("libraries/" + path), {{entry, "bad"}}, link));
        base.insert("libraries", QJsonArray{native(path)});
        QVERIFY(save("base", base));
        auto v = version("base");
        QVERIFY(v.loadJson());
        const auto result = v.prepareLaunch(context);
        QVERIFY(!result);
        QCOMPARE(result.error().code, VersionErrorCode::NativeExtraction);
        QVERIFY(QDir(context.gameDirectory.filePath("zml/natives")).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty());
    }

    void assetsAndLogging() {
        const QByteArray asset = "asset data";
        const auto hash = descriptor(asset)["sha1"].toString();
        const auto objectPath = minecraft.filePath("assets/objects/" + hash.left(2) + '/' + hash);
        QVERIFY(write(objectPath, asset));
        const QJsonObject index{{"objects", QJsonObject{{"minecraft/lang/en_us.json", QJsonObject{{"hash", hash}, {"size", asset.size()}}}}},
                                {"virtual", true}, {"map_to_resources", true}};
        const auto bytes = QJsonDocument(index).toJson();
        QVERIFY(write(minecraft.filePath("assets/indexes/test.json"), bytes));
        auto indexDescriptor = descriptor(bytes);
        indexDescriptor.insert("id", "test");
        base.insert("assetIndex", indexDescriptor);
        const QByteArray config = "<Configuration/>";
        QVERIFY(write(minecraft.filePath("assets/log_configs/test.xml"), config));
        auto loggingDescriptor = descriptor(config);
        loggingDescriptor.insert("id", "test.xml");
        base.insert("logging", QJsonObject{{"client", QJsonObject{{"file", loggingDescriptor},
            {"argument", "-Dlog4j.configurationFile=${path}"}}}});
        auto arguments = base["arguments"].toObject();
        arguments.insert("game", QJsonArray{"${game_assets}", "${assets_index_name}"});
        base.insert("arguments", arguments);
        QVERIFY(save("base", base));
        auto v = version("base");
        QVERIFY(v.loadJson());
        auto plan = v.prepareLaunch(context);
        QVERIFY2(plan.has_value(), plan ? "" : qPrintable(plan.error().message));
        QCOMPARE(read(minecraft.filePath("assets/virtual/test/minecraft/lang/en_us.json")), asset);
        QCOMPARE(read(context.gameDirectory.filePath("resources/minecraft/lang/en_us.json")), asset);
        QCOMPARE(plan->gameArguments, QStringList({minecraft.absoluteFilePath("assets/virtual/test"), "test"}));
        QVERIFY(plan->jvmArguments.contains("-Dlog4j.configurationFile=" + minecraft.absoluteFilePath("assets/log_configs/test.xml")));
        QVERIFY(QFile::remove(objectPath));
        auto missing = v.prepareLaunch(context);
        QVERIFY(!missing);
        QCOMPARE(missing.error().path, QFileInfo(objectPath).absoluteFilePath());
    }

    void legacyArgumentsAndUnknownPlaceholder() {
        base.remove("arguments");
        base.insert("minecraftArguments", "--username ${auth_player_name} --label \"two words\" --empty '' --session ${auth_session}");
        QVERIFY(save("base", base));
        auto v = version("base");
        QVERIFY(v.loadJson());
        auto plan = v.prepareLaunch(context);
        QVERIFY(plan);
        QCOMPARE(plan->gameArguments, QStringList({"--username", "User 中文", "--label", "two words", "--empty", "",
            "--session", "token:secret-test-token:12345678123456789abc123456789abc"}));
        QVERIFY(plan->jvmArguments.contains("-cp"));
        base.insert("minecraftArguments", "${missing}");
        QVERIFY(save("base", base));
        QVERIFY(v.loadJson());
        auto missing = v.prepareLaunch(context);
        QVERIFY(!missing);
        QCOMPARE(missing.error().code, VersionErrorCode::UnknownPlaceholder);
        context.extraPlaceholders.insert("missing", "literal value with spaces");
        auto resolved = v.prepareLaunch(context);
        QVERIFY(resolved);
        QCOMPARE(resolved->gameArguments, QStringList{"literal value with spaces"});
    }

    void javaCompatibility() {
        auto v = version("base");
        QVERIFY(v.loadJson());
        QVERIFY(write(context.javaHome + "/release", "JAVA_VERSION=\"1.8.0_402\"\nOS_ARCH=\"amd64\"\n"));
        auto old = v.prepareLaunch(context);
        QVERIFY(!old);
        QCOMPARE(old.error().code, VersionErrorCode::IncompatibleJava);
        QVERIFY(write(context.javaHome + "/release", "JAVA_VERSION=\"21\"\nOS_ARCH=\"aarch64\"\n"));
        QVERIFY(!v.prepareLaunch(context));
    }

    void ruleOrderingAndModernNatives() {
        const QString path = "test/modern/1/modern-1-natives-linux.jar";
        QVERIFY(zip(minecraft.absoluteFilePath("libraries/" + path), {{"libmodern.so", "modern"}}));
        auto library = artifact("test:modern:1:natives-linux", path,
                                read(minecraft.absoluteFilePath("libraries/" + path)));
        base.insert("libraries", QJsonArray{library});
        auto arguments = base["arguments"].toObject();
        arguments.insert("game", QJsonArray{
            conditional(QJsonArray{QJsonObject{{"action", "allow"}}, QJsonObject{{"action", "disallow"}}}, "--denied"),
            conditional(QJsonArray{QJsonObject{{"action", "allow"}, {"os", QJsonObject{{"arch", "x86"}}}}}, "--32bit"),
            conditional(QJsonArray{QJsonObject{{"action", "allow"}, {"os", QJsonObject{{"version", "^6\\."}}}}}, "--kernel6"),
            conditional(QJsonArray{QJsonObject{{"action", "allow"}, {"features", QJsonObject{{"is_demo_user", false}}}}}, "--notDemo"),
            conditional(QJsonArray{QJsonObject{{"action", "disallow"}}, QJsonObject{{"action", "allow"}}}, "--lastAllowed")});
        base.insert("arguments", arguments);
        QVERIFY(save("base", base));
        context.platform.osName = "linux";
        context.platform.osVersion = "6.12.1";
        auto v = version("base");
        QVERIFY(v.loadJson());
        auto plan = v.prepareLaunch(context);
        QVERIFY(plan);
        QCOMPARE(plan->gameArguments, QStringList({"--kernel6", "--notDemo", "--lastAllowed"}));
        QCOMPARE(read(plan->nativesDirectory.filePath("libmodern.so")), QByteArray("modern"));
    }

    void launchPreparedPlan() {
        const auto jar = read(QStringLiteral(ZML_FIXTURE_JAR));
        QVERIFY(!jar.isEmpty());
        QVERIFY(write(minecraft.filePath("versions/base/base.jar"), jar));
        base.insert("downloads", QJsonObject{{"client", descriptor(jar)}});
        base.insert("mainClass", "RunnerFixture");
        base.insert("arguments", QJsonObject{{"game", QJsonArray{"normal", "${auth_player_name}", "${version_name}"}}});
        QVERIFY(save("base", base));
        context.javaHome = QStringLiteral(ZML_REAL_JAVA_HOME);
        context.platform.arch = QSysInfo::currentCpuArchitecture();
        auto v = version("base");
        QVERIFY(v.loadJson());
        auto plan = v.prepareLaunch(context);
        QVERIFY2(plan.has_value(), plan ? "" : qPrintable(plan.error().message));
        DotMinecraft mc(app);
        Instance instance(app);
        JvmGameRunner runner(app, mc, instance, *plan);
        QSignalSpy done(&runner, &AbstractGameRunner::streamFinished);
        QByteArray output;
        connect(&runner, &AbstractGameRunner::sendLog, this, [&](const QByteArray &bytes) { output += bytes; });
        runner.launch();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().first().toInt(), 0);
        QVERIFY(output.contains("arg[User 中文]"));
        QVERIFY(output.contains("arg[base]"));
        QVERIFY(output.contains(("cwd=" + context.gameDirectory.absolutePath()).toUtf8()));
        QVERIFY(output.contains("stderr-marker"));
    }
};

QTEST_GUILESS_MAIN(VersionTest)
#include "VersionTest.moc"
