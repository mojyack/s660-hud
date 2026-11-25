project(
    'ftavn',
    ['cpp'],
    version: '0.1.0',
    default_options: ['warning_level=3', 'werror=false', 'cpp_std=c++23', 'buildtype=debugoptimized'],
    meson_version: '>=1.1',
)

add_project_arguments('-Wno-missing-field-initializers', language: 'cpp')

# cutil / cutil-macros: header-only, via the src/util and src/macros symlinks (submod)
json_dep = dependency('nlohmann_json')
coop_dep = dependency('coop', version: ['>=1.3.1', '<1.4.0'])

# the protocol codec and the socket client: also compiled into the app (sidecar/meson.build)
protocol_files = files(
    'src/protocol/frame.cpp',
    'src/protocol/messages.cpp',
    'src/protocol/rcn.cpp',
    'src/protocol/sjis.cpp',
)

test(
    'protocol',
    executable('protocol-test', files('src/protocol/protocol-test.cpp') + protocol_files, dependencies: [json_dep]),
)

executable(
    'ftavnd',
    files(
        'src/daemon/main.cpp',
        'src/daemon/gadget.cpp',
        'src/daemon/ffs.cpp',
        'src/daemon/link.cpp',
        'src/daemon/session.cpp',
        'src/daemon/server.cpp',
        'src/daemon/recorder.cpp',
    ) + protocol_files,
    dependencies: [json_dep, coop_dep],
    install: true,
)

client_files = files('src/client/client.cpp')

executable(
    'ftavnctl',
    files('src/ctl/ftavnctl.cpp') + client_files + protocol_files,
    dependencies: [json_dep],
    install: true,
)

# HU simulator for loopback tests over dummy_hcd (tools/README in docs/ftavn-daemon.md §7)
libusb_dep = dependency('libusb-1.0', required: false)
if libusb_dep.found()
    executable('hu-sim', files('tools/hu-sim.cpp') + protocol_files, dependencies: [json_dep, libusb_dep])
endif
