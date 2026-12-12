// SPDX-License-Identifier: MIT
// Copyright (c) 2026 fast32 contributors
#pragma once

namespace radixkit {
enum class sort_order {
    ascending, // Smallest key first (the default for every operation).
    descending // Largest key first: the exact reverse of the ascending key order.
};
} // namespace radixkit
