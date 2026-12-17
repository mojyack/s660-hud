project(
    'sidecar',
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
    dependency('coop', version: ['>=2.0.0', '<2.1.0']),
    dependency('nlohmann_json'),
    dependency('vorbisfile'),
    dependency('vorbis'),
    dependency('libturbojpeg'),
    dependency('soxr'),
    dependency('libsystemd'), # sd-bus: BlueZ (src/phone/bt.cpp)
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
# ValhallaRouter is a module loaded after the first frame (ModuleRouter, src/nav/router.hpp)
valhalla_deps = [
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

# towl (wayland window): sources built here, headers via the src/towl symlink
subdir('submodules/towl/src') # towl_files, towl_deps
deps += towl_deps

executable(
    'sidecar',
    files(
        'src/main.cpp',
        'src/app.cpp',
        'src/key-feedback.cpp',
        'src/core/sound.cpp',
        'src/core/spectrum.cpp',
        'src/core/toast.cpp',
        'src/core/line-icons.cpp',
        'src/core/render/renderer.cpp',
        'src/core/render/text.cpp',
        'src/core/display/display.cpp',
        'src/core/display/kms.cpp',
        'src/core/display/wayland.cpp',
        'src/hud/hud-screen.cpp',
        'src/music/library.cpp',
        'src/music/music-screen.cpp',
        'src/music/stream.cpp',
        'src/nav/enforcement.cpp',
        'src/nav/nav-ui.cpp',
        'src/nav/nav-screen.cpp',
        'src/nav/router.cpp',
        'src/nav/dummy-gnss.cpp',
        'src/nav/map-matcher.cpp',
        'src/nav/nmea-gnss.cpp',
        'src/nav/route-tracker.cpp',
        'src/nav/map/renderer.cpp',
        'src/phone/bt.cpp',
        'src/phone/http-server.cpp',
        'src/phone/phone-api.cpp',
        'src/phone/share-url.cpp',
        'src/vehicle/ftavn-feed.cpp',
        'src/vehicle/session-log.cpp',
        # shared with ftavnd (../ftavn): the RCN decoder and the socket client
        '../ftavn/src/protocol/rcn.cpp',
        '../ftavn/src/client/client.cpp',
    ) + towl_files,
    dependencies: deps,
    # the module (below) shares the executable's logger (one clock in the log)
    link_args: ['-Wl,--export-dynamic-symbol=logger*', '-Wl,--export-dynamic-symbol=_ZGV*logger*'],
    # $ORIGIN: libsidecar-valhalla.so. /usr/local/lib: the minimal Mesa (vc4 + v3d,
    # no LLVM: scripts/build-mesa.sh) when installed, else the system one; it is not in
    # ld.so.conf, so the rest of the system (also the Pi 5's desktop) keeps the system Mesa
    build_rpath: '$ORIGIN:/usr/local/lib',
    install_rpath: '$ORIGIN:/usr/local/lib',
    install: true,
)

shared_module(
    'sidecar-valhalla',
    files('src/nav/valhalla-router.cpp', 'src/nav/valhalla-matcher.cpp'),
    dependencies: valhalla_deps,
    install: true,
    install_dir: get_option('bindir'),
)

test('share-url', executable('share-url-test', files('src/phone/share-url-test.cpp', 'src/phone/share-url.cpp')))
test('music-player', executable('music-player-test', files('src/music/player-test.cpp')))
test('music-library', executable('music-library-test', files('src/music/library-test.cpp', 'src/music/library.cpp'), dependencies: [dependency('nlohmann_json'), dependency('vorbisfile'), dependency('vorbis'), dependency('libturbojpeg')]))
test('nmea-gnss', executable('nmea-gnss-test', files('src/nav/nmea-gnss-test.cpp', 'src/nav/nmea-gnss.cpp')))
test('route-tracker', executable('route-tracker-test', files('src/nav/route-tracker-test.cpp', 'src/nav/route-tracker.cpp')))
test('enforcement', executable('enforcement-test', files('src/nav/enforcement-test.cpp', 'src/nav/enforcement.cpp')))
test('eta-pace', executable('eta-pace-test', files('src/nav/eta-pace-test.cpp')))
test('spectrum', executable('spectrum-test', files('src/core/spectrum-test.cpp', 'src/core/spectrum.cpp', 'src/core/render/renderer.cpp'), dependencies: [dependency('glesv2'), dependency('alsa'), dependency('libpng')]))
test('gear-estimator', executable('gear-estimator-test', files('src/hud/gear-estimator-test.cpp')))
test('key-gesture', executable('key-gesture-test', files('src/key-gesture-test.cpp')))
