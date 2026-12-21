#!/usr/bin/env python3
import sys
import yaml
import tempfile
import textwrap
from pathlib import Path
from shlex import join
from shutil import which
from subprocess import run

script_dir = Path(__file__).parent


def debug(_msg):
    pass


def parse_args():
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument('option', type=str, nargs='*',
                    help="Project option from conanfile.py that are set to True.")
    ap.add_argument("-v", "--verbose", action="store_true",
                    help="Print generated CMakeLists.txt, cmake command-line and full output.")
    ap.add_argument("--toolchain-name", help="Use upstream packages built for this toolchain.")
    ap.add_argument("--toolchain", type=Path, help="CMake toolchain file for dependency detection.")
    ap.add_argument("--build-type", help="CMake build type for dependency detection.")
    args = ap.parse_args()
    if args.verbose:
        global debug
        debug = lambda msg: print(msg)
    return args


def add_required_components(options):
    result = set(options)
    if 'widgets' in result:
        result.add('text')
    if 'text' in result:
        result.add('graphics')
    if 'script' in result:
        result.add('data')
    if 'script' in result or 'graphics' in result:
        result.add('vfs')
    if 'tools' in result and not any(name.endswith('_tool') for name in result):
        if 'widgets' in result:
            result.add('shed_tool')
        if 'script' in result:
            result.add('fire_tool')
        if 'data' in result:
            result.add('dati_tool')
        result |= {'ff_tool', 'tc_tool'}
    return result


def requirements():
    with open(script_dir.joinpath('conandata.yml'), newline='') as conandata:
        return yaml.safe_load(conandata)['requirements']


def filtered_requirements(options: set):
    for name, info in requirements().items():
        if 'prereq' not in info or set(info['prereq']).intersection(options):
            yield name, info


def detect_deps(reqs, built_deps, toolchain=None, build_type=None):
    cmake_name_to_sysopt = {}
    items = []
    for name, info in reqs:
        cmake_find = info['cmake']
        sysopt = f"system_{name}" if 'conan' in info else f"with_{name}"
        if isinstance(cmake_find, list):
            for cf in cmake_find:
                cmake_name_to_sysopt[cf.split('/')[0]] = sysopt
                items.append(cf)
        else:
            cmake_name_to_sysopt[cmake_find.split('/')[0]] = sysopt
            items.append(cmake_find)

    items = ';'.join(items)
    with tempfile.TemporaryDirectory() as tmp_dir:
        # Convert the path to posix (forward slashes) even on Windows.
        # Paths with backslashes are not supported by CMake.
        custom_modules = '"' + str(script_dir.joinpath('cmake').as_posix()) + '"'
        cml = textwrap.dedent("""
                    cmake_minimum_required(VERSION 3.16)
                    project(SystemPackageFinder CXX)
                    list(APPEND CMAKE_MODULE_PATH """ + custom_modules + """)
                    foreach (ITEM IN LISTS DEPS)
                        string(REPLACE "/" ";" ITEM ${ITEM})
                        list(GET ITEM 0 NAME)
                        list(GET ITEM 1 VERSION)
                        message(STATUS "Find ${NAME} ${VERSION}")
                        find_package(${NAME} ${VERSION})
                        if (${NAME}_FOUND)
                            message(NOTICE "FOUND ${NAME} ${${NAME}_VERSION}")
                        endif()
                    endforeach()
                """)
        debug(cml)
        with open(tmp_dir + "/CMakeLists.txt", 'w') as f:
            f.write(cml)
        # Prefer ninja if available. Needed to allow choice, otherwise `make` installation
        # would be required on unixes, as it's the default in cmake.
        cmd = ["cmake", ".", f"-DDEPS={items}", f"-DCMAKE_PREFIX_PATH={';'.join(built_deps)}"]
        if which("ninja"):
            cmd += ["-G", "Ninja"]
        if build_type:
            cmd.append(f"-DCMAKE_BUILD_TYPE={build_type}")
        if toolchain:
            cmd.append(f"-DCMAKE_TOOLCHAIN_FILE={toolchain.resolve().as_posix()}")
        debug(join(cmd))
        p = run(cmd, capture_output=True, encoding='UTF-8', cwd=tmp_dir)
        debug(p.stdout)
        debug(p.stderr)
        if p.returncode != 0:
            print(f'Failed: {p.returncode}', file=sys.stderr)
            print(p.stdout)
            print(p.stderr)
            sys.exit(1)
        found = set()
        for line in p.stderr.splitlines():
            if line.startswith('FOUND '):
                _, name, version = line.split(' ')
                print(f"Found: {name} {version}")
                found.add(cmake_name_to_sysopt[name])
        return tuple(found)


def main():
    args = parse_args()
    options = add_required_components(args.option)
    reqs = tuple(filtered_requirements(options))
    built_deps_dir = script_dir / '.deps' / (f"{sys.platform}-{args.toolchain_name}"
                                             if args.toolchain_name else sys.platform)
    if built_deps_dir.is_dir():
        built_deps = [str(d) for d in built_deps_dir.glob("[!.]*/p") if d.is_symlink()]
    else:
        built_deps = []
    deps = detect_deps(reqs, built_deps, args.toolchain, args.build_type)
    cmake_args = [f'-DXCI_{o.upper()}=ON' for o in deps if o.startswith('with_')] + \
                 [f"-DCMAKE_PREFIX_PATH={';'.join(built_deps)}"]
    print(' '.join(cmake_args))
    print(' '.join(f'-o xcikit/*:{o}=True' for o in deps))


if __name__ == '__main__':
    main()
