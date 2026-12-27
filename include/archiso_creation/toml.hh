// Reader for the TOML subset the profiles use: top-level "key = value" pairs, comments, strings (basic,
// literal, multi-line), integers, floats, booleans and (nested, multi-line) arrays. Tables, dotted keys,
// inline tables and dates are refused with a clear TOMLDecodeError (the profiles never use them).
#pragma once

#include <string>

#include "archiso_creation/json.hh"

namespace aic::toml {

// Parsed document as a JSON object (the value model is the same: string, int, float, bool, array).
json::Value parse(const std::string& text);

}  // namespace aic::toml
