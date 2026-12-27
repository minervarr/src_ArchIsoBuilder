#include "archiso_creation/usb.hh"

#include <algorithm>
#include <istream>
#include <ostream>

#include "archiso_creation/error.hh"
#include "archiso_creation/pycompat.hh"
#include "archiso_creation/util.hh"

namespace aic {

namespace {

using json::Value;

std::string py_str(const Value* v) {
  if (!v) return "None";
  switch (v->type()) {
    case Value::Type::String:
    case Value::Type::Int: return v->text();
    case Value::Type::Bool: return v->as_bool() ? "True" : "False";
    case Value::Type::Float: return json::float_repr(v->as_float());
    case Value::Type::Null: return "None";
    default: return json::dumps(*v, -1);
  }
}

bool truthy(const Value* v) {
  if (!v) return false;
  switch (v->type()) {
    case Value::Type::String: return !v->text().empty();
    case Value::Type::Int: return v->text() != "0";
    case Value::Type::Float: return v->as_float() != 0;
    case Value::Type::Bool: return v->as_bool();
    case Value::Type::Array: return !v->items().empty();
    case Value::Type::Object: return !v->members().empty();
    default: return false;
  }
}

std::vector<Value> lsblk(Services& sv) {
  if (!sv.host.which("lsblk", std::nullopt)) throw runtime_error("lsblk not found");
  const std::vector<std::string> argv = {"lsblk", "-J", "-o", "NAME,PATH,SIZE,TYPE,TRAN,MODEL,SERIAL,MOUNTPOINTS"};
  CommandResult r = sv.runner.run(argv, CommandOptions{});
  if (r.returncode != 0)
    throw Error("CalledProcessError", "Command '" + py::repr_list(argv) + "' returned non-zero exit status " +
                                          std::to_string(r.returncode) + ".");
  Value data = json::parse(r.out);
  if (!data.is_object()) throw Error("AttributeError", "object has no attribute 'get'");
  const Value* devices = data.find("blockdevices");
  std::vector<Value> out;
  if (devices && devices->is_array()) out = devices->items();
  return out;
}

void walk(const Value& device, std::vector<const Value*>& out) {
  out.push_back(&device);
  const Value* children = device.find("children");
  if (children && children->is_array())
    for (const auto& c : children->items()) walk(c, out);
}

std::string pad(const std::string& s, std::size_t width, bool right) {
  std::size_t n = py::cp_count(s, s.size());
  if (n >= width) return s;
  std::string fill(width - n, ' ');
  return right ? fill + s : s + fill;
}

}  // namespace

std::vector<Value> usb_disks(Services& sv) {
  std::vector<Value> disks;
  for (const auto& top : lsblk(sv)) {
    std::vector<const Value*> all;
    walk(top, all);
    for (const Value* d : all) {
      const Value* type = d->find("type");
      const Value* tran = d->find("tran");
      if (type && type->is_string() && type->text() == "disk" && tran && tran->is_string() && tran->text() == "usb")
        disks.push_back(*d);
    }
  }
  return disks;
}

std::vector<std::string> mountpoints(const Value& device) {
  std::vector<std::string> points;
  std::vector<const Value*> all;
  walk(device, all);
  for (const Value* item : all) {
    const Value* mounts = item->find("mountpoints");
    if (mounts && mounts->is_array())
      for (const auto& p : mounts->items())
        if (truthy(&p)) points.push_back(py_str(&p));
  }
  return points;
}

int print_usb_disks(Services& sv) {
  std::vector<Value> disks = usb_disks(sv);
  if (disks.empty()) {
    sv.out << "No USB disks found." << '\n';
    return 0;
  }
  sv.out << pad("DEVICE", 14, false) << ' ' << pad("SIZE", 8, true) << "  " << pad("MODEL", 28, false) << " MOUNTS\n";
  for (const auto& disk : disks) {
    std::string mounts = py::join(mountpoints(disk), ", ");
    if (mounts.empty()) mounts = "-";
    const Value* path = disk.find("path");
    const Value* shown = truthy(path) ? path : disk.find("name");
    const Value* size = disk.find("size");
    const Value* model = disk.find("model");
    sv.out << pad(py_str(shown), 14, false) << ' ' << pad(truthy(size) ? py_str(size) : "?", 8, true) << "  "
           << pad(truthy(model) ? py_str(model) : "", 28, false) << ' ' << mounts << '\n';
  }
  return 0;
}

int burn(Services& sv, const fs::path& iso_in, const fs::path& device_in, bool yes) {
  fs::path iso = resolve(iso_in, sv.host);
  {
    std::error_code ec;
    if (!fs::is_regular_file(iso, ec)) throw file_not_found("ISO not found: " + pstr(iso));
  }
  fs::path device = resolve(device_in, sv.host);
  bool is_block = false;
  try {
    is_block = sv.host.is_block_device(device);
  } catch (const Error& exc) {
    throw runtime_error("cannot stat " + pstr(device) + ": " + exc.what());
  }
  if (!is_block) throw runtime_error("not a block device: " + pstr(device));

  std::vector<Value> disks = usb_disks(sv);
  const Value* disk = nullptr;
  for (const auto& d : disks) {
    const Value* p = d.find("path");
    std::string raw = truthy(p) ? py_str(p) : "";
    if (resolve(raw, sv.host) == device) { disk = &d; break; }
  }
  if (!disk) throw runtime_error(pstr(device) + " is not a USB disk (lsblk tran=usb, type=disk)");
  std::vector<std::string> mounts = mountpoints(*disk);
  if (!mounts.empty())
    throw runtime_error(pstr(device) + " is mounted at " + py::join(mounts, ", ") + "; unmount it first");

  const std::string dev = pstr(device);
  sv.out << "About to overwrite this disk:\n";
  sv.out << "  device: " << dev << '\n';
  sv.out << "  size:   " << py_str(disk->find("size")) << '\n';
  sv.out << "  model:  " << py_str(disk->find("model")) << '\n';
  sv.out << "  serial: " << py_str(disk->find("serial")) << '\n';
  char gib[32];
  std::snprintf(gib, sizeof gib, "%.2f", static_cast<double>(fs::file_size(iso)) / (1024.0 * 1024.0 * 1024.0));
  sv.out << "  image:  " << pstr(iso) << " (" << gib << " GiB)\n";
  if (!yes) {
    sv.out << "Type " << dev << " to continue: " << std::flush;
    std::string line;
    if (!std::getline(sv.in, line)) throw Error("EOFError", "EOF when reading a line");
    if (py::strip(line) != dev) {
      sv.out << "Aborted.\n";
      return 1;
    }
  }

  std::vector<std::string> cmd = {"dd", "if=" + pstr(iso), "of=" + dev, "bs=4M", "conv=fsync", "status=progress"};
  if (sv.host.euid() != 0) cmd.insert(cmd.begin(), "sudo");
  sv.out << "$ " << py::join(cmd, " ") << '\n';
  CommandOptions inherit;
  inherit.capture = false;
  CommandResult r = sv.runner.run(cmd, inherit);
  if (r.returncode != 0) throw runtime_error("dd failed (" + std::to_string(r.returncode) + ")");
  CommandResult s = sv.runner.run({"sync"}, inherit);
  if (s.returncode != 0)
    throw Error("CalledProcessError", "Command '['sync']' returned non-zero exit status " + std::to_string(s.returncode) + ".");
  sv.out << "done: " << dev << '\n';
  return 0;
}

}  // namespace aic
