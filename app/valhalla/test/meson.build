project(
    'nav_route_test',
    'cpp',
    default_options: ['cpp_std=c++23', 'buildtype=release'],
)

# libvalhalla from the fork install prefix. Point PKG_CONFIG_PATH at
# nav/third_party/prefix/lib/pkgconfig when configuring, e.g.:
#
#   PKG_CONFIG_PATH=$PWD/../../third_party/prefix/lib/pkgconfig \
#     meson setup build && meson compile -C build
#
valhalla_dep = dependency('libvalhalla')

# Valhalla's public headers pull in protobuf and boost headers transitively.
protobuf_dep = dependency('protobuf')
# rapidjson and boost are header-only and resolved from the system include path.

executable(
    'nav_route_test',
    'nav_route_test.cc',
    dependencies: [valhalla_dep, protobuf_dep],
    install: false,
)

executable(
    'edge_stats',
    'edge_stats.cc',
    dependencies: [valhalla_dep, protobuf_dep],
    install: false,
)
