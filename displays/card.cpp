// SPDX-License-Identifier: MIT
#include "card.hpp"

#include <cstdarg>
#include <cstdio>
#include <stdexcept>

namespace windfall::displays {

void fail(const char *format, ...) {
    char text[512];
    va_list list;
    va_start(list, format);
    vsnprintf(text, sizeof text, format, list);
    va_end(list);
    throw std::runtime_error(text);
}

} // namespace windfall::displays
