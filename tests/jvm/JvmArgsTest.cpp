#include "JvmArgManager/JvmArgs.hpp"
#include "JvmArgManager/JvmProbe.hpp"
#include "JvmArgManager/JvmArgParser.hpp"
#include "GameInstance/instance.hpp"
#include "AppContext/ConfigManager.hpp"
#include "AppContext/AppContext.hpp"
#include <QtTest>
#include <QTemporaryDir>
#include <stdexcept>

// 测试只需上下文引用，不读取真实账号或系统 Keychain。
AppContext::AppContext() {}

class JvmArgsTest : public QObject {
  Q_OBJECT
private slots:
  void runtimeProbe() {
    const auto info = JvmProbe::parse(R"([Global flags]
    uintx MaxHeapSize := 4294967296 {product}
    bool UseG1GC = true {product} {ergonomic}
    ccstr HeapDumpPath =     {manageable} {default}
    ccstr ErrorFile = C:/Some Path/error.log {product} {command line}
Property settings:
    java.version = 1.8.0_402
    java.library.path = /opt/java
        /opt/lib
)");
    QCOMPARE(info.major, 8);
    QCOMPARE(info.collector, "-XX:+UseG1GC");
    QCOMPARE(info.flags.size(), 4);
    QCOMPARE(info.flags.value("MaxHeapSize").value, "4294967296");
    QCOMPARE(info.flags.value("ErrorFile").value, "C:/Some Path/error.log");
    QCOMPARE(info.properties.value("java.library.path"), "/opt/java\n/opt/lib");
    QVERIFY(JvmProbe::parse("Unsupported option").flags.isEmpty());
  }

  void memoryAliases() {
    auto upper = parseJvmArgs({"-Xmx2G", "-XX:InitialHeapSize=1G", "-Xss1M"});
    const auto lower = parseJvmArgs({"-XX:MaxHeapSize=4G", "-Xms2G", "-XX:ThreadStackSize=512"});
    QCOMPARE(upper.mergedOver(lower).toArgs(), upper.toArgs());
    JvmArgs masks;
    masks.blockInherited("-Xmx");
    masks.blockInherited("-Xss");
    QCOMPARE(masks.mergedOver(lower).toArgs(), QStringList{"-Xms2G"});
  }

  void collectorPrecedence() {
    for (const auto &selected : jvmCollectors) {
      const auto option = QString::fromLatin1(selected.option);
      auto instance = parseJvmArgs({option});
      for (const auto &alternative : jvmCollectors) {
        const auto version = parseJvmArgs({QString::fromLatin1(alternative.option)});
        QCOMPARE(instance.mergedOver(version).toArgs(), QStringList{option});
      }
    }
    auto args = parseJvmArgs({"-XX:+UseZGC", "-XX:+UnlockExperimentalVMOptions"});
    QCOMPARE(args.toArgs(), (QStringList{"-XX:+UnlockExperimentalVMOptions", "-XX:+UseZGC"}));
  }

  void parsesValuesAndAliases() {
    auto oldArgs = parseJvmArgs({"-cp", "/path with spaces/libs", "-Xmx2G",
                                "-Dexample=a=b", "-XX:+UseG1GC"});
    auto additional = parseJvmArgs({"--class-path=other", "-Xmx4G", "-Dexample=new",
                                   "-XX:+UseZGC", "-XX:-UseG1GC"});
    auto merged = oldArgs.mergedOver(additional);
    QCOMPARE(merged.toArgs(),
             (QStringList{"-XX:+UseG1GC", "-cp", "/path with spaces/libs",
                          "-Xmx2G", "-Dexample=a=b"}));
  }

  void preservesRepeatableOptions() {
    auto args = parseJvmArgs({"--add-opens", "java.base/java.lang=ALL-UNNAMED",
                             "--add-opens=java.base/java.io=ALL-UNNAMED",
                             "--add-opens=java.base/java.lang=ALL-UNNAMED",
                             "--future-option=value", "${placeholder}"});
    QCOMPARE(args.toArgs(),
             (QStringList{"--add-opens", "java.base/java.lang=ALL-UNNAMED",
                          "--add-opens=java.base/java.io=ALL-UNNAMED",
                          "--future-option=value", "${placeholder}"}));
    QVERIFY_EXCEPTION_THROWN((void)parseJvmArgs({"-cp"}), std::invalid_argument);
    auto empty = parseJvmArgs({});
    QVERIFY(empty.toArgs().isEmpty());
  }

