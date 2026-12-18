project(
    'routecmp',
    'cpp',
    version: '0.1.0',
    default_options: ['warning_level=3', 'werror=false', 'cpp_std=c++23', 'buildtype=release'],
    meson_version: '>=1.1',
)
add_project_arguments('-Wno-missing-field-initializers', language: 'cpp')

# compares search conditions with the app's ValhallaRouter (src/valhalla-router.cpp)
valhalla_prefix = meson.current_source_dir() / '..' / '..' / 'third_party' / 'prefix'
valhalla_dep = dependency('libvalhalla', required: false)
if not valhalla_dep.found()
    valhalla_dep = declare_dependency(
        dependencies: meson.get_compiler('cpp').find_library('valhalla', dirs: valhalla_prefix / 'lib', static: true),
        include_directories: include_directories(
            '../../third_party/prefix/include',
            '../../third_party/prefix/include/valhalla/third_party',
            is_system: true,
        ),
    )
endif

executable(
    'routecmp',
    files('main.cpp', '../../src/nav/valhalla-router.cpp'),
    dependencies: [
        valhalla_dep,
        dependency('protobuf'),
        dependency('zlib'),
        dependency('liblz4'),
        dependency('libtiff-4'),
        dependency('libgeotiff'),
        dependency('threads'),
    ],
)
