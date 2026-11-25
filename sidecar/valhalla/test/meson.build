project(
    'nav-route-test',
    'cpp',
    default_options: ['cpp_std=c++23', 'buildtype=release'],
)

# libvalhalla from the fork install prefix. Point PKG_CONFIG_PATH at
# sidecar/third_party/prefix/lib/pkgconfig when configuring, e.g.:
#
#   PKG_CONFIG_PATH=$PWD/../../third_party/prefix/lib/pkgconfig \
#     meson setup build && meson compile -C build
#
# libvalhalla is a static archive (libvalhalla.a). Its Libs.private /
# Requires.private are NOT used here on purpose: dependency(..., static: true)
# would also make meson link libstdc++.a etc. statically. Instead the shared
# system libraries that the archive needs are listed explicitly.
valhalla_dep = dependency('libvalhalla')
valhalla_private_deps = [
    dependency('protobuf'),     # generated *.pb.cc (libvalhalla.pc only says protobuf-lite)
    dependency('zlib'),
    dependency('liblz4'),       # skadi / tile decompression
    dependency('libtiff-4'),    # tyr isochrone serializer (pulled in by actor_t)
    dependency('libgeotiff'),
    dependency('threads'),
]

executable(
    'nav-route-test',
    'nav-route-test.cc',
    dependencies: [valhalla_dep, valhalla_private_deps],
    install: false,
)

executable(
    'edge-stats',
    'edge-stats.cc',
    dependencies: [valhalla_dep, valhalla_private_deps],
    install: false,
)
