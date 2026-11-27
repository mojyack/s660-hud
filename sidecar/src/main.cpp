#include <csignal>
#include <cstdio>

#include <coop/promise.hpp>
#include <coop/runner.hpp>
#include <coop/task-handle.hpp>

#include "app.hpp"
#include "args.hpp"
#include "core/log.hpp"

auto main(const int argc, char** const argv) -> int {
    // cutil's logger prints INFO/DEBUG to stdout and WARN/ERROR to stderr;
    // line-buffer stdout so the two stay in order when redirected to a file
    std::setvbuf(stdout, nullptr, _IOLBF, 0);

    // SIGINT / SIGTERM go to App's signalfd: block them before any thread
    // starts (threads inherit the mask)
    const auto mask = quit_signals();
    pthread_sigmask(SIG_BLOCK, &mask, nullptr);

    const auto opts = parse_args(argc, argv);
    if(!opts) {
        return 1; // --help or parse error (message already printed)
    }

    auto app = App();
    if(!app.init(*opts)) {
        app.deinit();
        return 1;
    }
    const auto rc = app.run();
    app.deinit();
    return rc;
}
