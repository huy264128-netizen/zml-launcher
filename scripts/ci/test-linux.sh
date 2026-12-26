#!/usr/bin/env bash
# The tests are independent CMake projects. Keep going after a failed suite for its reports.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
logs=$PWD/build/logs
mkdir -p "$logs"
export QT_QPA_PLATFORM=offscreen QT_IM_MODULE=compose QT_IM_MODULES=compose ZML_TEST_ARIA=1
failed=0
projects=("$root"/tests/*/CMakeLists.txt)
for project in "${projects[@]}"; do
    dir=$(dirname "$project")
    suite=$(basename "$dir")
    target="$PWD/build/tests/$suite"
    flags=()
    case "$suite" in
        agent|cloud|offline) flags+=(-DZML_TEST_KEYCHAIN=ON) ;;
    esac
    echo "::group::Test $suite"
    if ! (cmake -S "$dir" -B "$target" -G Ninja -DCMAKE_BUILD_TYPE=Release "${flags[@]}" &&
          cmake --build "$target" --parallel "${JOBS:-3}" &&
          ctest --test-dir "$target" --no-tests=error --timeout 180 --output-on-failure \
                --output-junit "$logs/$suite.xml") 2>&1 | tee "$logs/$suite.log"; then
        echo "::error::Failed test project $suite"
        failed=1
    fi
    echo "::endgroup::"
done
exit "$failed"
