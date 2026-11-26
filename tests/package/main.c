/* Installed-package consumer, C11. Exercises the public API on a temp file. */
#include <stdio.h>
#include <stdlib.h>

#include <openkv.h>

static int run(const char *path)
{
    struct okv_options options;
    struct openkv *store = NULL;
    int value = 0;
    int failed = 0;

    options.create_if_missing = 1;
    options.tail_policy = OKV_TAIL_STRICT;
    options.sync_policy = OKV_SYNC_MANUAL;

    failed |= okv_open(path, &options, &store) != OKV_OK;
    failed |= okv_put(store, "package", 7) != OKV_OK;
    failed |= okv_put(store, "gone", 3) != OKV_OK;
    failed |= okv_get(store, "package", &value) != OKV_OK || value != 7;
    failed |= okv_remove(store, "gone") != OKV_OK;
    failed |= okv_remove(store, "gone") != OKV_NOT_FOUND;
    failed |= okv_sync(store) != OKV_OK;
    failed |= okv_compact(store) != OKV_OK;
    okv_close(store);
    store = NULL;

    options.create_if_missing = 0;
    failed |= okv_open(path, &options, &store) != OKV_OK;
    failed |= okv_size(store) != 1;
    failed |= okv_get(store, "package", &value) != OKV_OK || value != 7;
    okv_close(store);

    (void)remove(path);
    return failed;
}

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : "openkv-c-consumer.kv";
    if (run(path) != 0) {
        fprintf(stderr, "openkv C consumer failed\n");
        return 1;
    }
    puts("openkv C consumer passed");
    return 0;
}
