#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>

namespace pyinframe {

using Value = std::variant<std::nullptr_t, bool, int64_t, double, std::string>;

std::string to_string(const Value& value);

}  // namespace pyinframe
