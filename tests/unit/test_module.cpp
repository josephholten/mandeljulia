// A trivial module for module_loader_test.cpp, built twice: MJ_TEST_VALUE 1 and 2.

#ifdef _WIN32
#define MJ_TEST_EXPORT __declspec(dllexport)
#else
#define MJ_TEST_EXPORT __attribute__((visibility("default")))
#endif

// The static of an inline function, which GCC makes an STB_GNU_UNIQUE symbol unless
// -fno-gnu-unique: glibc would then bind the second module's to the first's, which it also
// never unloads.
inline int& value() {
    static int v = MJ_TEST_VALUE;
    return v;
}

extern "C" MJ_TEST_EXPORT int mj_test_value() {
    return value();
}
