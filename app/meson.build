project(
    's660-hud',
    ['c', 'cpp'],
    version: '0.1.0',
    default_options: ['warning_level=3', 'werror=false', 'cpp_std=c++23', 'buildtype=debugoptimized'],
    meson_version: '>=1.1',
)

# same source style as ~/build/swaybarpp
add_project_arguments('-Wno-missing-field-initializers', language: 'cpp')

deps = [
    dependency('alsa'),
    dependency('libpng'),
    dependency('freetype2'),
    dependency('egl'),
    dependency('glesv2'),
    dependency('gbm'),
    dependency('libdrm'),
    dependency('wayland-client'),
    dependency('wayland-egl'),
    dependency('coop', version: ['>=1.3.1', '<1.4.0']),
]

# libvalhalla (task 02's fork, a static archive installed into
# third_party/prefix by valhalla/build.sh). Found via pkg-config when
# PKG_CONFIG_PATH points at third_party/prefix/lib/pkgconfig, otherwise
# straight from the prefix. Its Requires.private are not used on purpose
# (static: true would also link libstdc++.a); the shared libraries the
# archive needs for tyr::actor_t are listed explicitly (02 report §7).
valhalla_prefix = meson.current_source_dir() / 'third_party' / 'prefix'
valhalla_dep = dependency('libvalhalla', required: false)
if not valhalla_dep.found()
    valhalla_dep = declare_dependency(
        dependencies: meson.get_compiler('cpp').find_library(
            'valhalla',
            dirs: valhalla_prefix / 'lib',
            static: true,
        ),
        include_directories: include_directories(
            'third_party/prefix/include',
            'third_party/prefix/include/valhalla/third_party',
            is_system: true,
        ),
    )
endif
deps += [
    valhalla_dep,
    dependency('protobuf'),
    dependency('zlib'),
    dependency('liblz4'),
    dependency('libtiff-4'),
    dependency('libgeotiff'),
    dependency('threads'),
]

# cutil / cutil-macros are header-only, pulled in via the src/util and src/macros
# symlinks (managed by the submod tool); quoted includes resolve relative to each
# source file's directory, so no include_directories is needed (as in swaybarpp).

# xdg-shell client glue for the wayland window
wayland_scanner = find_program(dependency('wayland-scanner', native: true).get_variable('wayland_scanner'))
xdg_shell_xml   = dependency('wayland-protocols').get_variable('pkgdatadir') / 'stable/xdg-shell/xdg-shell.xml'
xdg_shell       = [
    custom_target('xdg-shell-header', input: xdg_shell_xml, output: 'xdg-shell-client-protocol.h',
                  command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@']),
    custom_target('xdg-shell-code', input: xdg_shell_xml, output: 'xdg-shell-protocol.c',
                  command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@']),
]

executable(
    's660-hud',
    files(
        'src/main.cpp',
        'src/app.cpp',
        'src/core/sound.cpp',
        'src/core/render/renderer.cpp',
        'src/core/render/text.cpp',
        'src/core/display/display.cpp',
        'src/core/display/kms.cpp',
        'src/core/display/wayland.cpp',
        'src/nav/nav-ui.cpp',
        'src/nav/nav-screen.cpp',
        'src/nav/router.cpp',
        'src/nav/dummy-gnss.cpp',
        'src/nav/route-tracker.cpp',
        'src/nav/valhalla-router.cpp',
        'src/nav/map/renderer.cpp',
    ) + xdg_shell,
    dependencies: deps,
    install: true,
)
