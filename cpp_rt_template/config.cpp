#include "config.h"
#include <charconv>      // for from_chars
#include <optional>      // for optional, nullopt
#include <string_view>   // for string_view
#include <system_error>  // for errc

using std::chrono::microseconds;
using std::chrono::seconds;

// -----------------------------------------------------------------------------
// Configuration
// -----------------------------------------------------------------------------

namespace{
template <typename T>
std::optional<T> parse_number(std::string_view text) {
    T value{};
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size()) return std::nullopt;
    return value;
}
} // namespace

std::optional<rt::Config> rt::parse_args(int argc, char** argv) {
    rt::Config cfg;
    if (argc > 4) return std::nullopt;
    if (argc > 1) { auto v = parse_number<int>(argv[1]);  if (!v || *v < 0)  return std::nullopt; cfg.cpu = *v; }
    if (argc > 2) { auto v = parse_number<microseconds::rep>(argv[2]); if (!v || *v <= 0) return std::nullopt; cfg.period = microseconds{*v}; }
    if (argc > 3) { auto v = parse_number<seconds::rep>(argv[3]); if (!v || *v <= 0) return std::nullopt; cfg.duration = seconds{*v}; }
    return cfg;
}