#include <csignal>
#include <cstdio>

#include <coop/promise.hpp>
#include <coop/runner.hpp>
#include <coop/task-handle.hpp>

#include "app.hpp"
#include "args.hpp"
#include "core/log.hpp"
#include "core/sound.hpp"

auto main(const int argc, char** const argv) -> int {
    // cutil's logger prints INFO/DEBUG to stdout and WARN/ERROR to stderr;
    // line-buffer stdout so the two stay in order when redirected to a file
    std::setvbuf(stdout, nullptr, _IOLBF, 0);

    // SIGINT / SIGTERM go to App's signalfd: block them before any thread
    // starts (threads inherit the mask)
    auto mask = sigset_t();
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &mask, nullptr);

    const auto opts = parse_args(argc, argv);
    if(!opts) {
        return 1; // --help or parse error (message already printed)
    }

    // standalone sound utilities (no window needed)
    if(!opts->dump_se_dir.empty()) {
        auto s = Sound();
        s.init(false);
        const auto ok = s.dump_wav(opts->dump_se_dir);
        s.deinit();
        return ok ? 0 : 1;
    }
    if(opts->sound_test) {
        auto s      = Sound();
        auto runner = coop::Runner();
        auto feeder = coop::TaskHandle();
        s.init(true);
        runner.push_task(s.task(), &feeder);
        runner.push_task([](Sound& s, coop::TaskHandle& feeder) -> coop::Async<void> {
            co_await s.test();
            (co_await coop::reveal_runner())->cancel_task(feeder);
        }(s, feeder));
        runner.run();
        s.deinit();
        return 0;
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
