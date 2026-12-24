# Windows x64 静态构建

Linux 上使用 MinGW-w64 交叉编译。项目提供 `cmake/toolchains/windows-mingw-x64.cmake`
和 `scripts/build-windows.py`，依赖缓存、源码、日志和产物均放在被 Git 忽略的 `build/` 中。

需要 Python 3.12+、CMake、Ninja、curl、MinGW-w64 GCC/binutils、Linux JDK 17+
和 Linux Qt 6.12.0 的构建工具。默认宿主 Qt 前缀 `/usr`，适配 Arch/CachyOS；
其他安装位置通过 `--qt-host-path` 指定。宿主 Qt 必须与目标 Qt 保持相同版本。

```sh
sudo pacman -Syu --needed mingw-w64-gcc cmake ninja curl python git base-devel
python3 scripts/build-windows.py --jobs 4
```

首次执行会从上游下载并校验固定 SHA-256，编译 Windows 静态依赖，再构建和打包启动器。
清单见 `cmake/windows-dependencies.json`：Qt Base/NetworkAuth 6.12.0、QtKeychain 0.18.0、
zlib 1.4、LibArchive 3.8.9 和 OpenJDK 17.0.17+10 的 JNI 头文件及许可证。
脚本检查宿主 Qt 版本，验证缓存文件哈希，不信任下载失败后的部分文件。
Qt 使用内置字体、图片和正则依赖，不构建 SQL、PrintSupport、OpenGL、测试和示例。
TLS 使用 Windows Schannel，LibArchive 启用 ZIP/JAR 所需的 zlib 和系统 CNG，
不引入额外的压缩/加密库；此 SDK 不提供需要可选 LZMA、Zstd 等库的压缩格式支持。

构建期间可查看 `build/windows-sdk/*-build.log`，默认并行度为 4，避免 Qt 编译占满内存。
重跑会复用下载缓存和增量构建。支持分别执行：

```sh
python3 scripts/build-windows.py --stage sdk     # 仅准备依赖
python3 scripts/build-windows.py --stage app     # 依赖已有时，仅构建程序
python3 scripts/build-windows.py --stage package # 仅检查和打包现有程序
```

输出为 `build/windows-x64/zml.exe` 和 `build/windows-x64/zml-windows-x64.zip`。
打包使用独立临时目录。项目源码中出现符号链接或未识别的文件类型时会停止打包，请检查是否混入游戏或账号文件。
ZIP 内包含启动器、隐私说明、GPLv3、第三方声明、依赖版本/哈希清单、二进制哈希和实际导入 DLL 列表，
以及当前项目源码、所用依赖源码包、JNI 头文件和对应许可证。
这是便携 ZIP，用户解压后运行；aria2 和游戏 JVM 仍由现有流程单独查找/安装。

## CMake 接入

不使用脚本时，可在已经具备目标依赖的情况下配置：

```sh
cmake -S . -B build/windows-x64 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/windows-mingw-x64.cmake \
  -DZML_WINDOWS_PREFIX="$PWD/build/windows-sdk/prefix" \
  -DQT_HOST_PATH=/usr \
  -DZML_TARGET_JAVA_HOME="$PWD/build/windows-sdk/jni" \
  -DZML_STATIC_LIBARCHIVE=ON \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build/windows-x64 -j4
```

`JAVA_HOME` 和 `Java_JAVAC_EXECUTABLE` 指向构建机 Linux JDK；
`ZML_TARGET_JAVA_HOME` 只提供目标 JNI 头文件，不能把两者混用。
精简 SDK 缺少 `jvmti.h` 时，CMake 单独复制宿主 JDK 的平台无关 JVMTI 声明，仍使用目标 JNI 头和调用约定。
也可以指定解压后的 Windows JDK，包含 `include/jni.h` 和 `include/win32/jni_md.h` 即可。
构建不依赖 `jvm.lib`，程序运行时动态加载用户选择的 `jvm.dll`。

Windows 程序使用 GUI 子系统、Windows 10 API 和 `NOMINMAX`；MSVC 下启用 UTF-8 源码。
`ZML_STATIC_MINGW_RUNTIME` 默认开启，将 MinGW 运行库静态链接。
`ZML_STATIC_LIBARCHIVE` 仅用于脚本构建的 zlib/CNG 版静态 LibArchive，
负责 `LIBARCHIVE_STATIC` 宏及 zlib/bcrypt 的传递链接；其他依赖组合须相应配置传递依赖。
Qt 的平台和 TLS 静态插件由 Qt CMake 的最终链接步骤导入。

Windows 原生构建可使用同版本 Qt/QtKeychain/LibArchive 和 JDK，普通 CMake 配置不需要
此交叉工具链；MSVC 的第三方库必须同工具链/运行库配置，不能混用 MinGW 库。

打包前会检查 `NvOptimusEnablement` 导出和动态依赖，拒绝包含预期静态库的 DLL 导入。
编译或 Wine 启动检查不能替代 Windows 实机上的 JNI、独显选择、Keychain 和游戏启动验证。

参考：[Qt 交叉编译](https://doc.qt.io/qt-6/cross-compiling-qt.html)、
[Qt 静态插件导入](https://doc.qt.io/qt-6/qt-import-plugins.html)。
