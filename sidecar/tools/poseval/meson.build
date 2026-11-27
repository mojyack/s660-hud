project(
    'poseval',
    'cpp',
    version: '0.1.0',
    default_options: ['warning_level=3', 'werror=false', 'cpp_std=c++23', 'buildtype=release'],
    meson_version: '>=1.1',
)
add_project_arguments('-Wno-missing-field-initializers', language: 'cpp')

# replays a drive's GNSS + RCN logs through the app's position filters (src/nav/pose-ekf.hpp)
executable(
    'poseval',
    files('main.cpp', '../../src/nav/nmea-gnss.cpp', '../../src/vehicle/session-log.cpp', '../../../ftavn/src/protocol/rcn.cpp'),
)
