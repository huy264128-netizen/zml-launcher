#!/usr/bin/env bash
# Run from an extracted zml-source.tar.gz, keeping the original archive next to CMakeLists.txt.
set -euo pipefail
target=$1
version=$2
export JOBS="${JOBS:-3}" JAVA_HOME=/usr/lib/jvm/java-17-openjdk-amd64
export LC_ALL=C.UTF-8
[[ $version =~ ^(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})$ ]]
[[ -s zml-source.tar.gz ]]
mkdir -p build/{dist,logs}
if [[ ${USE_CCACHE:-false} == true ]]; then
    export CCACHE_DIR="$PWD/build/ccache" CCACHE_MAXSIZE=1500M CCACHE_COMPILERCHECK=content
    export CMAKE_CXX_COMPILER_LAUNCHER=ccache CMAKE_C_COMPILER_LAUNCHER=ccache
fi
cmake --version
ninja --version
javac -version
case "$target" in
    linux)
        export CC=gcc-15 CXX=g++-15
        "$CXX" --version
        qtpaths6 --qt-version
        [[ $(qtpaths6 --qt-version) == 6.10.2 ]]
        # CI builds the updater with the package. Other test projects run in parallel jobs.
        group=${3:-all}
        if [[ $group != all && $group != player-services ]]; then
            bash scripts/ci/test-linux.sh "$group"
            exit 0
        fi
        cmake -S . -B build/linux-x64 -G Ninja -DCMAKE_BUILD_TYPE=Release -DZML_RELEASE_VERSION="$version" -DZML_SANDBOX=ON
        cmake --build build/linux-x64 --parallel "$JOBS"
        ZML_AGENT_JAR="$PWD/build/linux-x64/SandboxAgent.jar" CARGO_PROFILE_DEV_DEBUG=0 \
            cargo test --locked --manifest-path sandbox/Cargo.toml --target-dir build/linux-x64/sbox-target
        bash scripts/ci/test-linux.sh "$group"
        python3 scripts/ci/packages.py linux "$version"
        build/tests/player-services/running_update --verify-package "$PWD/build/linux-x64"
        ;;
    windows)
        sdk="$PWD/build/windows-sdk"
        host="$sdk/qt-host"
        triplet=x86_64-w64-mingw32
        "$triplet-g++" -v
        [[ $("$triplet-g++" -dumpversion) == 13* ]]
        "$triplet-g++" -v 2>&1 | grep -F 'Thread model: posix'
        python3 scripts/build-windows.py --stage host
        source_options=()
        if [[ -n ${ZML_SOURCE_COMMIT:-} ]]; then
            source_options+=(--source-commit "$ZML_SOURCE_COMMIT")
        fi
        python3 scripts/build-windows.py --qt-host-path "$host" --jobs "$JOBS" \
            --release-version "$version" --source-archive zml-source.tar.gz "${source_options[@]}"
        probe=build/windows-probe
        cmake -S tests/player-services -B "$probe" -G Ninja -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/toolchains/windows-mingw-x64.cmake" \
            -DZML_WINDOWS_PREFIX="$sdk/prefix" -DQT_HOST_PATH="$host" \
            -DZML_RUNNING_UPDATE_ONLY=ON -DZML_STATIC_LIBARCHIVE=ON
        cmake --build "$probe" --parallel "$JOBS"
        cp build/windows-x64/zml-windows-x64.zip build/dist/
        mkdir -p build/probe
        cp "$probe"/{running_update,update_fixture}.exe build/probe/
        cp scripts/ci/smoke-windows.ps1 build/probe/
        sha256sum build/windows-x64/zml.exe | cut -d' ' -f1 >build/probe/executable.sha256
        ;;
    *) exit 2 ;;
esac
if [[ -n ${CCACHE_DIR:-} ]]; then ccache --show-stats; fi
