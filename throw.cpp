#include "throw.h"

#include <system_error>

// Throw a std::system_error for a failed POSIX call. pthread functions return
// the error number directly; most other calls set errno instead.
[[noreturn]] void rt::throw_posix(int error, const char* what) {
    throw std::system_error(error, std::generic_category(), what);
}