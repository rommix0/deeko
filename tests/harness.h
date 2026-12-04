// The tests' tiny harness, shared by every test file: TEST registers a case, CHECK and CHECK_NEAR count failures,
// KNOWN_GAP counts a requirement the model is known not to meet yet.
#pragma once
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

struct TestCase { const char* name; void (*fn)(); };
inline std::vector<TestCase>& registry() { static std::vector<TestCase> r; return r; }
inline int g_failures = 0;
inline int g_gaps = 0;                            // KNOWN_GAPs still open
inline const char* g_current = "";
struct Registrar { Registrar(const char* n, void (*f)()) { registry().push_back({n, f}); } };
inline std::filesystem::path g_buildDir = "build"; // set from argv[0] in main
inline std::atomic<long long> g_news { 0 };       // operator new calls (the replacement is in engine_tests.cpp)
constexpr double kPi = 3.14159265358979323846;

#define TEST(name) \
    static void name(); \
    static Registrar reg_##name(#name, name); \
    static void name()

#define CHECK(cond, msg) \
    do { if (!(cond)) { ++g_failures; std::printf("FAIL %s:%d [%s] %s: %s\n", __FILE__, __LINE__, g_current, #cond, std::string(msg).c_str()); } } while (0)

#define CHECK_NEAR(a, b, tol, msg) \
    do { double a_ = (a), b_ = (b); if (!(std::fabs(a_ - b_) <= (tol))) { ++g_failures; \
        std::printf("FAIL %s:%d [%s] %s=%g vs %s=%g (tol %g): %s\n", __FILE__, __LINE__, g_current, #a, a_, #b, b_, (double)(tol), std::string(msg).c_str()); } } while (0)

// A requirement the model is known to miss (cond: the real one, e.g. the recording's figure). While cond is false it
// prints GAP and counts a known gap (the summary line gives the count); once cond holds it fails, GAP CLOSED, so a
// closed gap gets promoted to a CHECK instead of passing unnoticed. A KNOWN_GAP states the target only, so pair each
// with a regression CHECK or a bound that catches the model drifting or the measurement breaking (NaN, no strikes).
#define KNOWN_GAP(cond, msg) \
    do { if (cond) { ++g_failures; std::printf("FAIL %s:%d [%s] GAP CLOSED %s: %s: promote to CHECK\n", __FILE__, __LINE__, g_current, #cond, std::string(msg).c_str()); } \
         else { ++g_gaps; std::printf("GAP %s:%d [%s] %s\n", __FILE__, __LINE__, g_current, std::string(msg).c_str()); } } while (0)
