#!/usr/bin/env bash
# The tests are independent CMake projects. Keep going after a failed suite for its reports.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
logs=$PWD/build/logs
mkdir -p "$logs"
export QT_QPA_PLATFORM=offscreen QT_IM_MODULE=compose QT_IM_MODULES=compose ZML_TEST_ARIA=1
failed=0
projects=("$root"/tests/*/CMakeLists.txt)
# Use the same ordering on every worker, including when new projects are added.
group=${1:-all}
case "$group" in
    all) ;;
    player-services) projects=("$root/tests/player-services/CMakeLists.txt") ;;
    *)
        [[ $group =~ ^(0|[1-9][0-9]*)/([1-9][0-9]*)$ ]] || exit 2
        index=${BASH_REMATCH[1]}
        count=${BASH_REMATCH[2]}
        ((index < count)) || exit 2
        selected=()
        for project in "${projects[@]}"; do
            [[ $project != */player-services/CMakeLists.txt ]] || continue
            if ((index == 0)); then selected+=("$project"); fi
            index=$(((index + 1) % count))
        done
        projects=("${selected[@]}")
        ;;
esac
((${#projects[@]} > 0)) || exit 2
for project in "${projects[@]}"; do
    dir=$(dirname "$project")
    suite=$(basename "$dir")
    target="$PWD/build/tests/$suite"
    flags=()
    display=()
    visual=
    case "$suite" in
        theme-entry|settings-page|assistant-entry)
            visual="$logs/$suite.visual.log"
            : > "$visual" ;;
        render)
            # QRhiWidget needs a window system, even with Mesa software rendering.
            display=(xvfb-run -a env QT_QPA_PLATFORM=xcb LIBGL_ALWAYS_SOFTWARE=1) ;;
        agent|cloud|offline) flags+=(-DZML_TEST_KEYCHAIN=ON) ;;
    esac
    echo "::group::Test $suite"
    if ! (cmake -S "$dir" -B "$target" -G Ninja -DCMAKE_BUILD_TYPE=Release "${flags[@]}" &&
          cmake --build "$target" --parallel "${JOBS:-3}" &&
          ZML_VISUAL_REPORT="$visual" "${display[@]}" ctest --test-dir "$target" --no-tests=error --timeout 180 --output-on-failure \
                --output-junit "$logs/$suite.xml") 2>&1 | tee "$logs/$suite.log"; then
        echo "::error::Failed test project $suite"
        failed=1
    fi
    echo "::endgroup::"
    # Only pixel observations are advisory. CTest failures above stay fatal.
    if [[ -n $visual ]]; then
        echo "::group::Visual report $suite (advisory)"
        if ! python3 -B "$root/scripts/ci/visual_report.py" "$visual"; then
            echo "::warning::Check the $suite visual results in the CI logs artifact"
        fi
        echo "::endgroup::"
    fi
done
exit "$failed"
