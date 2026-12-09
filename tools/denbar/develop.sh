#!/usr/bin/env bash
set -euo pipefail
# Resolve the checkout instead of embedding a drive or developer home directory.
repo="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$repo"
action="${1:-Build}"
variant="${2:-Release}"
git_native="$(cygpath -m "${DENBAR_NATIVE_GIT:?Use develop.ps1 to select native Git}")"
npm_native="$(cygpath -m "${DENBAR_NATIVE_NPM:?Use develop.ps1 to select native npm}")"
node_dir="$(dirname -- "$(cygpath -u "${DENBAR_NATIVE_NODE:?Use develop.ps1 to select native Node}")")"
export PATH="$node_dir:$(dirname -- "$(cygpath -u "$git_native")"):$repo/.venv/Scripts:$PATH"
repo_native="$(cygpath -m "$repo")"
if [[ "$action" == Environment ]]; then
    gcc --version | head -n 1
    cmake --version | head -n 1
    ninja --version
    node --version
    exit 0
fi
if [[ "$action" == WebTest ]]; then
    npm test
    exit 0
fi
release="$(node -p 'JSON.parse(require("fs").readFileSync("docs/denbar/dependencies.lock.json","utf8")).ffmpeg.release')"
ffmpeg="${DENBAR_FFMPEG_ROOT:-$repo/cmake-build-denbar/_deps/ffmpeg-$release/ffmpeg}"
if [[ ! -d "$ffmpeg" ]]; then
    printf 'Pinned FFmpeg is missing: %s\nRestore the archive recorded in docs/denbar/dependencies.lock.json.\n' "$ffmpeg" >&2
    exit 1
fi
if [[ "$variant" == Tests || "$action" == Test || "$action" == Docs ]]; then
    build=cmake-build-denbar
    build_type=RelWithDebInfo
    tests=ON
else
    build=cmake-build-denbar-release
    build_type=Release
    tests=OFF
fi
configure() {
    local fresh=()
    if [[ -f "$build/CMakeCache.txt" ]] && ! grep -Fxq "CMAKE_HOME_DIRECTORY:INTERNAL=$repo_native" "$build/CMakeCache.txt"; then
        fresh=(--fresh)
    fi
    local docs=OFF
    [[ "$action" == Docs ]] && docs=ON
    cmake "${fresh[@]}" -S . -B "$build" -G Ninja \
        "-DCMAKE_BUILD_TYPE=$build_type" "-DBUILD_TESTS=$tests" "-DBUILD_DOCS=$docs" \
        -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DSUNSHINE_USE_STATIC_QT=ON \
        "-DGIT_EXECUTABLE=$git_native" "-DNPM=$npm_native" \
        "-DFFMPEG_PREPARED_BINARIES=$(cygpath -m "$ffmpeg")" \
        -DSUNSHINE_PUBLISHER_NAME=Denbar \
        -DSUNSHINE_PUBLISHER_WEBSITE=https://github.com/TangChengLin/denbar-stream \
        -DSUNSHINE_PUBLISHER_ISSUE_URL=https://github.com/TangChengLin/denbar-stream/issues
}
case "$action" in
    Configure) configure ;;
    Build) configure; cmake --build "$build" --parallel 2 ;;
    Test) configure; cmake --build "$build" --target test_sunshine --parallel 2; (cd "$build/tests" && ./test_sunshine.exe --gtest_color=no) ;;
    Docs)
        "$(cygpath -u "${DENBAR_NATIVE_UV:?Native uv was not selected}")" sync --locked --group docs
        npm --prefix third-party/dockle ci --ignore-scripts
        npm --prefix third-party/dockle run sync:highlighter
        npm --prefix third-party/dockle run sync:lucide
        export PYTHONPATH="$repo_native/third-party/dockle/src"
        configure
        cmake --build "$build" --target docs --parallel 1 ;;
    Package|Installer)
        build=cmake-build-denbar-release; build_type=Release; tests=OFF
        configure
        cmake --build "$build" --parallel 2
        revision="$("$git_native" rev-parse --short=8 HEAD)"
        # Keep a working-tree build from replacing the clean package for its parent commit.
        if [[ -n "$("$git_native" status --porcelain --untracked-files=normal --ignore-submodules=untracked)" ]]; then
            revision="$revision-dirty"
        fi
        name="denbar-stream-$revision-win64-dev"
        if [[ "$action" == Installer ]]; then
            # Keep intermediate ZIPs and previous deliveries separate.
            cpack -G ZIP --config "$build/CPackConfig.cmake" -B "$build/managed-work" \
                "-DCPACK_PACKAGE_FILE_NAME=$name" -DCPACK_PACKAGE_VENDOR=Denbar
            zip="$build/managed-work/$name.zip"
            digest="$(sha256sum "$zip" | cut -c1-12)"
            cmake "-DPACKAGE_ZIP=$zip" "-DOUTPUT_DIR=$build/dist/managed/$revision-$digest" \
                -P cmake/packaging/managed_installer/package.cmake
            exit 0
        fi
        cpack -G ZIP --config "$build/CPackConfig.cmake" -B "$build/dist" \
            "-DCPACK_PACKAGE_FILE_NAME=$name" -DCPACK_PACKAGE_VENDOR=Denbar
        (cd "$build/dist" && sha256sum "$name.zip" > "$name.zip.sha256")
        printf '%s\n' "$name.zip" > "$build/dist/latest-package.txt"
        printf 'Package: %s/dist/%s.zip\n' "$build" "$name" ;;
    *) printf 'Unknown action: %s\n' "$action" >&2; exit 2 ;;
esac
