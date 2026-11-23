#include "app.hpp"
#include "args.hpp"
#include "log.hpp"
#include "sound.hpp"

auto main(const int argc, char** const argv) -> int {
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
        auto s = Sound();
        s.init(true);
        s.test();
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
