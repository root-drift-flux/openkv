#include <stdlib.h>
#include <string.h>

#include "mock_io.h"

#define OKV_MOCK_NEW_MODE 0644u
#define OKV_MOCK_TEMP_MODE 0600u
#define OKV_MOCK_OWNER 1000u

static int mock_path_fits(const char *path)
{
    return path != NULL && strlen(path) < (size_t)OKV_MOCK_MAX_PATH;
}

static size_t mock_find(const struct okv_mock_io *io, const char *path)
{
    for (size_t i = 0; i < (size_t)OKV_MOCK_MAX_FILES; i++) {
        if (io->files[i].used && strcmp(io->files[i].path, path) == 0) {
            return i;
        }
    }
    return SIZE_MAX;
}

static size_t mock_free_slot(const struct okv_mock_io *io)
{
    for (size_t i = 0; i < (size_t)OKV_MOCK_MAX_FILES; i++) {
        if (!io->files[i].used) {
            return i;
        }
    }
    return SIZE_MAX;
}

static struct okv_mock_entry *mock_entry(struct okv_mock_io *io,
                                         const struct okv_file *file)
{
    if (file == NULL || file->native < 0 ||
        file->native >= (intptr_t)OKV_MOCK_MAX_FILES) {
        return NULL;
    }
    struct okv_mock_entry *entry = &io->files[(size_t)file->native];
    return entry->used ? entry : NULL;
}

static void mock_entry_reset(struct okv_mock_entry *entry)
{
    free(entry->data);
    memset(entry, 0, sizeof(*entry));
}

/* Returns 1 when the injected failure fires for this call. */
static void mock_copy_name(char *out, const char *name)
{
    size_t length = name != NULL ? strlen(name) : 0;
    if (length >= OKV_MOCK_MAX_PATH) {
        length = OKV_MOCK_MAX_PATH - 1;
    }
    if (length > 0) {
        memcpy(out, name, length);
    }
    out[length] = '\0';
}

/* Records one call in the ordered log when logging is on. */
static void mock_log(struct okv_mock_io *io, enum okv_mock_op op,
                     const char *path, const char *target, int failed)
{
    struct okv_mock_log_entry *entry;

    if (!io->log_enabled) {
        return;
    }
    if (io->log_count >= OKV_MOCK_LOG_MAX) {
        io->log_overflow = 1;
        return;
    }
    entry = &io->log[io->log_count];
    io->log_count++;
    entry->op = op;
    entry->failed = failed;
    mock_copy_name(entry->path, path);
    mock_copy_name(entry->target, target);
}

/* Name of the file behind an open handle, or "" when the handle is invalid. */
static const char *mock_file_name(struct okv_mock_io *io,
                                  const struct okv_file *file)
{
    struct okv_mock_entry *entry = mock_entry(io, file);
    return entry != NULL ? entry->path : "";
}

static int mock_fires(struct okv_mock_io *io, enum okv_mock_op op,
                      size_t *out_partial);

/* Returns 1 when the injected failure fires for this call. Logs the call. */
static int mock_op_fails(struct okv_mock_io *io, enum okv_mock_op op,
                         const char *path, const char *target,
                         size_t *out_partial)
{
    int fails = mock_fires(io, op, out_partial);
    mock_log(io, op, path, target, fails);
    return fails;
}

static int mock_fires(struct okv_mock_io *io, enum okv_mock_op op,
                      size_t *out_partial)
{
    io->op_counts[op]++;
    if (!io->fail_armed[op]) {
        return 0;
    }
    if (io->fail_once[op]) {
        if (io->op_counts[op] != io->fail_call[op]) {
            return 0;
        }
        io->fail_armed[op] = 0;
    } else if (io->op_counts[op] < io->fail_call[op]) {
        return 0;
    }
    io->fired[op] = 1;
    if (out_partial != NULL) {
        *out_partial = io->fail_partial[op];
    }
    return 1;
}

