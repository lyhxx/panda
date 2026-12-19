#pragma once

#include <string>
#include <vector>

namespace panda::native {

std::string wide_to_utf8(const std::wstring& value);

// Modes dispatched by main.cpp.
int run_realtime_host(const std::vector<std::wstring>& raw_args);
int run_mic_level_host(const std::vector<std::wstring>& raw_args);
int run_devices_json_host();

}  // namespace panda::native
