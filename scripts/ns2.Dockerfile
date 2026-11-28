# syntax=docker/dockerfile:1
FROM devkitpro/devkita64:20260219@sha256:1fc388c3a0d34bd2045a6dadcb1020e069d5f876a187fd705de14b4440c00282

ADD --checksum=sha256:5801b39badad7aa0444af3249dc43f84679c4ac61e9da9dcc9abffaad5b35d81 https://github.com/ouncebrew/libounce/releases/download/20261127/libounce-20261127-1-any.pkg.tar.zst /tmp/libounce.pkg.tar.zst
ADD --checksum=sha256:c2ee3f72e5d30e745eff5b82efdaeac1ffdcfd590a1cf63bac9ecc6f9507654a https://github.com/ouncebrew/ouncevk/releases/download/20261123.1/ouncevk-20261123.1-1-any.pkg.tar.zst /tmp/ouncevk.pkg.tar.zst
ADD --checksum=sha256:8ebaed6cd88b207642907a61c31cb79268cd61a0742340f41eb3f24054c68e89 https://github.com/ouncebrew/kaihen/releases/download/20261127.1/libkaihen-20261127.1-1-any.pkg.tar.zst /tmp/libkaihen.pkg.tar.zst
ADD --checksum=sha256:2c34071f56ecf39d16233294d3739cf43f981fd39080f2fd9dccb782101191ce https://github.com/KhronosGroup/glslang/releases/download/16.6.0/glslang-16.6.0-linux-x86_64-release.tar.gz /tmp/glslang.tar.gz
COPY install-build-deps.sh /tmp/install-build-deps.sh

RUN bsdtar -xf /tmp/libounce.pkg.tar.zst -C / opt/devkitpro && \
    bsdtar -xf /tmp/ouncevk.pkg.tar.zst -C / opt/devkitpro && \
    bsdtar -xf /tmp/libkaihen.pkg.tar.zst -C / \
        opt/devkitpro/portlibs/switch2/include/kaihen.h \
        opt/devkitpro/portlibs/switch2/include/kaihen/protocol.h && \
    tar -xzf /tmp/glslang.tar.gz -C /usr/local bin/glslang bin/glslangValidator && \
    . /opt/devkitpro/switch2vars.sh && \
    bash /tmp/install-build-deps.sh /opt/kaibench-deps \
        -DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/libounce/cmake/Switch2.cmake \
        -DZSTD_MULTITHREAD_SUPPORT=OFF && \
    rm /tmp/libounce.pkg.tar.zst /tmp/ouncevk.pkg.tar.zst /tmp/libkaihen.pkg.tar.zst \
        /tmp/glslang.tar.gz /tmp/install-build-deps.sh

ENV PATH="/opt/kaibench-deps/bin:${PATH}" \
    CMAKE_PREFIX_PATH="/opt/kaibench-deps"