static int mock_grow(struct okv_mock_entry *entry, size_t required)
{
    size_t capacity;
    unsigned char *grown;

    if (required <= entry->capacity) {
        return 1;
    }
    capacity = entry->capacity == 0 ? 64 : entry->capacity;
    while (capacity < required) {
        if (capacity > SIZE_MAX / 2) {
            capacity = required;
            break;
        }
        capacity *= 2;
    }
    grown = realloc(entry->data, capacity);
    if (grown == NULL) {
        return 0;
    }
    entry->data = grown;
    entry->capacity = capacity;
    return 1;
}

static int mock_write_bytes(struct okv_mock_entry *entry, uint64_t offset,
                            const unsigned char *buffer, size_t length)
{
    size_t start;
    size_t end;

    if (offset > (uint64_t)SIZE_MAX || length > SIZE_MAX - (size_t)offset) {
        return 0;
    }
    start = (size_t)offset;
    end = start + length;
    if (!mock_grow(entry, end)) {
        return 0;
    }
    if (start > entry->size) {
        memset(entry->data + entry->size, 0, start - entry->size);
    }
    if (length > 0) {
        memcpy(entry->data + start, buffer, length);
    }
    if (end > entry->size) {
        entry->size = end;
    }
    return 1;
}

static int mock_resize(struct okv_mock_entry *entry, uint64_t length)
{
    size_t new_size;

    if (length > (uint64_t)SIZE_MAX) {
        return 0;
    }
    new_size = (size_t)length;
    if (new_size > entry->size) {
        if (!mock_grow(entry, new_size)) {
            return 0;
        }
        memset(entry->data + entry->size, 0, new_size - entry->size);
    }
    entry->size = new_size;
    return 1;
}

static enum okv_status mock_open(void *context, const char *path,
                                 enum okv_open_mode mode,
                                 struct okv_file *out_file, int *out_created)
{
    struct okv_mock_io *io = context;
    size_t index;
    int created = 0;

    if (io == NULL || out_file == NULL || out_created == NULL ||
        !mock_path_fits(path)) {
        return OKV_INVALID_ARGUMENT;
    }
    out_file->native = -1;
    *out_created = 0;
    if (mock_op_fails(io, OKV_MOCK_OP_OPEN, path, NULL, NULL)) {
        return OKV_IO_ERROR;
    }

    index = mock_find(io, path);
    if (index == SIZE_MAX) {
        if (mode == OKV_OPEN_EXISTING) {
            return OKV_NOT_FOUND;
        }
        index = mock_free_slot(io);
        if (index == SIZE_MAX) {
            return OKV_IO_ERROR;
        }
        memset(&io->files[index], 0, sizeof(io->files[index]));
        io->files[index].used = 1;
        memcpy(io->files[index].path, path, strlen(path) + 1);
        io->files[index].mode =
            mode == OKV_OPEN_TRUNCATE ? OKV_MOCK_TEMP_MODE : OKV_MOCK_NEW_MODE;
        io->files[index].uid = OKV_MOCK_OWNER;
        io->files[index].gid = OKV_MOCK_OWNER;
        created = mode == OKV_OPEN_OR_CREATE;
    } else if (mode == OKV_OPEN_TRUNCATE) {
        /* Like unlink and create: the new file starts at the temp file mode. */
        if (!mock_resize(&io->files[index], 0)) {
            return OKV_IO_ERROR;
        }
        io->files[index].mode = OKV_MOCK_TEMP_MODE;
    }

    io->files[index].open_count++;
    out_file->native = (intptr_t)index;
    *out_created = created;
    return OKV_OK;
}

static enum okv_status mock_close(void *context, struct okv_file *file)
{
    struct okv_mock_io *io = context;
    struct okv_mock_entry *entry;
    int failed;

