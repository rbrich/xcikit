#!/usr/bin/env bash

set -e -o pipefail
cd "$(dirname "$0")"
ROOT_DIR="$PWD"
CSI=$'\x1b['

print_usage()
{
    echo "Usage: ./build.sh [PHASE, ...] [COMPONENT, ...] [PART, ...] [TOOL, ...]"
    echo "                  [-G CMAKE_GENERATOR] [-j JOBS] [-D CMAKE_DEF, ...]"
    echo "                  [--debug|--minsize] [--emscripten] [--unity] [--tidy] [--update]"
    echo
    echo "Where: PHASE = clean | deps | configure | build | test | install | package | graphviz (default: deps..install)"
    echo "       COMPONENT = core | config | vfs | data | script | scene | graphics | text | widgets (default: all)"
    echo "       PART = libs | tools | examples | tests | benchmarks (default: all, 'libs' are implicit)"
    echo "       TOOL = dar | dati | ff | fire | shed | tc (default: all, narrows 'tools')"
    echo
    echo "Group aliases:"
    echo "       only-ff => core tools ff"
    echo "       only-fire => script tools fire"
    echo "       only-shed => widgets tools shed"
    echo
    echo "Other options:"
    echo "      -G CMAKE_GENERATOR      Unix Makefiles | Ninja | ... (default: Ninja if available, Unix Makefiles otherwise)"
    echo "      -j JOBS                 Parallel jobs for build and test phases"
    echo "      -D CMAKE_DEF            Passed to cmake"
    echo "      --debug, --minsize      Sets CMAKE_BUILD_TYPE"
    echo "      --devel                 Install/package headers, CMake config, static libs."
    echo "      --emscripten            Target Emscripten (i.e. wrap with 'emcmake')"
    echo "      --unity                 CMAKE_UNITY_BUILD - batch all source files in each target together"
    echo "      --asan, --lsan, --ubsan, --tsan"
    echo "                              Build with sanitizers (Address, Leak, UB, Thread)"
    echo "      --tidy                  Run clang-tidy on each compiled file"
    echo "      --iwyu                  Run include-what-you-use on each compiled file"
    echo "      --update                Passed to conan - update dependencies"
    echo "      --profile, -pr PROFILE  Conan profile for all builds (excludes --toolchain)"
    echo "      --no-conan-deps         Do not run Conan to install missing deps"
    echo "      --no-system-deps        Do not detect and use system-installed deps"
    echo "      --build-deps            Call ./build_deps.py, useful for CI (cannot be combined with --no-system-deps)"
    echo "      --build-dir             Build directory (default: ./build/<build-config>)"
    echo "      --install-dir           Installation directory (default: ./artifacts/<build-config>)"
    echo "      --toolchain FILE        CMake toolchain, disables Conan (implies --no-conan-deps)"
}

run() { echo "➤➤➤ " "$@"; "$@"; }

header()
{
    if [[ -t 1 ]]; then
        echo "${CSI}1m=== ${1} ===${CSI}0m"
    else
        echo "=== ${1} ==="
    fi
}

absolute_path()
{
    "$PYTHON" -c 'import sys; from pathlib import Path; print(Path(sys.argv[1]).absolute().as_posix())' "$1"
}

resolve_path()
{
    "$PYTHON" -c 'import sys; from pathlib import Path; print(Path(sys.argv[1]).resolve().as_posix())' "$1"
}

check_clean_dirs()
{
    "$PYTHON" - "${ROOT_DIR}" "$@" <<'PY'
import sys
from pathlib import Path

root = Path(sys.argv[1]).resolve()
for directory in map(Path, sys.argv[2:]):
    # Check both the target and the directory entry that rm would unlink.
    parent = directory.parent.resolve()
    if root not in directory.resolve().parents or (parent != root and root not in parent.parents):
        sys.exit(f"Error: Refusing to remove {directory}\n    Not a subdirectory of {root}")
PY
}

