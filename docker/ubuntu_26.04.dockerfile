# Ubuntu 26.04 with GCC 16
#
# CI builder (DockerHub public image), local build check:
#   podman manifest rm rbrich/xcikit-ubuntu:26.04
#   podman build --platform linux/amd64,linux/arm64 --manifest rbrich/xcikit-ubuntu:26.04 . -f docker/ubuntu_26.04.dockerfile
#   podman run --platform linux/amd64 --rm -v $PWD:/src -w /src -it rbrich/xcikit-ubuntu:26.04
# CMake arguments (for Clion IDE):
#   -DFORCE_COLORS=1
#   -DCONAN_OPTIONS="-o;xcikit/*:system_sdl=True;-o;xcikit/*:system_vulkan=True;-o;xcikit/*:system_freetype=True;-o;xcikit/*:system_harfbuzz=True;-o;xcikit/*:system_benchmark=True;-o;xcikit/*:system_zlib=True;-o;xcikit/*:system_range_v3=True;-o;xcikit/*:with_hyperscan=True"

FROM docker.io/ubuntu:26.04 AS builder

ENV DEBIAN_FRONTEND=noninteractive

RUN echo "dev tools"; apt-get update && apt-get install --no-install-recommends -y \
    gdb ca-certificates curl cmake make ninja-build ccache git openssh-client \
    python3-minimal python3-pip libpython3-stdlib software-properties-common && \
    rm -rf /var/lib/apt/lists/*

RUN echo "xcikit deps"; apt-get update && apt-get install --no-install-recommends -y \
    librange-v3-dev libsdl3-dev glslang-tools libvulkan-dev libfreetype6-dev libharfbuzz-dev \
    libvectorscan-dev libbenchmark-dev && rm -rf /var/lib/apt/lists/*

RUN echo "gcc 16"; add-apt-repository --yes ppa:ubuntu-toolchain-r/test && \
    apt-get update && apt-get install --no-install-recommends -y \
    g++-16 && rm -rf /var/lib/apt/lists/*
RUN update-alternatives --install /usr/local/bin/gcc gcc /usr/bin/gcc-16 160 --slave /usr/local/bin/g++ g++ /usr/bin/g++-16

RUN echo "conan"; pip3 install --no-cache-dir --break-system-packages conan

ENV CMAKE_GENERATOR=Ninja CONAN_CMAKE_GENERATOR=Ninja
COPY docker/conan /tmp/conan
RUN conan config install /tmp/conan && conan profile detect
ENV CONAN_DEFAULT_PROFILE=default_cppstd20

# Preinstall Conan deps
ENV XCIKIT=/tmp/xcikit
COPY build.sh detect_system_deps.py conanfile.py conandata.yml VERSION $XCIKIT/
RUN $XCIKIT/build.sh deps
RUN $XCIKIT/build.sh deps --debug

# Configure ccache
RUN ccache -o max_size=200M

CMD ./build.sh
