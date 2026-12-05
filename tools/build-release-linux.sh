#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
#
# Build a native Linux release package of MikuMikuPerch.
#
# Usage:
#   tools/build-release-linux.sh                 # build + install into dist
#   tools/build-release-linux.sh --install-deps  # install Debian build dependencies first
#   tools/build-release-linux.sh --test          # run the Qt regression tests after building
#   tools/build-release-linux.sh --package       # also create a .tar.gz next to the prefix
#
# Everything can be overridden with flags or environment variables; run --help.

set -euo pipefail

repo_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
prefix=${PERCH_RELEASE_PREFIX:-"$repo_root/dist"}
build_dir=${PERCH_BUILD_DIR:-"$repo_root/build/release"}
jobs=${PERCH_BUILD_JOBS:-$(nproc 2>/dev/null || echo 4)}
install_deps=0
run_tests=0
make_package=0
clean_build=0

debian_packages=(
  build-essential cmake python3
  qt6-base-dev qt6-multimedia-dev
  libglm-dev libbullet-dev libxcb1-dev
  libssl-dev libavcodec-dev libavutil-dev
)

usage() {
  cat <<'EOF'
Build a native Linux release of MikuMikuPerch.

Options:
  --prefix DIR       Install directory (default: dist)
  --build-dir DIR    CMake build directory (default: build/release)
  --jobs N           Parallel build jobs (default: number of CPUs)
  --install-deps     Install Debian/Ubuntu build dependencies with apt
  --test             Run the PMX, host, SDK and shared-runtime CTest suites
  --package          Create <prefix>-linux-x86_64.tar.gz next to the prefix
  --clean            Remove the build directory before configuring
  -h, --help         Show this help

Environment:
  PERCH_RELEASE_PREFIX, PERCH_BUILD_DIR, PERCH_BUILD_JOBS
EOF
}

die() {
  printf 'error: %s\n' "$*" >&2
  exit 1
}

have() {
  command -v "$1" >/dev/null 2>&1
}

while (($#)); do
  case $1 in
    --prefix) prefix=${2:?--prefix needs a directory}; shift 2 ;;
    --build-dir) build_dir=${2:?--build-dir needs a directory}; shift 2 ;;
    --jobs) jobs=${2:?--jobs needs a number}; shift 2 ;;
    --install-deps) install_deps=1; shift ;;
    --test) run_tests=1; shift ;;
    --package) make_package=1; shift ;;
    --clean) clean_build=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) die "unknown option: $1 (try --help)" ;;
  esac
done

# ---------------------------------------------------------------------------
# Dependencies
# ---------------------------------------------------------------------------

missing_commands=()
for cmd in cmake c++; do
  have "$cmd" || missing_commands+=("$cmd")
done

missing_packages=()
if have dpkg-query; then
  for pkg in "${debian_packages[@]}"; do
    status=$(dpkg-query -W -f='${Status}' "$pkg" 2>/dev/null || true)
    case $status in
      *"install ok installed"*) ;;
      *) missing_packages+=("$pkg") ;;
    esac
  done
fi

if ((${#missing_commands[@]} || ${#missing_packages[@]})); then
  printf 'Missing build dependencies:\n' >&2
  ((${#missing_commands[@]})) && printf '  commands: %s\n' "${missing_commands[*]}" >&2
  ((${#missing_packages[@]})) && printf '  packages: %s\n' "${missing_packages[*]}" >&2

  if ((install_deps)); then
    have apt-get || die "automatic dependency installation needs apt-get"
    privilege=()
    if ((EUID != 0)); then
      if have pkexec; then
        privilege=(pkexec)
      elif have sudo; then
        privilege=(sudo)
      else
        die "need pkexec or sudo to install packages"
      fi
    fi
    "${privilege[@]}" apt-get update
    "${privilege[@]}" apt-get install -y "${debian_packages[@]}"
  else
    printf '\nInstall them with:\n  sudo apt-get install -y %s\nor rerun this script with --install-deps.\n' \
      "${debian_packages[*]}" >&2
    exit 1
  fi
fi

have cmake || die "cmake is not on PATH"
cmake_version=$(cmake --version | head -n1 | awk '{print $3}')
printf 'Using CMake %s, %s jobs\n' "$cmake_version" "$jobs"

# ---------------------------------------------------------------------------
# Configure and build
# ---------------------------------------------------------------------------

if ((clean_build)); then
  printf 'Removing %s\n' "$build_dir"
  rm -rf -- "$build_dir"
fi

generator=()
if have ninja; then
  generator=(-G Ninja)
fi

printf '\n==> Configuring in %s\n' "$build_dir"
cmake -S "$repo_root" -B "$build_dir" "${generator[@]}" \
  -DCMAKE_BUILD_TYPE=Release \
  -DPERCH_BUILD_QT=ON

printf '\n==> Building perch_qt\n'
if ((run_tests)); then
  cmake --build "$build_dir" --parallel "$jobs"
else
  cmake --build "$build_dir" --target perch_qt --parallel "$jobs"
fi

if ((run_tests)); then
  printf '\n==> Running tests\n'
  test_cmd=(ctest --test-dir "$build_dir" --output-on-failure)
  if [[ -z ${QT_QPA_PLATFORM:-} && -n ${DISPLAY:-} ]]; then
    export QT_QPA_PLATFORM=xcb
  fi
  if [[ -z ${DISPLAY:-} && -z ${WAYLAND_DISPLAY:-} ]] && have xvfb-run; then
    test_cmd=(xvfb-run -a "${test_cmd[@]}")
  fi
  "${test_cmd[@]}"
fi

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------

printf '\n==> Installing into %s\n' "$prefix"
mkdir -p -- "$prefix"
cmake --install "$build_dir" --prefix "$prefix"

required=(
  MikuMikuPerch
  build-info-linux.json
  shaders/qt/MmdVS.glsl
  shaders/qt/MmdPS.glsl
  shaders/qt/ShadowVS.glsl
  shaders/qt/ShadowPS.glsl
  shaders/qt/BlurVS.glsl
  shaders/qt/BlurPS.glsl
  include/mmp/sdk/Avatar.hpp
  lib/cmake/MikuMikuPerchSDK/MikuMikuPerchSDKConfig.cmake
  res/idle
  LICENSE
)
for item in "${required[@]}"; do
  [[ -e "$prefix/$item" ]] || die "installed package is missing $item"
done

if ((make_package)); then
  archive="$(cd -- "$(dirname -- "$prefix")" && pwd)/$(basename -- "$prefix")-linux-x86_64.tar.gz"
  printf '\n==> Creating %s\n' "$archive"
  tar -czf "$archive" -C "$(dirname -- "$prefix")" "$(basename -- "$prefix")"
fi

printf '\nDone. Run:\n  %s/MikuMikuPerch\n' "$prefix"
printf '\nThe package includes the public plugin SDK and uses the system Qt 6 runtime.\n'
printf 'Install separately built plugins under %s/plugins/.\n' "$prefix"
