#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Builds, tests and installs Harness Designer for the current user, on x86_64 or
# arm64 Linux, with no downloads beyond the system package manager (miniz is
# vendored in third_party/). From the repository root:
#
#   Debian 13 or newer (also ChromeOS Linux when it runs Debian 13):
#       packaging/linux/build-native.sh
#     installs the build packages with apt (Qt 6.8 comes from Debian) and builds.
#
#   Any other Linux (e.g. Pop!_OS 24.04, whose Qt 6.4 is too old):
#       QT_PREFIX=~/wiring/Qt/6.8.3/gcc_64 packaging/linux/build-native.sh
#     uses that Qt install and skips apt.
#
# Options (environment variables):
#   QT_PREFIX   Qt 6.8+ install to build against (skips apt)
#   PREFIX      install location (default ~/.local)
#   JOBS        parallel compile jobs (default: CPU count, or 2 when RAM < 6 GB)
#   NO_APT=1    do not run apt even on Debian
#   NO_TESTS=1  skip the test suite
#
# Result: $PREFIX/bin/twisted-harness-designer, plus a menu entry, the .tbh file type
# and the icon under $PREFIX/share.
set -euo pipefail

cd "$(dirname "$0")/../.."
PREFIX="${PREFIX:-$HOME/.local}"
BUILD_DIR="build/native"
ARCH="$(uname -m)"

say() { printf '\n== %s\n' "$*"; }
die() { printf '\nERROR: %s\n' "$*" >&2; exit 1; }

[ -f third_party/miniz/miniz.c ] || die "run this from a checkout that has third_party/miniz"

# ---- which Qt
if [ -n "${QT_PREFIX:-}" ]; then
    QT_PREFIX="${QT_PREFIX/#\~/$HOME}"
    [ -f "${QT_PREFIX}/lib/cmake/Qt6/Qt6Config.cmake" ] \
        || die "QT_PREFIX=${QT_PREFIX} has no lib/cmake/Qt6/Qt6Config.cmake"
    say "Using Qt at ${QT_PREFIX} (${ARCH})"
else
    # shellcheck disable=SC1091
    . "${OS_RELEASE:-/etc/os-release}"  # OS_RELEASE: test hook only
    major="${VERSION_ID%%.*}"
    if [ "${ID:-}" != "debian" ] || [ -z "${major}" ] || [ "${major}" -lt 13 ]; then
        die "this is ${PRETTY_NAME:-an unknown system}. Without QT_PREFIX the script needs \
Debian 13 or newer, whose packages include Qt 6.8. Debian 12 and Ubuntu 24.04 ship Qt 6.4, \
which is too old: install Qt 6.8 and set QT_PREFIX, or use the AppImage on x86_64."
    fi
    say "Debian ${VERSION_ID} (${ARCH}): Qt from the system packages"
    if [ -z "${NO_APT:-}" ]; then
        # Build tools, Qt 6 (Core/Gui/Widgets/Test and the translation tools the build
        # uses), and PyYAML for the design-check tools in tools/wireviz2tbh.
        sudo apt-get update
        sudo apt-get install -y --no-install-recommends \
            build-essential cmake ninja-build \
            qt6-base-dev qt6-tools-dev qt6-l10n-tools \
            python3 python3-yaml
    fi
fi

# ---- how many compile jobs (a small Chromebook can run out of memory with many)
if [ -z "${JOBS:-}" ]; then
    mem_kb="$(awk '/^MemTotal:/ {print $2}' /proc/meminfo)"
    JOBS="$(nproc)"
    if [ "${mem_kb:-0}" -lt 6000000 ] && [ "${JOBS}" -gt 2 ]; then
        JOBS=2
    fi
fi

# ---- configure, build, test
cmake_args=(-S . -B "${BUILD_DIR}" -G Ninja
            -DCMAKE_BUILD_TYPE=Release
            -DCMAKE_INSTALL_PREFIX="${PREFIX}")
if [ -n "${QT_PREFIX:-}" ]; then
    # The installed program finds this Qt through its RPATH (Qt is not in the system
    # library path). Moving or deleting that Qt breaks the installed program.
    cmake_args+=(-DCMAKE_PREFIX_PATH="${QT_PREFIX}" -DCMAKE_INSTALL_RPATH="${QT_PREFIX}/lib")
fi
say "Configuring"
cmake "${cmake_args[@]}"
say "Building with ${JOBS} jobs"
cmake --build "${BUILD_DIR}" -j "${JOBS}"
if [ -z "${NO_TESTS:-}" ]; then
    say "Running tests"
    QT_QPA_PLATFORM=offscreen ctest --test-dir "${BUILD_DIR}" --output-on-failure
fi

# ---- install for this user
say "Installing to ${PREFIX}"
cmake --install "${BUILD_DIR}"
desktop="${PREFIX}/share/applications/twisted-harness-designer.desktop"
if [ -f "${desktop}" ]; then
    # Absolute path, so the menu entry works even when $PREFIX/bin is not on PATH.
    sed -i "s|^Exec=twisted-harness-designer|Exec=${PREFIX}/bin/twisted-harness-designer|" "${desktop}"
fi
command -v update-desktop-database >/dev/null && update-desktop-database "${PREFIX}/share/applications" || true
command -v update-mime-database >/dev/null && update-mime-database "${PREFIX}/share/mime" || true

# ---- design-check tools
if python3 -c "import yaml" 2>/dev/null; then
    yaml_note="PyYAML present: tools/wireviz2tbh checks will run"
else
    yaml_note="PyYAML missing: the design checks need it (Debian: sudo apt install python3-yaml)"
fi

say "Done"
echo "Program:  ${PREFIX}/bin/twisted-harness-designer"
echo "Menu:     ${desktop}"
echo "Python:   ${yaml_note}"
