#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <vector>

#include <spawn.h>
#include <sys/mount.h>
#include <sys/wait.h>

#include "gadget.hpp"
#include "log.hpp"

extern char** environ;

namespace gadget {
namespace {
namespace fs = std::filesystem;

auto write_file(const std::string& path, const std::string& value) -> bool {
    auto f = std::ofstream(path);
    f << value;
    f.flush();
    ensure(f.good(), "write {} to {} failed", value, path);
    return true;
}

auto read_file(const std::string& path) -> std::string {
    auto f = std::ifstream(path);
    auto s = std::string();
    std::getline(f, s);
    return s;
}

auto mounted(const std::string& dir) -> bool {
    auto f    = std::ifstream("/proc/self/mounts");
    auto line = std::string();
    while(std::getline(f, line)) {
        const auto a = line.find(' ');
        const auto b = line.find(' ', a + 1);
        if(a != std::string::npos && line.substr(a + 1, b - a - 1) == dir) {
            return true;
        }
    }
    return false;
}

auto run(std::vector<std::string> args) -> bool {
    auto argv = std::vector<char*>();
    for(auto& a : args) {
        argv.push_back(a.data());
    }
    argv.push_back(nullptr);
    auto pid = pid_t();
    ensure(posix_spawnp(&pid, argv[0], nullptr, nullptr, argv.data(), environ) ==
               0,
           "spawn {} failed", args[0]);
    auto status = 0;
    waitpid(pid, &status, 0);
    ensure(WIFEXITED(status) && WEXITSTATUS(status) == 0, "{} {} failed", args[0],
           args.size() > 1 ? args[1] : "");
    return true;
}

auto mkdirs(const std::string& path) -> bool {
    auto ec = std::error_code();
    fs::create_directories(path, ec);
    ensure(!ec, "mkdir {}: {}", path, ec.message());
    return true;
}
} // namespace

auto setup(const std::string& max_speed) -> bool {
    ensure(run({"modprobe", "libcomposite"}));
    ensure(run({"modprobe", "usb_f_fs"}));
    const auto g = std::string(configfs);
    if(!fs::is_directory(g)) {
        ensure(mkdirs(g + "/strings/0x409"));
        ensure(write_file(g + "/bcdUSB", "0x0200"));
        ensure(write_file(g + "/strings/0x409/manufacturer", "Google"));
        ensure(write_file(g + "/strings/0x409/product", "Pixel"));
        ensure(write_file(g + "/strings/0x409/serialnumber", "0123456789ABCDEF"));
        ensure(mkdirs(g + "/configs/c.1/strings/0x409"));
        ensure(write_file(g + "/configs/c.1/strings/0x409/configuration", "aoa"));
        ensure(write_file(g + "/configs/c.1/MaxPower", "100"));
        ensure(mkdirs(g + "/functions/ffs.aoa"));
        auto ec = std::error_code();
        fs::create_symlink(g + "/functions/ffs.aoa", g + "/configs/c.1/ffs.aoa",
                           ec);
        ensure(!ec, "symlink: {}", ec.message());
    }
    ensure(set_ids(phase1_vid, phase1_pid));
    ensure(write_file(g + "/max_speed", max_speed));
    ensure(mkdirs(ffs_mount));
    if(!mounted(ffs_mount)) {
        ensure(mount("aoa", ffs_mount, "functionfs", 0, nullptr) == 0,
               "mount functionfs at {}: {}", ffs_mount, strerror(errno));
    }
    return true;
}

auto set_ids(const uint16_t vid, const uint16_t pid) -> bool {
    const auto g = std::string(configfs);
    ensure(write_file(g + "/idVendor", std::format("0x{:04x}", vid)));
    ensure(write_file(g + "/idProduct", std::format("0x{:04x}", pid)));
    return true;
}

auto bind(const std::string& udc) -> bool {
    return write_file(std::string(configfs) + "/UDC", udc);
}

auto unbind() -> void {
    const auto path = std::string(configfs) + "/UDC";
    if(read_file(path).empty()) {
        return;
    }
    auto f = std::ofstream(path);
    f << "\n";
}

auto first_udc() -> std::string {
    auto names = std::vector<std::string>();
    auto ec    = std::error_code();
    for(const auto& e : fs::directory_iterator("/sys/class/udc", ec)) {
        names.push_back(e.path().filename().string());
    }
    std::ranges::sort(names);
    return names.empty() ? std::string() : names[0];
}

auto current_speed(const std::string& udc) -> std::string {
    return read_file(std::format("/sys/class/udc/{}/current_speed", udc));
}
} // namespace gadget