setup_ninja()
{
    command -v ninja >/dev/null || return 1
    local NINJA_VERSION
    # e.g. "1.10.0
    NINJA_VERSION=$(ninja --version)
    echo -n "Found ninja ${NINJA_VERSION}"
    # strip last part: "1.10"
    NINJA_VERSION=$(echo "${NINJA_VERSION}" | cut -d. -f'1,2')
    # test major == 1 && minor >= 10 (we require Ninja > 1.10)
    if [[ "${NINJA_VERSION%%.*}" -eq "1" && "${NINJA_VERSION##*.}" -ge "10" ]]; then
        echo " OK"
        return 0
    else
        echo " NOT COMPATIBLE"
        return 1
    fi
}


BUILD_TYPE="Release"
INSTALL_DEVEL=0
GENERATOR=
EMSCRIPTEN=0
SYSTEM_DEPS=1
BUILD_DEPS=0
JOBS_ARGS=()
CONAN_DEPS=1
CONAN_GRAPH=0
CMAKE_ARGS=(-D"CMAKE_POSITION_INDEPENDENT_CODE=ON")
CONAN_ARGS=()
CONAN_PROFILE=
CMAKE_TOOLCHAIN=
DETECT_ARGS=()

phase_default=yes
phase_only_clean=yes
component_default=yes
part_default=yes
tool_default=yes

phase()
{
    local PHASE="phase_$1"
    test -n "${!PHASE}" -o \( -n "${phase_default}" -a "$1" != "clean" -a "$1" != "package" -a "$1" != "graphviz" \)
}

enable_phase()      { phase_default=; eval "phase_$1=yes"; [[ "$1" == clean ]] || phase_only_clean=; }
enable_component()  { component_default=; eval "component_$1=yes"; }
enable_part()       { part_default=; eval "part_$1=yes"; }
enable_tool()       { tool_default=; eval "tool_$1=yes"; }

# parse args...
while [[ $# -gt 0 ]] ; do
    case "$1" in
        clean | deps | configure | build | test | install | package | graphviz )
            enable_phase "$1"
            shift 1 ;;
        core | config | vfs | data | script | scene | graphics | text | widgets )
            enable_component "$1"
            shift 1 ;;
        libs | tools | examples | tests | benchmarks )
            enable_part "$1"
            shift 1 ;;
        dar | dati | ff | fire | shed | tc )
            enable_tool "$1"
            shift 1 ;;
        only-ff )
            enable_component 'core'
            enable_part 'tools'
            enable_tool 'ff'
            shift 1 ;;
        only-fire )
            enable_component 'script'
            enable_part 'tools'
            enable_tool 'fire'
            shift 1 ;;
        only-shed )
            enable_component 'widgets'
            enable_part 'tools'
            enable_tool 'shed'
            shift 1 ;;
        -G )
            GENERATOR="$2"
            shift 2 ;;
        -j )
            JOBS_ARGS+=(-j "$2")
            shift 2 ;;
        -D )
            CMAKE_ARGS+=(-D "$2")
            shift 2 ;;
        -D* )
            CMAKE_ARGS+=("$1")
            shift 1 ;;
        --debug )
            BUILD_TYPE="Debug"
            shift 1 ;;
        --minsize )
            BUILD_TYPE="MinSizeRel"
            shift 1 ;;
        --devel )
            INSTALL_DEVEL=1
            shift 1 ;;
        --emscripten )
            EMSCRIPTEN=1
            shift 1 ;;
        --unity )
            # Batch all source files in each target together. This is best to be
            # sure a unity build works. It might not be best for speed or memory
            # consumption, but seems not worse then smaller batches in my tests.
            CMAKE_ARGS+=(-D'CMAKE_UNITY_BUILD=1' -D'CMAKE_UNITY_BUILD_BATCH_SIZE=0')
            shift 1 ;;
        --asan )
            CMAKE_ARGS+=(-D'BUILD_WITH_ASAN=1')
            shift 1 ;;
        --lsan )
            CMAKE_ARGS+=(-D'BUILD_WITH_LSAN=1')
            shift 1 ;;
        --ubsan )
            CMAKE_ARGS+=(-D'BUILD_WITH_UBSAN=1')
            shift 1 ;;
        --tsan )
            CMAKE_ARGS+=(-D'BUILD_WITH_TSAN=1')
            shift 1 ;;
        --tidy )
            CMAKE_ARGS+=(-D'ENABLE_TIDY=1')
            shift 1 ;;
        --iwyu )
            CMAKE_ARGS+=(-D'ENABLE_IWYU=1')
            shift 1 ;;
        --update )
            CONAN_ARGS+=('--update')
            shift 1 ;;
        --no-system-deps )
            SYSTEM_DEPS=0
            shift 1 ;;
        --no-conan-deps )
            CONAN_DEPS=0
            shift 1 ;;
        --build-deps )
            BUILD_DEPS=1
            shift 1 ;;
        --build-dir )
            BUILD_DIR="$2"
            shift 2 ;;
        --install-dir )
            INSTALL_DIR="$2"
            shift 2 ;;
        -pr | --profile )
            CONAN_PROFILE="$2"
            shift 2 ;;
        --graph )
            CONAN_GRAPH=1
            shift 1 ;;
        --toolchain )
            CMAKE_TOOLCHAIN="$2"
            shift 2 ;;
        -h | --help )
            print_usage
            exit 0 ;;
        * )
            printf 'Error: Unknown option: %s\n\n' "$1" >&2
            print_usage
            exit 1 ;;
    esac
