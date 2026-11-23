project(
    's660-nav',
    'cpp',
    version: '0.1.0',
    default_options: ['warning_level=3', 'werror=false', 'cpp_std=c++23'],
    meson_version: '>=1.1',
)

# same source style as ~/build/swaybarpp
add_project_arguments('-Wno-missing-field-initializers', language: 'cpp')

deps = [
    dependency('sdl3'),
    dependency('sdl3-ttf'),
]

# cutil / cutil-macros are header-only, pulled in via the src/util and src/macros
# symlinks (managed by the submod tool); quoted includes resolve relative to each
# source file's directory, so no include_directories is needed (as in swaybarpp).

executable(
    's660-nav',
    files(
        'src/main.cpp',
        'src/app.cpp',
        'src/ui.cpp',
        'src/sound.cpp',
        'src/router.cpp',
        'src/map/renderer.cpp',
    ),
    dependencies: deps,
    install: true,
)
