# Dummy conanfile used to consume --profile and output CMake and Meson toolchains

from conan import ConanFile
from conan.tools.cmake import CMakeToolchain


class Toolchain(ConanFile):
    settings = "os", "arch", "compiler", "build_type"

    def generate(self):
        tc = CMakeToolchain(self, generator="Ninja")
        tc.user_presets_path = False
        tc.generate()