done

if [[ -n "${CONAN_PROFILE}" && -n "${CMAKE_TOOLCHAIN}" ]]; then
    echo "Error: Use either (Conan) --profile or (CMake) --toolchain, not both" >&2
    exit 1
fi

if [[ -z "$PYTHON" ]] ; then
    for name in python3 python; do
        if command -v $name >/dev/null && $name -c '' 2>/dev/null; then PYTHON=$name; break; fi
    done
    if [[ -z "$PYTHON" ]] ; then
        echo "Error: Python not found. Set env PYTHON or add 'python' / 'python3' to PATH." >&2
        exit 1
    fi
fi

TOOLCHAIN_NAME=
BUILD_DEPS_ARGS=()
if [[ -n "${CMAKE_TOOLCHAIN}" ]]; then
    CONAN_DEPS=0
    CMAKE_TOOLCHAIN=$(resolve_path "${CMAKE_TOOLCHAIN}")
    BUILD_DEPS_ARGS=(--toolchain "${CMAKE_TOOLCHAIN}")
else
    CONAN_PROFILE=${CONAN_PROFILE:-${CONAN_DEFAULT_PROFILE:-}}
fi
if [[ -n "${CONAN_PROFILE}" ]]; then
    BUILD_DEPS_ARGS=(--profile "${CONAN_PROFILE}")
