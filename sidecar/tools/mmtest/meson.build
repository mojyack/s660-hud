project(
    'mmtest',
    'cpp',
    version: '0.1.0',
    default_options: ['warning_level=3', 'werror=false', 'cpp_std=c++23', 'buildtype=release'],
    meson_version: '>=1.1',
)
add_project_arguments('-Wno-missing-field-initializers', language: 'cpp')

# replays a trace through the app's online map matcher (src/nav/valhalla-matcher.cpp).
# -Dvalhalla_prefix: another libvalhalla build (e.g. an x86 one for the host)
valhalla_prefix = get_option('valhalla_prefix')
if valhalla_prefix == ''
    valhalla_prefix = meson.current_source_dir() / '..' / '..' / 'third_party' / 'prefix'
endif
valhalla_dep = declare_dependency(
    dependencies: meson.get_compiler('cpp').find_library('valhalla', dirs: valhalla_prefix / 'lib', static: true),
    # -isystem: meson refuses include_directories() with an absolute path into the source tree
    compile_args: ['-isystem', valhalla_prefix / 'include', '-isystem', valhalla_prefix / 'include/valhalla/third_party'],
)

executable(
    'mmtest',
    files('main.cpp', '../../src/nav/enforcement.cpp', '../../src/nav/valhalla-matcher.cpp', '../../src/nav/valhalla-router.cpp'),
    dependencies: [
        valhalla_dep,
        dependency('nlohmann_json'),
        dependency('protobuf'),
        dependency('zlib'),
        dependency('liblz4'),
        dependency('libtiff-4'),
        dependency('libgeotiff'),
        dependency('threads'),
    ],
)