  void classpathPropertySharesIdentity() {
    auto instance = parseJvmArgs({"-Djava.class.path=/custom/libs"});
    auto version = parseJvmArgs({"-cp", "/version/libs"});
    QCOMPARE(instance.mergedOver(version).toArgs(), QStringList{"-Djava.class.path=/custom/libs"});
  }

  void layeredDenyLists() {
    JvmDenyList version;
    version.denyArgument("-Dkeep");
    version.denyArgument("gc");
    version.denyLibrary("demo:core:1@jar");
    version.denyLibrary("demo:core:1:linux");
    version.denyLibraryPath("demo/old.jar");
    auto overrides = parseJvmArgs({"-Dkeep=version"});
    overrides.applyDenyList(version);
    auto instance = parseJvmArgs({"-XX:+UseZGC"});
    instance.blockInherited("-Xmx");
    auto result = instance.mergedOver(overrides).mergedOver(
        parseJvmArgs({"-Xmx1G", "-XX:+UseSerialGC", "-Dkeep=base", "-Dextra=ok"}));
    QCOMPARE(result.toArgs(), (QStringList{"-XX:+UseZGC", "-Dkeep=version", "-Dextra=ok"}));
    QVERIFY(result.denyList().deniesLibrary("demo:core:1"));
    QVERIFY(result.denyList().deniesNative("demo:core:1@jar", "linux"));
    QVERIFY(!result.denyList().deniesLibrary("demo:core:1@zip"));
    QVERIFY(!instance.denyList().hasLibraryPaths());
    auto lower = overrides.mergedOver(parseJvmArgs({"-XX:+UseG1GC", "-Xmx1G"}));
    QCOMPARE(lower.toArgs(), (QStringList{"-Dkeep=version", "-Xmx1G"}));
    QTemporaryDir temp;
    QDir game(temp.path()), global(game.filePath("global")), local(game.filePath("local"));
    QStringList argv{"--class-path=global/demo/old.jar;keep.jar", "--patch-module", "mod=local/demo/old.jar",
                     "-Djava.class.path=keep.jar;global/demo/old.jar", "-Dother=global/demo/old.jar"};
    result.denyList().filterLibraryPaths(argv, game, global, local, ";", {});
    QCOMPARE(argv, (QStringList{"--class-path=keep.jar", "-Djava.class.path=keep.jar", "-Dother=global/demo/old.jar"}));
  }

  void blockedConfigRoundTrip() {
    QTemporaryDir temporary;
    AppContext context;
    Instance original{context};
    original.directory = QDir(temporary.path());
    QVERIFY(original.saveJvmArguments({{{}, "-Xmx"}, {{}, "gc"}, {{}, "-XX:AlwaysPreTouch"}, {{"-Xms64M"}}}));
    Instance loaded{context};
    loaded.directory = original.directory;
    loaded.readJvmArgsConfig();
    QCOMPARE(loaded.jvmArguments, original.jvmArguments);
    const auto version = parseJvmArgs({"-Xmx2G", "-XX:+UseG1GC", "-XX:-AlwaysPreTouch", "-Dkeep=value"});
    auto merged = loaded.getJvmArgs().mergedOver(version);
    QCOMPARE(merged.toArgs(), (QStringList{"-Xms64M", "-Dkeep=value"}));
    QCOMPARE(merged.mergedOver(parseJvmArgs({"-Xmx1G", "-XX:+UseZGC"})).toArgs(), merged.toArgs());
  }

  void instanceConfigRoundTrip() {
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    AppContext context;
    Instance original{context};
    original.directory = QDir(temporary.path());
    original.jvmArguments = {
        JvmArgConfig{{"-Xmx2G"}},
        JvmArgConfig{{"-cp", "/path with spaces/libs"}},
        JvmArgConfig{{"-Dexample=中文"}}};
    original.writeJvmArgsConfig();

    QFile file(original.jvmArgsConfigPath());
    QVERIFY(file.open(QIODevice::ReadOnly));
    auto json = QJsonDocument::fromJson(file.readAll());
    QVERIFY(json.isArray());
    QCOMPARE(json.array().size(), 3);
    QCOMPARE(json.array()[1].toObject()["arguments"].toArray(),
             QJsonArray::fromStringList({"-cp", "/path with spaces/libs"}));

    Instance loaded{context};
    loaded.directory = original.directory;
    loaded.readJvmArgsConfig();
    QCOMPARE(loaded.jvmArguments.size(), 3);
    QCOMPARE(loaded.getJvmArgs().toArgs(), original.getJvmArgs().toArgs());

    // 复制后写配置不能继续绑定到原实例的列表。
    Instance copied = loaded;
    copied.jvmArguments = {JvmArgConfig{{"-Xmx4G"}}};
    copied.writeJvmArgsConfig();
    loaded.readJvmArgsConfig();
    QCOMPARE(loaded.getJvmArgs().toArgs(), (QStringList{"-Xmx4G"}));
    QCOMPARE(original.jvmArguments.size(), 3);
  }

