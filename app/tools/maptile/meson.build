project(
    'maptile',
    'cpp',
    version: '0.2.0',
    default_options: ['warning_level=3', 'werror=false', 'cpp_std=c++23', 'buildtype=release'],
    meson_version: '>=1.1',
)
add_project_arguments('-Wno-missing-field-initializers', language: 'cpp')

# libosmium / protozero are header-only (pacman). The PBF reader needs zlib
# (+lz4 if libosmium was built with it); GDAL reads the sea polygons.
deps = [
    dependency('zlib'),
    dependency('bzip2', required: false),
    dependency('expat'),
    dependency('liblz4', required: false),
    dependency('gdal'),
    dependency('geos'),
    dependency('threads'),
]

executable(
    'maptile',
    files('src/main.cpp'),
    include_directories: include_directories('../../src', 'vendor'),
    dependencies: deps,
)
