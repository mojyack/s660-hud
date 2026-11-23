project(
    'mapview',
    'cpp',
    version: '0.1.0',
    default_options: ['warning_level=3', 'werror=false', 'cpp_std=c++23', 'buildtype=release'],
    meson_version: '>=1.1',
)
add_project_arguments('-Wno-missing-field-initializers', language: 'cpp')

# renders one view of a .nmap with the app's TileMap (src/map/renderer.cpp)
executable(
    'mapview',
    files('src/main.cpp', '../../src/map/renderer.cpp'),
    dependencies: [dependency('sdl3'), dependency('sdl3-ttf')],
)
