// Guarded USB writing (port of usb.py). The only destructive call, dd, goes through the CommandRunner.
#pragma once

#include <string>
#include <vector>

#include "archiso_creation/json.hh"
#include "archiso_creation/services.hh"

namespace aic {

// lsblk -J output, devices of type "disk" with tran "usb" (children are searched too).
std::vector<json::Value> usb_disks(Services& sv);
std::vector<std::string> mountpoints(const json::Value& device);
int print_usb_disks(Services& sv);
// Refuses anything that is not an unmounted USB disk; asks for the device path unless yes. Returns 0 or 1.
int burn(Services& sv, const fs::path& iso, const fs::path& device, bool yes = false);

}  // namespace aic
