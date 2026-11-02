// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "Graphics.h"
#include <memory>

namespace gameperf {
std::unique_ptr<GraphicsBackend> makeQspmClient();
} // namespace gameperf
