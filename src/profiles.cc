#include "archiso_creation/profiles.hh"

#include <algorithm>
#include <cmath>

#include "archiso_creation/error.hh"
#include "archiso_creation/json.hh"
#include "archiso_creation/pycompat.hh"
#include "archiso_creation/toml.hh"
#include "archiso_creation/util.hh"

namespace aic {

std::vector<std::string> Profile::all_packages() const {
  std::vector<std::string> all = packages;
  for (const auto& m : machines) all.insert(all.end(), m.packages.begin(), m.packages.end());
  return all;
}

namespace {

using json::Value;

std::string element_repr(const Value& v);

std::string py_str(const Value& v) {
  switch (v.type()) {
    case Value::Type::String: return v.text();
    case Value::Type::Int: return v.text();
    case Value::Type::Bool: return v.as_bool() ? "True" : "False";
    case Value::Type::Float: {
      double d = v.as_float();
      if (std::isnan(d)) return "nan";
      if (std::isinf(d)) return d < 0 ? "-inf" : "inf";
      return json::float_repr(d);
    }
    case Value::Type::Array: return element_repr(v);
    default: return "None";
  }
}

std::string element_repr(const Value& v) {
  if (v.is_string()) return py::repr(v.text());
  if (v.is_array()) {
    std::string out = "[";
    for (std::size_t i = 0; i < v.items().size(); ++i) out += (i ? ", " : "") + element_repr(v.items()[i]);
    return out + "]";
  }
  return py_str(v);
}

bool truthy(const Value* v) {
  if (!v) return false;
  switch (v->type()) {
    case Value::Type::String: return !v->text().empty();
    case Value::Type::Int: return v->text() != "0";
    case Value::Type::Float: return v->as_float() != 0.0;
    case Value::Type::Bool: return v->as_bool();
    case Value::Type::Array: return !v->items().empty();
    default: return false;
  }
}

const char* py_type_name(const Value& v) {
  switch (v.type()) {
    case Value::Type::String: return "str";
    case Value::Type::Int: return "int";
    case Value::Type::Float: return "float";
    case Value::Type::Bool: return "bool";
    case Value::Type::Array: return "list";
    default: return "NoneType";
  }
}

// `str(data.get(key) or fallback)`
std::string str_or(const Value& data, const char* key, const std::string& fallback) {
  const Value* v = data.find(key);
  return truthy(v) ? py_str(*v) : fallback;
}

std::vector<std::string> as_tuple(const Value* v) {
  if (!v) return {};
  if (v->is_string()) return {v->text()};
  if (v->is_array()) {
    std::vector<std::string> out;
    for (const auto& item : v->items()) out.push_back(py_str(item));
    return out;
  }
  throw type_error(std::string("expected a string or list, got ") + py_type_name(*v));
}

// int(value) for the values a TOML document can hold.
long long py_int(const Value& v) {
  switch (v.type()) {
    case Value::Type::Int: return v.as_int();
    case Value::Type::Bool: return v.as_bool() ? 1 : 0;
    case Value::Type::Float: {
      double d = v.as_float();
      if (std::isnan(d)) throw value_error("cannot convert float NaN to integer");
      if (std::isinf(d)) throw Error("OverflowError", "cannot convert float infinity to integer");
      return static_cast<long long>(d);
    }
    case Value::Type::String: {
      std::string s = py::strip(v.text());
      std::string body = s;
      bool neg = false;
      if (!body.empty() && (body[0] == '+' || body[0] == '-')) { neg = body[0] == '-'; body.erase(0, 1); }
      bool ok = !body.empty();
      std::string digits;
      for (std::size_t i = 0; i < body.size() && ok; ++i) {
        char c = body[i];
        if (c >= '0' && c <= '9') digits += c;
        else if (c == '_' && i > 0 && i + 1 < body.size() && body[i - 1] != '_' && body[i + 1] != '_') continue;
        else ok = false;
      }
      if (!ok || digits.empty()) throw value_error("invalid literal for int() with base 10: " + py::repr(v.text()));
      long long n = std::stoll(digits);
      return neg ? -n : n;
    }
    default:
      throw type_error(std::string("int() argument must be a string, a bytes-like object or a real number, not '") +
                       py_type_name(v) + "'");
  }
}

long long int_or(const Value& data, const char* key, long long fallback) {
  const Value* v = data.find(key);
  return v ? py_int(*v) : fallback;
}

Value load_document(const fs::path& path) {
  std::string raw = py::read_bytes(path);
  return toml::parse(raw);
}

}  // namespace

fs::path repo_root_for(const fs::path& profile_file, const Host& host) {
  return resolve(profile_file, host).parent_path().parent_path();
}

Machine load_machine(const fs::path& path) {
  Value data = load_document(path);
  Machine m;
  m.name = str_or(data, "name", path.stem().string());
  m.title = str_or(data, "title", m.name);
  m.dmi = as_tuple(data.find("dmi"));
  m.sway_source = str_or(data, "sway", "sway/generated/" + m.name + ".conf");
  m.packages = as_tuple(data.find("packages"));
  m.kernel_params = as_tuple(data.find("kernel_params"));
  m.boot_order = int_or(data, "boot_order", 100);
  return m;
}

Profile load_profile(const fs::path& input, const std::optional<std::string>& source_override, const Host& host) {
  fs::path path = resolve(input, host);
  fs::path root = repo_root_for(path, host);
  Value data = load_document(path);

  std::vector<std::string> machine_names = as_tuple(data.find("machines"));
  if (machine_names.empty()) {
    machine_names = available_machines(root);
  }
  std::vector<Machine> machines;
  for (const auto& name : machine_names)
    machines.push_back(load_machine(root / kProfileDir / kMachineDir / (name + ".toml")));

  std::string source_raw;
  auto env_source = host.getenv("MINERVA_SOURCE");
  if (source_override && !source_override->empty()) source_raw = *source_override;
  else if (env_source && !env_source->empty()) source_raw = *env_source;
  else source_raw = str_or(data, "source", "~/code/vacamu/14ARP10");
  fs::path source_dir = resolve(expand_user(source_raw, host), host);

  std::optional<fs::path> badged;
  const Value* badged_raw = data.find("badged_binary");
  if (truthy(badged_raw)) {
    fs::path candidate = expand_user(py_str(*badged_raw), host);
    if (!candidate.is_absolute()) candidate = root / candidate;
    badged = resolve(candidate, host);
  }

  Profile p;
  p.name = str_or(data, "name", path.stem().string());
  p.description = str_or(data, "description", "");
  p.iso_name = str_or(data, "iso_name", "minerva-live");
  p.iso_label = str_or(data, "iso_label", "MINERVA");
  p.iso_publisher = str_or(data, "iso_publisher", "minervarr");
  p.iso_application = str_or(data, "iso_application", "Minerva live system");
  p.iso_version = str_or(data, "iso_version", "auto");
  p.live_user = str_or(data, "live_user", "live");
  p.hostname = str_or(data, "hostname", "minerva");
  p.locale = str_or(data, "locale", "en_US.UTF-8");
  p.timezone = str_or(data, "timezone", "UTC");
  p.cow_spacesize = str_or(data, "cow_spacesize", "4G");
  p.boot_timeout = int_or(data, "boot_timeout", 0);
  p.packages = as_tuple(data.find("packages"));
  p.machines = machines;
  p.source_dir = source_dir;
  p.repo_root = root;
  p.profile_file = path;
  p.badged_binary = badged;
  for (const auto& m : machines) p.machine_packages[m.name] = m.packages;
  return p;
}

fs::path find_profile(const fs::path& repo_root, const std::string& name) {
  fs::path candidate = repo_root / kProfileDir / (name + ".toml");
  std::error_code ec;
  if (fs::is_regular_file(candidate, ec)) return candidate;
  throw file_not_found("no such profile: " + name + " (" + candidate.string() + ")");
}

namespace {

std::vector<std::string> toml_names(const fs::path& dir) {
  std::vector<std::string> names;
  std::error_code ec;
  fs::directory_iterator it(dir, ec);
  if (ec) return names;
  for (const auto& e : it) {
    std::string n = e.path().filename().string();
    if (n.size() >= 5 && n.compare(n.size() - 5, 5, ".toml") == 0) names.push_back(n);
  }
  std::sort(names.begin(), names.end());
  return names;
}

}  // namespace

std::vector<fs::path> list_profiles(const fs::path& repo_root) {
  std::vector<fs::path> out;
  for (const auto& n : toml_names(repo_root / kProfileDir)) out.push_back(repo_root / kProfileDir / n);
  return out;
}

std::vector<std::string> available_machines(const fs::path& repo_root) {
  std::vector<std::string> out;
  for (const auto& n : toml_names(repo_root / kProfileDir / kMachineDir)) out.push_back(fs::path(n).stem().string());
  return out;
}

}  // namespace aic
