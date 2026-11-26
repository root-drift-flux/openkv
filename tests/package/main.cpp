// Installed-package consumer, C++11. Exercises the public API on a temp file.
#include <cstdio>

extern "C" {
#include <openkv.h>
}

static int run(const char *path)
{
    struct okv_options options;
    struct openkv *store = nullptr;
    int value = 0;
    bool failed = false;

    options.create_if_missing = 1;
    options.tail_policy = OKV_TAIL_STRICT;
    options.sync_policy = OKV_SYNC_MANUAL;

    failed = failed || okv_open(path, &options, &store) != OKV_OK;
    failed = failed || okv_put(store, "cpp-package", 11) != OKV_OK;
    failed = failed || okv_get(store, "cpp-package", &value) != OKV_OK ||
             value != 11;
    failed = failed || okv_remove(store, "cpp-package") != OKV_OK;
    failed = failed || okv_compact(store) != OKV_OK;
    okv_close(store);
    store = nullptr;

    options.create_if_missing = 0;
    failed = failed || okv_open(path, &options, &store) != OKV_OK;
    failed = failed || okv_size(store) != 0;
    okv_close(store);

    std::remove(path);
    return failed ? 1 : 0;
}

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : "openkv-cpp-consumer.kv";
    if (run(path) != 0) {
        std::fprintf(stderr, "openkv C++ consumer failed\n");
        return 1;
    }
    std::puts("openkv C++ consumer passed");
    return 0;
}
