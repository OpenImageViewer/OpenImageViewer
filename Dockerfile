FROM alpine:latest

RUN apk add --no-cache \
    g++ \
    cmake \
    ninja \
    7zip \
    git \
    make \
    pkgconf \
    wayland-dev \
    wayland-protocols \
    mesa \
    mesa-dev \
    mesa-egl \
    mesa-gl \
    libx11-dev \
    vulkan-loader-dev \
    vulkan-headers \
    glslang \
    shaderc \
    xorgproto \
    pango-dev \
    fontconfig-dev \
    libxkbcommon-dev \
    dbus-dev \
    elfutils-dev \
    gtk+3.0 \
    gtk+3.0-dev
