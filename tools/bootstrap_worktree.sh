#!/usr/bin/env bash
set -euo pipefail

BUILD_DIR="build-ninja"
BUILD_TYPE="Release"
BUILD_CORE=0
CONFIGURE_ONLY=0
CLEAN=0
JOBS="${TME_BUILD_JOBS:-4}"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --build-dir) BUILD_DIR="$2"; shift 2 ;;
    --build-type) BUILD_TYPE="$2"; shift 2 ;;
    --build-core) BUILD_CORE=1; shift ;;
    --configure-only) CONFIGURE_ONLY=1; shift ;;
    --clean) CLEAN=1; shift ;;
    --jobs|-j) JOBS="$2"; shift 2 ;;
    *) echo "Unknown option: $1" >&2; exit 2 ;;
  esac
done

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
if [[ "$BUILD_DIR" = /* ]]; then
  BUILD_PATH="$BUILD_DIR"
else
  BUILD_PATH="$REPO_ROOT/$BUILD_DIR"
fi

if [[ "$CLEAN" -eq 1 && -d "$BUILD_PATH" ]]; then
  if [[ "$BUILD_PATH" == "$REPO_ROOT" || "$BUILD_PATH" == "/" ]]; then
    echo "Refusing to clean unsafe BUILD_PATH: $BUILD_PATH" >&2
    exit 1
  fi
  rm -rf "$BUILD_PATH"
fi

MAIN_REPO_ROOT="$REPO_ROOT"
if COMMON_DIR="$(git -C "$REPO_ROOT" rev-parse --git-common-dir 2>/dev/null)"; then
  if [[ "$COMMON_DIR" != /* ]]; then
    COMMON_DIR="$(cd "$REPO_ROOT/$COMMON_DIR" && pwd)"
  fi
  if [[ "$(basename "$COMMON_DIR")" == ".git" ]]; then
    MAIN_REPO_ROOT="$(dirname "$COMMON_DIR")"
  fi
fi

# 3-step RME_REF_DIR resolver
if [[ -z "${RME_REF_DIR:-}" || ! -d "${RME_REF_DIR:-}" ]]; then
  if [[ -d "$REPO_ROOT/../remeres-map-editor-redux" ]]; then
    export RME_REF_DIR="$(cd "$REPO_ROOT/../remeres-map-editor-redux" && pwd)"
  elif [[ -d "$MAIN_REPO_ROOT/../remeres-map-editor-redux" ]]; then
    export RME_REF_DIR="$(cd "$MAIN_REPO_ROOT/../remeres-map-editor-redux" && pwd)"
  fi
fi

if [[ -z "${VCPKG_ROOT:-}" ]]; then
  for cand in "$HOME/vcpkg" "/opt/vcpkg"; do
    if [[ -f "$cand/.vcpkg-root" ]]; then
      VCPKG_ROOT="$cand"
      break
    fi
  done
fi
if [[ -z "${VCPKG_ROOT:-}" || ! -f "$VCPKG_ROOT/.vcpkg-root" ]]; then
  echo "ERROR: vcpkg not found. Set VCPKG_ROOT." >&2
  exit 1
fi

export VCPKG_DEFAULT_BINARY_CACHE="${VCPKG_DEFAULT_BINARY_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/vcpkg/archives}"
mkdir -p "$VCPKG_DEFAULT_BINARY_CACHE"

export CCACHE_DIR="${CCACHE_DIR:-${XDG_CACHE_HOME:-$HOME/.cache}/tme-ccache}"
mkdir -p "$CCACHE_DIR"

CMAKE_EXTRA=()
if command -v ccache >/dev/null 2>&1; then
  export CCACHE_BASEDIR="$(dirname "$REPO_ROOT")"
  export CCACHE_NOHASHDIR=1
  export CCACHE_DEPEND=1
  export CCACHE_SLOPPINESS="pch_defines,time_macros,include_file_mtime,include_file_ctime"
  export CCACHE_COMPILERCHECK=content
  CMAKE_EXTRA+=("-DCMAKE_CXX_COMPILER_LAUNCHER=ccache" "-DCMAKE_C_COMPILER_LAUNCHER=ccache")
fi

SHARED_IMGUI="${XDG_CACHE_HOME:-$HOME/.cache}/tme-imgui-src"
if [[ -n "${FETCHCONTENT_SOURCE_DIR_IMGUI:-}" && -f "$FETCHCONTENT_SOURCE_DIR_IMGUI/imgui.h" ]]; then
  CMAKE_EXTRA+=("-DFETCHCONTENT_SOURCE_DIR_IMGUI=$FETCHCONTENT_SOURCE_DIR_IMGUI")
elif [[ -f "$SHARED_IMGUI/imgui.h" ]]; then
  CMAKE_EXTRA+=("-DFETCHCONTENT_SOURCE_DIR_IMGUI=$SHARED_IMGUI")
elif [[ -f "$MAIN_REPO_ROOT/build-ninja/_deps/imgui-src/imgui.h" ]]; then
  mkdir -p "$SHARED_IMGUI"
  cp -r "$MAIN_REPO_ROOT/build-ninja/_deps/imgui-src/." "$SHARED_IMGUI/"
  CMAKE_EXTRA+=("-DFETCHCONTENT_SOURCE_DIR_IMGUI=$SHARED_IMGUI")
fi

mkdir -p "$BUILD_PATH"
CCACHE_DISABLE=1 cmake -G Ninja \
  -S "$REPO_ROOT/ImguiMapEditor" \
  -B "$BUILD_PATH" \
  -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DTME_BUILD_BENCHMARKS=OFF \
  -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
  "${CMAKE_EXTRA[@]}"

if [[ -f "$BUILD_PATH/compile_commands.json" ]]; then
  cp "$BUILD_PATH/compile_commands.json" "$REPO_ROOT/compile_commands.json"
fi

if [[ "$BUILD_CORE" -eq 1 && "$CONFIGURE_ONLY" -eq 0 ]]; then
  cmake --build "$BUILD_PATH" --target TibiaMapEditorCore --parallel "$JOBS"
  if [[ -f "$BUILD_PATH/compile_commands.json" ]]; then
    cp "$BUILD_PATH/compile_commands.json" "$REPO_ROOT/compile_commands.json"
  fi
  if command -v ccache >/dev/null 2>&1; then
    ccache --show-stats
  fi
fi

echo "Bootstrap complete: $BUILD_PATH"
