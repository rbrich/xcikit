# Ubuntu 26.04 with GCC 16, Clang 22
#
# CI builder (DockerHub public image), local build check:
#
#   podman manifest rm rbrich/xcikit-ubuntu:26.04-gcc16
#   podman build --platform linux/amd64 --build-arg TOOLCHAIN=gcc16 --manifest rbrich/xcikit-ubuntu:26.04-gcc16 . -f docker/ubuntu_26.04.dockerfile
#   podman run --platform linux/amd64 --rm -v $PWD:/src -w /src -it rbrich/xcikit-ubuntu:26.04-gcc16
#
#   podman manifest rm rbrich/xcikit-ubuntu:26.04-clang22
#   podman build --platform linux/amd64,linux/arm64 --build-arg TOOLCHAIN=clang22 --manifest rbrich/xcikit-ubuntu:26.04-clang22 . -f docker/ubuntu_26.04.dockerfile
#   podman run --platform linux/amd64 --rm -v $PWD:/src -w /src -it rbrich/xcikit-ubuntu:26.04-clang22
#
# CMake arguments (for Clion IDE):
#   -DFORCE_COLORS=1
#   -DCONAN_OPTIONS="-o;xcikit/*:system_sdl=True;-o;xcikit/*:system_vulkan=True;-o;xcikit/*:system_freetype=True;-o;xcikit/*:system_harfbuzz=True;-o;xcikit/*:system_benchmark=True;-o;xcikit/*:system_zlib=True;-o;xcikit/*:system_range_v3=True;-o;xcikit/*:with_hyperscan=True"

FROM docker.io/ubuntu:26.04 AS builder
ENV DEBIAN_FRONTEND=noninteractive

ARG TOOLCHAIN=default

RUN echo "dev tools"; apt-get update && apt-get install --no-install-recommends -y \
    gdb ca-certificates curl cmake make ninja-build ccache git openssh-client \
    python3-minimal python3-pip libpython3-stdlib && \
    rm -rf /var/lib/apt/lists/*

RUN echo "xcikit deps"; apt-get update && apt-get install --no-install-recommends -y \
    librange-v3-dev libsdl3-dev glslang-tools libvulkan-dev libfreetype6-dev libharfbuzz-dev \
    libvectorscan-dev && rm -rf /var/lib/apt/lists/*

RUN echo "$TOOLCHAIN"; set -eu; \
    apt-get update ; \
    if [ "$TOOLCHAIN" = "gcc16" ]; then \
        apt-get install --no-install-recommends -y software-properties-common ; \
        add-apt-repository --yes ppa:ubuntu-toolchain-r/test ; \
        apt-get update ; \
        apt-get install --no-install-recommends -y g++-16 ; \
        update-alternatives --install /usr/local/bin/gcc gcc /usr/bin/gcc-16 200  \
                            --slave /usr/local/bin/g++ g++ /usr/bin/g++-16 ; \
    elif [ "$TOOLCHAIN" = "clang22" ]; then \
        apt-get install --no-install-recommends -y clang-22 clang-tidy-22 libc++-22-dev libc++abi-22-dev libunwind-22-dev ; \
        update-alternatives --install /usr/local/bin/clang clang /usr/bin/clang-22 200  \
                            --slave /usr/local/bin/clang++ clang++ /usr/bin/clang++-22  \
                            --slave /usr/local/bin/clang-tidy clang-tidy /usr/bin/clang-tidy-22 ; \
    else \
        echo "Unsupported TOOLCHAIN: $TOOLCHAIN" >&2; exit 1; \
    fi; \
    rm -rf /var/lib/apt/lists/*
ENV CONAN_DEFAULT_PROFILE=$TOOLCHAIN

RUN echo "conan"; pip3 install --no-cache-dir --break-system-packages conan

ENV CMAKE_GENERATOR=Ninja CONAN_CMAKE_GENERATOR=Ninja
COPY docker/conan /tmp/conan
RUN conan config install /tmp/conan && conan profile detect

# Preinstall Conan deps
ENV XCIKIT=/tmp/xcikit
COPY build.sh build_deps.py conan-toolchain.py detect_system_deps.py conanfile.py conandata.yml VERSION $XCIKIT/
RUN $XCIKIT/build.sh deps
RUN $XCIKIT/build.sh deps --debug

# Configure ccache
RUN ccache -o max_size=200M

CMD ./build.sh
