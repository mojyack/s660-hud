project(
    'mapview',
    'cpp',
    version: '0.1.0',
    default_options: ['warning_level=3', 'werror=false', 'cpp_std=c++23', 'buildtype=release'],
    meson_version: '>=1.1',
)
add_project_arguments('-Wno-missing-field-initializers', language: 'cpp')

# renders one view of a .nmap with the app's TileMap (src/nav/map/renderer.cpp)
executable(
    'mapview',
    files(
        'src/main.cpp',
        '../../src/nav/map/renderer.cpp',
        '../../src/core/render/renderer.cpp',
        '../../src/core/render/text.cpp',
        '../../src/core/display/display.cpp',
    ),
    dependencies: [
        dependency('libpng'),
        dependency('freetype2'),
        dependency('egl'),
        dependency('glesv2'),
        dependency('coop'),
    ],
)