  void rejectsMalformedConfigWithoutReplacingList() {
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    const QString path = temporary.filePath("args.json");
    QList<JvmArgConfig> entries{JvmArgConfig{{"-Xmx2G"}}};
    ArrayConfigManager<JvmArgConfig> manager(path, entries);
    manager.read(); // 文件缺失时保留当前列表。
    QCOMPARE(entries.size(), 1);
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("[{\"arguments\":[\"-cp\",42]}]");
    file.close();
    bool finished = false;
    manager.readAsync([&](bool success, const QString &error) {
      finished = true;
      QVERIFY(!success);
      QVERIFY(!error.isEmpty());
    });
    QVERIFY(finished);
    QCOMPARE(entries.front().arguments, (QStringList{"-Xmx2G"}));
  }

  void preservesTokens() {
    const QStringList tokens{"--module-path", "/path with spaces/modules"};
    JvmArgs args;
    args.addArg(JvmArg(tokens));
    args.addArg(JvmArg(tokens));
    args.addArg(JvmArg(QStringList{"a b", "c"}));
    args.addArg(JvmArg(QStringList{"a", "b c"}));
    const QStringList expected = tokens + QStringList{"a b", "c", "a", "b c"};
    QCOMPARE(args.toArgs(), expected);
    QCOMPARE(args.toArgs(), expected);
  }

  void sortsBeforeCheckingFlags() {
    JvmArgs args;
    JvmArg tuning("-XX:G1HeapRegionSize=8m");
    tuning.requireFlags = {JvmFlag::G1GC};
    args.addArg(tuning);
    args.addArg(JvmArg("-XX:+UseG1GC"));
    args.addArg(JvmArg("-XX:+UseZGC"));
    QCOMPARE(args.toArgs(),
             (QStringList{"-XX:+UseG1GC", "-XX:G1HeapRegionSize=8m"}));
  }

  void rejectedArgumentsCreateNoFlags() {
    JvmArgs args;
    JvmArg rejected("rejected");
    rejected.priority = -1;
    rejected.requireFlags = {JvmFlag::G1GC};
    rejected.createFlags = {JvmFlag::ZGC};
    args.addArg(rejected);
    args.addArg(JvmArg("-XX:+UseG1GC"));
    QCOMPARE(args.toArgs(), (QStringList{"-XX:+UseG1GC"}));
  }

  void mergeKeepsOldFlags() {
    JvmArgs oldArgs;
    oldArgs.addArg(JvmArg("-XX:+UseG1GC"));
    oldArgs.addArg(JvmArg("heap", "-Xmx2G"));
    QCOMPARE(oldArgs.toArgs(), (QStringList{"-XX:+UseG1GC", "-Xmx2G"}));

    JvmArgs additional;
    JvmArg zgc("-XX:+UseZGC");
    zgc.priority = -100; // 即使新项 priority 更小，也不能抢占旧 flags。
    additional.addArg(zgc);
    additional.addArg(JvmArg("heap", "-Xmx4G"));
    JvmArg tuning("g1-tuning");
    tuning.requireFlags = {JvmFlag::G1GC};
    additional.addArg(tuning);

    auto merged = oldArgs.mergedOver(additional);
    const QStringList expected{"-XX:+UseG1GC", "-Xmx2G", "g1-tuning"};
    QCOMPARE(merged.toArgs(), expected);
    QCOMPARE(merged.toArgs(), expected);
    QCOMPARE(oldArgs.toArgs(), (QStringList{"-XX:+UseG1GC", "-Xmx2G"}));
    QCOMPARE(additional.toArgs(), (QStringList{"-XX:+UseZGC", "-Xmx4G"}));
  }

  void mergeResolvesPendingOldArguments() {
    JvmArgs oldArgs;
    oldArgs.addArg(JvmArg("-XX:+UseZGC"));
    JvmArgs additional;
    additional.addArg(JvmArg("-XX:+UseG1GC"));
    (void)additional.toArgs();
    auto merged = oldArgs.mergedOver(additional);
    QCOMPARE(merged.toArgs(), (QStringList{"-XX:+UseZGC"}));
    merged.addArg(JvmArg("-XX:+UseG1GC"));
    QCOMPARE(merged.toArgs(), (QStringList{"-XX:+UseZGC"}));
  }
};

QTEST_APPLESS_MAIN(JvmArgsTest)
#include "JvmArgsTest.moc"
