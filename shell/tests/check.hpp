// SPDX-License-Identifier: AGPL-3.0-or-later
// Checks that stay on in release builds (assert() does not).
#pragma once
#include <iostream>
#include <string>
inline int g_checks = 0, g_failed = 0;
#define CHECK(x) do { ++g_checks; if (!(x)) { ++g_failed; std::cerr << __FILE__ << ":" << __LINE__ << ": " #x "\n"; } } while (0)
#define CHECK_EQ(a, b) do { ++g_checks; auto va = (a); decltype(va) vb = (b); if (!(va == vb)) { ++g_failed; std::cerr << __FILE__ << ":" << __LINE__ << ": " #a " is \"" << va << "\", expected \"" << vb << "\"\n"; } } while (0)
inline int report(const char* n) { std::cout << n << ": " << g_checks - g_failed << " of " << g_checks << " checks pass\n"; return g_failed != 0; }