fi
if [[ ${#BUILD_DEPS_ARGS[@]} -gt 0 ]]; then
    TOOLCHAIN_NAME=$("$PYTHON" "$ROOT_DIR/build_deps.py" --print-toolchain-name "${BUILD_DEPS_ARGS[@]}")
    DETECT_ARGS+=(--toolchain-name "${TOOLCHAIN_NAME}")
fi

PLATFORM="$(uname)"
ARCH="$(uname -m)"
if [[ "${EMSCRIPTEN}" -eq 1 ]] ; then
    PLATFORM="emscripten"
    ARCH="wasm"
    SYSTEM_DEPS=0
elif [[ ${PLATFORM} = "Darwin" ]] ; then
    PLATFORM="macos"
    if [[ -n "$MACOSX_DEPLOYMENT_TARGET" ]]; then
        PLATFORM="${PLATFORM}-${MACOSX_DEPLOYMENT_TARGET}"
        CONAN_ARGS+=(-s "os.version=${MACOSX_DEPLOYMENT_TARGET}")
    fi
elif [[ ${PLATFORM} = "Linux" ]] ; then
    PLATFORM="linux"
elif [[ ${PLATFORM} = MINGW* ]] ; then
    PLATFORM="windows"
fi

VERSION=$(cat "${ROOT_DIR}/VERSION")$(git rev-parse --short HEAD 2>/dev/null | sed 's/^/+/' ; :)
BUILD_CONFIG="${PLATFORM}-$(echo ${BUILD_TYPE} | tr '[:upper:]' '[:lower:]')"
BUILD_CONFIG+="${TOOLCHAIN_NAME:+-$TOOLCHAIN_NAME}"
[[ -z "${GENERATOR}" ]] && setup_ninja && GENERATOR="Ninja"
[[ -n "${GENERATOR}" ]] && CMAKE_ARGS+=(-G "${GENERATOR}")
BUILD_DIR=$(absolute_path "${BUILD_DIR:-build/${BUILD_CONFIG}}")
INSTALL_DIR=$(absolute_path "${INSTALL_DIR:-artifacts/${BUILD_CONFIG}}")
PACKAGE_NAME="xcikit-${VERSION}-${PLATFORM}-${ARCH}"
[[ ${BUILD_TYPE} != "Release" ]] && PACKAGE_NAME="${PACKAGE_NAME}-${BUILD_TYPE}"

CONAN_ARGS+=("-pr:a=${CONAN_PROFILE:-default}")

# Conan normally translates the selected options to CMake definitions.
CMAKE_SELECTION_ARGS=()
set_build_option()
{
    local option="$1" cmake_option="$2" enabled="$3"
    if [[ "${CONAN_DEPS}" -eq 1 ]]; then
        CONAN_ARGS+=(-o "xcikit/*:${option}=${enabled}")
    else
        cmake_option=$(echo "$cmake_option" | tr '[:lower:]' '[:upper:]')
        CMAKE_SELECTION_ARGS+=("-D${cmake_option}=${enabled}")
    fi
}

COMPONENTS=(config vfs data script scene graphics text widgets)
for name in "${COMPONENTS[@]}"; do
    component_var="component_$name"
    if [[ -z "$component_default" && -z "${!component_var}" ]]; then
        set_build_option "$name" "XCI_$name" False
    else
        if [[ -z "$component_default" || "${CONAN_DEPS}" -eq 0 ]]; then
            set_build_option "$name" "XCI_$name" True
        fi
        DETECT_ARGS+=("$name")
    fi
done

PARTS=(tools examples tests benchmarks)
for name in "${PARTS[@]}"; do
    part_var="part_$name"
    if [[ -z "$part_default" && -z "${!part_var}" ]]; then
        set_build_option "$name" "BUILD_$name" False
    else
        set_build_option "$name" "BUILD_$name" True
        DETECT_ARGS+=("$name")
    fi
done

TOOLS=(dar dati ff fire shed tc)
for name in "${TOOLS[@]}"; do
    tool_var="tool_$name"
    if [[ -z "$tool_default" && -z "${!tool_var}" ]]; then
        set_build_option "${name}_tool" "BUILD_${name}_TOOL" False
    else
        set_build_option "${name}_tool" "BUILD_${name}_TOOL" True
        if [[ -z "$tool_default" ]]; then
            DETECT_ARGS+=("${name}_tool")
        fi
    fi
done

# Let find_package(Hyperscan REQUIRED) check an explicit ff request.
if [[ -n "${tool_ff}" ]]; then
    CMAKE_SELECTION_ARGS+=(-DBUILD_FF_TOOL=ON -DXCI_WITH_HYPERSCAN=ON)
fi

# Explicit -D arguments take precedence over the selection.
CMAKE_ARGS=("${CMAKE_SELECTION_ARGS[@]}" "${CMAKE_ARGS[@]}")
CMAKE_ARGS+=(-D"XCI_INSTALL_DEVEL=${INSTALL_DEVEL}")

# Ninja: force compiler colors, if the output goes to terminal
if [[ -t 1 && "${GENERATOR}" = "Ninja" ]]; then
    CMAKE_ARGS+=(-D'FORCE_COLORS=1')
fi

export XCI_CMAKE_COLORS=1

header "Settings"
echo "CONAN_ARGS:   ${CONAN_ARGS[*]}"
echo "CMAKE_ARGS:   ${CMAKE_ARGS[*]}"
echo "BUILD_CONFIG: ${BUILD_CONFIG}"
echo "BUILD_DIR:    ${BUILD_DIR}"
echo "INSTALL_DIR:  ${INSTALL_DIR}"
phase package && echo "PACKAGE_NAME: ${PACKAGE_NAME}"
echo "PYTHON:       ${PYTHON}"
echo

if phase clean; then
    header "Clean Previous Build"
    check_clean_dirs "${BUILD_DIR}" "${INSTALL_DIR}"
    rm -vrf "${BUILD_DIR}"
    rm -vrf "${INSTALL_DIR}"
fi

if [[ -n "${phase_default}" || -z "${phase_only_clean}" ]]; then
    mkdir -p "${BUILD_DIR}"
fi

prepare_toolchain()
{
    # Reuse the profile toolchain if detection already generated it in this run.
    if [[ -n "${CONAN_PROFILE}" && -z "${CMAKE_TOOLCHAIN}" ]]; then
        run conan install "${ROOT_DIR}/conan-toolchain.py" -pr:a="${CONAN_PROFILE}" \
            -s "build_type=${BUILD_TYPE}" -of "${BUILD_DIR}/toolchain"
        CMAKE_TOOLCHAIN="${BUILD_DIR}/toolchain/conan_toolchain.cmake"
    fi
}

if phase deps; then
    header "Dependencies"
    if [[ "${BUILD_DEPS}" -eq 1 ]]; then
        "${PYTHON}" "${ROOT_DIR}/build_deps.py" "${BUILD_DEPS_ARGS[@]}"
    fi
    if [[ "${SYSTEM_DEPS}" -eq 1 && ( ! -f "${BUILD_DIR}/system_deps.txt" || "${BUILD_DEPS}" -eq 1 ) ]]; then
        echo 'Checking for preinstalled dependencies...'
        prepare_toolchain
        if [[ -n "${CMAKE_TOOLCHAIN}" ]]; then
            DETECT_ARGS+=(--toolchain "${CMAKE_TOOLCHAIN}")
        fi
        run "${PYTHON}" "${ROOT_DIR}/detect_system_deps.py" --build-type "${BUILD_TYPE}" "${DETECT_ARGS[@]}" \
            | tee "${BUILD_DIR}/system_deps.txt.tmp"
        mv "${BUILD_DIR}/system_deps.txt.tmp" "${BUILD_DIR}/system_deps.txt"
    fi
    (
        run cd "${BUILD_DIR}"

        if [[ "${SYSTEM_DEPS}" -eq 1 ]]; then
            # shellcheck disable=SC2207
            CONAN_ARGS+=($(tail -n1 'system_deps.txt'))
        fi

        if [[ "${CONAN_DEPS}" -eq 1 ]]; then
            export XCI_BUILD_DIR="${BUILD_DIR}"
            if [[ "${CONAN_GRAPH}" -eq 1 ]]; then
                run conan graph info "${ROOT_DIR}" --build missing -s "build_type=${BUILD_TYPE}" "${CONAN_ARGS[@]}" \
                    > 'conan_graph.txt'
            fi
            run conan install "${ROOT_DIR}" \
                --build missing \
                -s "build_type=${BUILD_TYPE}" \
                -c tools.cmake.cmake_layout:build_folder_vars="['settings.os', 'settings.os.version', 'settings.build_type']" \
                "${CONAN_ARGS[@]}"
        fi
    )
    echo
fi

if phase configure; then
    header "Configure"
    (
        WRAPPER=
        [[ "$EMSCRIPTEN" -eq 1 ]] && WRAPPER=emcmake
        run cd "${BUILD_DIR}"
        if [[ "${SYSTEM_DEPS}" -eq 1 && -f 'system_deps.txt' ]]; then
            # Only the flags before the final CMAKE_PREFIX_PATH are space-separated.
            deps_line=$(tail -n2 'system_deps.txt' | head -n1)
            read -r -a deps_flags <<< "${deps_line%%-DCMAKE_PREFIX_PATH=*}"
            CMAKE_ARGS+=("${deps_flags[@]}" "-DCMAKE_PREFIX_PATH=${deps_line#*-DCMAKE_PREFIX_PATH=}")
        fi
        if [[ "$CONAN_DEPS" -eq 1 ]]; then
            CMAKE_TOOLCHAIN="${BUILD_DIR}/generators/conan_toolchain.cmake"
        else
            prepare_toolchain
        fi
        run ${WRAPPER} cmake "${ROOT_DIR}" \
            -D'CMAKE_INSTALL_MESSAGE=LAZY' \
            "${CMAKE_ARGS[@]}" \
            -DCMAKE_TOOLCHAIN_FILE="${CMAKE_TOOLCHAIN}" \
            -D"CMAKE_BUILD_TYPE=${BUILD_TYPE}" \
            -D"CMAKE_INSTALL_PREFIX=${INSTALL_DIR}" \
            -D'CMAKE_EXPORT_COMPILE_COMMANDS=ON'
    )
    echo
fi

# Enable colored Ninja status, if the output goes to terminal (only for build step)
if [[ -t 1 && "${GENERATOR}" = "Ninja" ]]; then
    export NINJA_STATUS="${CSI}1m[${CSI}32m%p ${CSI}0;32m%f${CSI}0m/${CSI}32m%t ${CSI}36m%es${CSI}0m ${CSI}1m]${CSI}0m "
fi

if phase build; then
    header "Build"
    WRAPPER=
    [[ "$EMSCRIPTEN" -eq 1 ]] && WRAPPER=emmake
    run ${WRAPPER} cmake --build "${BUILD_DIR}" --config "${BUILD_TYPE}" "${JOBS_ARGS[@]}"
    [[ "${GENERATOR}" = "Ninja" ]] && ninja -C "${BUILD_DIR}" -t cleandead
    echo
fi

[[ "${GENERATOR}" = "Ninja" ]] && export -n NINJA_STATUS

if phase test; then
    header "Test"
    (
        run cd "${BUILD_DIR}" && \
        run ctest --progress --output-on-failure --build-config "${BUILD_TYPE}" "${JOBS_ARGS[@]}"
    )
    echo
fi

if phase install; then
    header "Install"
    run cmake --install "${BUILD_DIR}" --config "${BUILD_TYPE}"
    echo
fi

if phase package; then
    header "Package"
    mkdir -p "${INSTALL_DIR}"
    (
        run cd "${BUILD_DIR}" && \
        run cpack -G "TGZ;ZIP" -D "CPACK_PACKAGE_FILE_NAME=${PACKAGE_NAME}" -C "${BUILD_TYPE}" && \
        run mv -v "${BUILD_DIR}/${PACKAGE_NAME}"* "${INSTALL_DIR}"
    )
    echo
fi

if phase graphviz; then
    header "Graphviz"
    (
        cd "${BUILD_DIR}"
        cmake --graphviz=deps.dot "${ROOT_DIR}"
        echo
        echo '# Dependency graph:'
        sed -nE 's#.*// (.*xci-.*)#\1#p' deps.dot
        echo
        echo '# SVG export:'
        dot -T svg -o deps.svg deps.dot
        resolve_path deps.svg
    )
    echo
fi

header "Done"
