project(
    'maptile',
    ['cpp'],
    version: '0.1.0',
    default_options: ['warning_level=2', 'werror=false', 'cpp_std=c++23'],
    meson_version: '>=1.1',
)
add_project_arguments('-Wfatal-errors', language: 'cpp')
add_project_arguments('-Wno-missing-field-initializers', language: 'cpp')

# libosmium is header-only; it needs expat, bz2, zlib for the readers it uses.
deps = [
    dependency('expat'),
    dependency('zlib'),
    dependency('bzip2', required: false),
    dependency('threads'),
]

# protozero / libosmium headers come from pacman (system include dirs).
incdirs = include_directories(
    '../../src',   # map/ headers (format, projection, tile_reader)
    'vendor',      # mapbox/earcut.hpp
)

executable(
    'maptile',
    files('src/main.cpp'),
    include_directories: incdirs,
    dependencies: deps,
    install: false,
)
