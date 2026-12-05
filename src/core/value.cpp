#include "core/value.h"

#include <iomanip>
#include <limits>
#include <sstream>

namespace pyinframe {

std::string to_string(const Value& value) {
  return std::visit(
      [](const auto& item) -> std::string {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, std::nullptr_t>) {
          return {};
        } else if constexpr (std::is_same_v<T, bool>) {
          return item ? "true" : "false";
        } else if constexpr (std::is_same_v<T, int64_t>) {
          return std::to_string(item);
        } else if constexpr (std::is_same_v<T, double>) {
          std::ostringstream stream;
          stream << std::setprecision(std::numeric_limits<double>::max_digits10) << item;
          return stream.str();
        } else {
          return item;
        }
      },
      value);
}

}  // namespace pyinframe