    if (io == NULL || file == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    failed = mock_op_fails(io, OKV_MOCK_OP_CLOSE, mock_file_name(io, file),
                           NULL, NULL);
    entry = mock_entry(io, file);
    if (entry != NULL && entry->open_count > 0) {
        entry->open_count--;
    }
    file->native = -1;
    return failed ? OKV_IO_ERROR : OKV_OK;
}

static enum okv_status mock_read_at(void *context, struct okv_file *file,
                                    uint64_t offset, unsigned char *buffer,
                                    size_t length, size_t *out_read)
{
    struct okv_mock_io *io = context;
    struct okv_mock_entry *entry;
    size_t available;
    size_t count;

    if (io == NULL || file == NULL || buffer == NULL || out_read == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    *out_read = 0;
    if (mock_op_fails(io, OKV_MOCK_OP_READ, mock_file_name(io, file), NULL,
                      NULL)) {
        return OKV_IO_ERROR;
    }
    entry = mock_entry(io, file);
    if (entry == NULL) {
        return OKV_IO_ERROR;
    }
    if (offset >= (uint64_t)entry->size) {
        return OKV_OK;
    }
    available = entry->size - (size_t)offset;
    count = length < available ? length : available;
    if (io->max_read_chunk > 0 && count > io->max_read_chunk) {
        count = io->max_read_chunk;
    }
    if (count > 0) {
        memcpy(buffer, entry->data + (size_t)offset, count);
    }
    *out_read = count;
    return OKV_OK;
}

static enum okv_status mock_write_all_at(void *context, struct okv_file *file,
                                         uint64_t offset,
                                         const unsigned char *buffer,
                                         size_t length)
{
    struct okv_mock_io *io = context;
    struct okv_mock_entry *entry;
    size_t partial = 0;

    if (io == NULL || file == NULL || (buffer == NULL && length > 0)) {
        return OKV_INVALID_ARGUMENT;
    }
    entry = mock_entry(io, file);
    if (mock_op_fails(io, OKV_MOCK_OP_WRITE, mock_file_name(io, file), NULL,
                      &partial)) {
        if (entry != NULL && partial > 0) {
            if (partial > length) {
                partial = length;
            }
            (void)mock_write_bytes(entry, offset, buffer, partial);
        }
        return OKV_IO_ERROR;
    }
    if (entry == NULL) {
        return OKV_IO_ERROR;
    }
    return mock_write_bytes(entry, offset, buffer, length) ? OKV_OK
                                                           : OKV_IO_ERROR;
}

static enum okv_status mock_sync(void *context, struct okv_file *file)
{
    struct okv_mock_io *io = context;

    if (io == NULL || file == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    if (mock_op_fails(io, OKV_MOCK_OP_SYNC, mock_file_name(io, file), NULL,
                      NULL)) {
        return OKV_IO_ERROR;
    }
    return mock_entry(io, file) != NULL ? OKV_OK : OKV_IO_ERROR;
}

static enum okv_status mock_truncate(void *context, struct okv_file *file,
                                     uint64_t length)
{
    struct okv_mock_io *io = context;
    struct okv_mock_entry *entry;

    if (io == NULL || file == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    if (mock_op_fails(io, OKV_MOCK_OP_TRUNCATE, mock_file_name(io, file), NULL,
                      NULL)) {
        return OKV_IO_ERROR;
    }
    entry = mock_entry(io, file);
    if (entry == NULL) {
        return OKV_IO_ERROR;
    }
    return mock_resize(entry, length) ? OKV_OK : OKV_IO_ERROR;
}

static enum okv_status mock_size(void *context, struct okv_file *file,
                                 uint64_t *out_size)
{
    struct okv_mock_io *io = context;
    struct okv_mock_entry *entry;

    if (io == NULL || file == NULL || out_size == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    if (mock_op_fails(io, OKV_MOCK_OP_SIZE, mock_file_name(io, file), NULL,
                      NULL)) {
        return OKV_IO_ERROR;
    }
    entry = mock_entry(io, file);
    if (entry == NULL) {
        return OKV_IO_ERROR;
    }
    *out_size = (uint64_t)entry->size;
    return OKV_OK;
}

static enum okv_status mock_replace(void *context, const char *from,
                                    const char *to)
{
    struct okv_mock_io *io = context;
    size_t from_index;
    size_t to_index;
    struct okv_mock_entry *source;
    struct okv_mock_entry *target;

    if (io == NULL || !mock_path_fits(from) || !mock_path_fits(to)) {
        return OKV_INVALID_ARGUMENT;
    }
    if (mock_op_fails(io, OKV_MOCK_OP_REPLACE, from, to, NULL)) {
        return OKV_IO_ERROR;
    }
    from_index = mock_find(io, from);
    if (from_index == SIZE_MAX) {
        return OKV_IO_ERROR;
    }
    if (strcmp(from, to) == 0) {
        return OKV_OK;
    }
    to_index = mock_find(io, to);
    if (to_index != SIZE_MAX && io->files[to_index].open_count > 0) {
        /* Windows semantics: an open target cannot be replaced. */
        return OKV_IO_ERROR;
    }
    if (to_index == SIZE_MAX) {
        to_index = mock_free_slot(io);
        if (to_index == SIZE_MAX) {
            return OKV_IO_ERROR;
        }
        memset(&io->files[to_index], 0, sizeof(io->files[to_index]));
        io->files[to_index].used = 1;
        memcpy(io->files[to_index].path, to, strlen(to) + 1);
    } else {
        free(io->files[to_index].data);
        io->files[to_index].data = NULL;
        io->files[to_index].size = 0;
        io->files[to_index].capacity = 0;
    }

    source = &io->files[from_index];
    target = &io->files[to_index];
    target->data = source->data;
    target->size = source->size;
    target->capacity = source->capacity;
    target->mode = source->mode;
    target->uid = source->uid;
    target->gid = source->gid;
    source->data = NULL;
    source->size = 0;
    source->capacity = 0;
    source->used = 0;
    source->open_count = 0;
    source->path[0] = '\0';
    return OKV_OK;
}

static enum okv_status mock_remove(void *context, const char *path)
{
    struct okv_mock_io *io = context;
    size_t index;

    if (io == NULL || !mock_path_fits(path)) {
        return OKV_INVALID_ARGUMENT;
    }
    if (mock_op_fails(io, OKV_MOCK_OP_REMOVE, path, NULL, NULL)) {
        return OKV_IO_ERROR;
    }
    index = mock_find(io, path);
    if (index == SIZE_MAX) {
        return OKV_IO_ERROR;
    }
    mock_entry_reset(&io->files[index]);
    return OKV_OK;
}

static enum okv_status mock_sync_parent(void *context, const char *path)
{
    struct okv_mock_io *io = context;

    if (io == NULL || path == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    return mock_op_fails(io, OKV_MOCK_OP_SYNC_PARENT, path, NULL, NULL)
               ? OKV_IO_ERROR
               : OKV_OK;
}

static enum okv_status
mock_get_attributes(void *context, struct okv_file *file,
                    struct okv_attributes *out_attributes)
{
    struct okv_mock_io *io = context;
    struct okv_mock_entry *entry;

    if (io == NULL || file == NULL || out_attributes == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    if (mock_op_fails(io, OKV_MOCK_OP_GET_ATTRIBUTES, mock_file_name(io, file),
                      NULL, NULL)) {
        return OKV_IO_ERROR;
    }
    entry = mock_entry(io, file);
    if (entry == NULL) {
        return OKV_IO_ERROR;
    }
    out_attributes->mode = entry->mode;
    out_attributes->uid = entry->uid;
    out_attributes->gid = entry->gid;
    return OKV_OK;
}

static enum okv_status
mock_set_attributes(void *context, struct okv_file *file,
                    const struct okv_attributes *attributes)
{
    struct okv_mock_io *io = context;
    struct okv_mock_entry *entry;

    if (io == NULL || file == NULL || attributes == NULL ||
        attributes->mode > 0777u) {
        return OKV_INVALID_ARGUMENT;
    }
    if (mock_op_fails(io, OKV_MOCK_OP_SET_ATTRIBUTES, mock_file_name(io, file),
                      NULL, NULL)) {
        return OKV_IO_ERROR;
    }
    entry = mock_entry(io, file);
    if (entry == NULL) {
        return OKV_IO_ERROR;
    }
    entry->mode = attributes->mode;
    entry->uid = attributes->uid;
    entry->gid = attributes->gid;
    return OKV_OK;
}

/* The mock has no symbolic links, so resolution returns the same path. */
static enum okv_status mock_resolve(void *context, const char *path,
                                    char **out_path)
{
    struct okv_mock_io *io = context;
    size_t length;
    char *copy;

    if (io == NULL || !mock_path_fits(path) || out_path == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    *out_path = NULL;
    if (mock_op_fails(io, OKV_MOCK_OP_RESOLVE, path, NULL, NULL)) {
        return OKV_IO_ERROR;
    }
    if (mock_find(io, path) == SIZE_MAX) {
        return OKV_IO_ERROR;
    }
    length = strlen(path);
    copy = malloc(length + 1);
    if (copy == NULL) {
        return OKV_OUT_OF_MEMORY;
    }
    memcpy(copy, path, length + 1);
    *out_path = copy;
    return OKV_OK;
}

void okv_mock_init(struct okv_mock_io *io)
{
    memset(io, 0, sizeof(*io));
    io->ops.context = io;
    io->ops.open = mock_open;
    io->ops.close = mock_close;
    io->ops.read_at = mock_read_at;
    io->ops.write_all_at = mock_write_all_at;
    io->ops.sync = mock_sync;
    io->ops.truncate = mock_truncate;
    io->ops.size = mock_size;
    io->ops.replace = mock_replace;
    io->ops.remove = mock_remove;
    io->ops.sync_parent = mock_sync_parent;
    io->ops.resolve = mock_resolve;
    io->ops.get_attributes = mock_get_attributes;
    io->ops.set_attributes = mock_set_attributes;
}

void okv_mock_destroy(struct okv_mock_io *io)
{
    for (size_t i = 0; i < (size_t)OKV_MOCK_MAX_FILES; i++) {
        mock_entry_reset(&io->files[i]);
    }
    memset(io, 0, sizeof(*io));
}

const struct okv_io_ops *okv_mock_ops(struct okv_mock_io *io)
{
    return &io->ops;
}

int okv_mock_set_file(struct okv_mock_io *io, const char *path,
                      const unsigned char *data, size_t size)
{
    size_t index;
    struct okv_mock_entry *entry;
    unsigned char *copy = NULL;

    if (io == NULL || !mock_path_fits(path) || (data == NULL && size > 0)) {
        return 0;
    }
    index = mock_find(io, path);
    if (index == SIZE_MAX) {
        index = mock_free_slot(io);
        if (index == SIZE_MAX) {
            return 0;
        }
    }
    if (size > 0) {
        copy = malloc(size);
        if (copy == NULL) {
            return 0;
        }
        memcpy(copy, data, size);
    }
    entry = &io->files[index];
    if (entry->used) {
        free(entry->data);
    } else {
        entry->open_count = 0;
        entry->mode = OKV_MOCK_NEW_MODE;
        entry->uid = OKV_MOCK_OWNER;
        entry->gid = OKV_MOCK_OWNER;
    }
    entry->used = 1;
    memcpy(entry->path, path, strlen(path) + 1);
    entry->data = copy;
    entry->size = size;
    entry->capacity = size;
    return 1;
}

int okv_mock_get_file(const struct okv_mock_io *io, const char *path,
                      const unsigned char **data, size_t *size)
{
    size_t index;

    if (io == NULL || path == NULL || data == NULL || size == NULL) {
        return 0;
    }
    index = mock_find(io, path);
    if (index == SIZE_MAX) {
        *data = NULL;
        *size = 0;
        return 0;
    }
    *data = io->files[index].data;
    *size = io->files[index].size;
    return 1;
}

int okv_mock_file_exists(const struct okv_mock_io *io, const char *path)
{
    return io != NULL && path != NULL && mock_find(io, path) != SIZE_MAX;
}

size_t okv_mock_file_count(const struct okv_mock_io *io)
{
    size_t count = 0;
    if (io == NULL) {
        return 0;
    }
    for (size_t i = 0; i < (size_t)OKV_MOCK_MAX_FILES; i++) {
        if (io->files[i].used) {
            count++;
        }
    }
    return count;
}

int okv_mock_get_mode(const struct okv_mock_io *io, const char *path,
                      uint32_t *out_mode)
{
    size_t index;

    if (io == NULL || path == NULL || out_mode == NULL) {
        return 0;
    }
    index = mock_find(io, path);
    if (index == SIZE_MAX) {
        return 0;
    }
    *out_mode = io->files[index].mode;
    return 1;
}

int okv_mock_set_mode(struct okv_mock_io *io, const char *path, uint32_t mode)
{
    size_t index;

    if (io == NULL || path == NULL || mode > 0777u) {
        return 0;
    }
    index = mock_find(io, path);
    if (index == SIZE_MAX) {
        return 0;
    }
    io->files[index].mode = mode;
    return 1;
}

unsigned okv_mock_open_count(const struct okv_mock_io *io, const char *path)
{
    size_t index = mock_find(io, path);
    return index == SIZE_MAX ? 0 : io->files[index].open_count;
}

void okv_mock_fail_on(struct okv_mock_io *io, enum okv_mock_op op,
                      unsigned long call_number, size_t partial_write_bytes,
                      int once)
{
    if ((int)op < 0 || (int)op >= (int)OKV_MOCK_OP_COUNT) {
        return;
    }
    io->op_counts[op] = 0;
    io->fail_armed[op] = 1;
    io->fail_call[op] = call_number;
    io->fail_partial[op] = partial_write_bytes;
    io->fail_once[op] = once;
    io->fired[op] = 0;
}

void okv_mock_clear_failures(struct okv_mock_io *io)
{
    for (size_t i = 0; i < (size_t)OKV_MOCK_OP_COUNT; i++) {
        io->fail_armed[i] = 0;
        io->fail_call[i] = 0;
        io->fail_partial[i] = 0;
        io->fail_once[i] = 0;
        io->fired[i] = 0;
    }
}

void okv_mock_log_start(struct okv_mock_io *io)
{
    io->log_enabled = 1;
    io->log_count = 0;
    io->log_overflow = 0;
}

size_t okv_mock_log_count(const struct okv_mock_io *io)
{
    return io->log_count;
}

const struct okv_mock_log_entry *okv_mock_log_at(const struct okv_mock_io *io,
                                                 size_t index)
{
    return index < io->log_count ? &io->log[index] : NULL;
}

int okv_mock_log_overflowed(const struct okv_mock_io *io)
{
    return io->log_overflow;
}

int okv_mock_fired(const struct okv_mock_io *io, enum okv_mock_op op)

{
    return io->fired[op];
}

void okv_mock_reset_counts(struct okv_mock_io *io)
{
    for (size_t i = 0; i < (size_t)OKV_MOCK_OP_COUNT; i++) {
        io->op_counts[i] = 0;
    }
}

unsigned long okv_mock_call_count(const struct okv_mock_io *io,
                                  enum okv_mock_op op)
{
    return io->op_counts[op];
}

void okv_mock_set_max_read_chunk(struct okv_mock_io *io, size_t chunk)
{
    io->max_read_chunk = chunk;
}
