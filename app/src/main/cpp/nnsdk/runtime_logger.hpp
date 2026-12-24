#pragma once
#include <cstdarg>
#include <cstdint>
#include <vector>
#include <vulkan/vulkan.h>
namespace octopath0::diag {
void init_native_logger();
void log_msg(const char* tag, const char* fmt, ...);
std::vector<const char*> filter_available_instance_extensions(const std::vector<const char*>& requested);
}
