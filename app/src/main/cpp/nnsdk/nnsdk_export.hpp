#pragma once

#if defined(__GNUC__) || defined(__clang__)
#define OCTOPATH0_NNSDK_API __attribute__((visibility("default")))
#else
#define OCTOPATH0_NNSDK_API
#endif
