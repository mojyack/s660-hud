#pragma once
#include <cstdint>
#include <string>

// configfs side of the AOA gadget (proto/aoa_gadget.py): one config with one
// FunctionFS function, Phase 1 as an Android phone, Phase 2 as an accessory.
namespace gadget {
constexpr auto configfs  = "/sys/kernel/config/usb_gadget/aoa";
constexpr auto ffs_mount = "/dev/ffs-aoa";

constexpr auto phase1_vid    = uint16_t(0x18d1),
               phase1_pid    = uint16_t(0x4ee1); // Google "Nexus/Pixel (MTP)"
constexpr auto accessory_vid = uint16_t(0x18d1),
               accessory_pid = uint16_t(0x2d00); // AOA accessory

// modprobe, the configfs tree, max_speed ("full-speed" / "high-speed"), mount
// FunctionFS
auto setup(const std::string& max_speed) -> bool;
auto set_ids(uint16_t vid, uint16_t pid) -> bool;
auto bind(const std::string& udc) -> bool;
auto unbind() -> void;
// the first UDC in /sys/class/udc ("" if none)
auto first_udc() -> std::string;
// /sys/class/udc/<udc>/current_speed ("full-speed", "high-speed", "UNKNOWN",
// ...)
auto current_speed(const std::string& udc) -> std::string;
} // namespace gadget
