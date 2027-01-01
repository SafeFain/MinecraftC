#pragma once

#include <string>

namespace Platform {
// False means no request was submitted and the caller may use SDL instead.
bool tryLaunchUri(const std::string& url);
}
