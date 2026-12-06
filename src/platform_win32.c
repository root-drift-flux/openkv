#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif /* WIN32_LEAN_AND_MEAN */

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "openkv_internal.h"

/* Converts a UTF-8 path to a newly allocated UTF-16 string. Caller frees it. */
static wchar_t *okv_utf8_to_wide(const char *path)
{
    size_t length;
    int input_length;
    int needed;
    size_t wide_count;
    wchar_t *wide;

    if (path == NULL) {
        return NULL;
    }
    length = strlen(path);
    if (length == 0 || length > (size_t)INT_MAX) {
        return NULL;
    }
    input_length = (int)length;
    needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path,
                                 input_length, NULL, 0);
    if (needed <= 0) {
        return NULL;
    }
    wide_count = (size_t)needed + 1;
    wide = malloc(wide_count * sizeof(wchar_t));
    if (wide == NULL) {
        return NULL;
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, input_length,
                            wide, needed) != needed) {
        free(wide);
        return NULL;
    }
    wide[needed] = L'\0';
    return wide;
}

/*
 * Converts a UTF-16 string to a newly allocated UTF-8 string. Caller frees it.
 * length counts wide characters and excludes the terminator.
 */
static enum okv_status okv_wide_to_utf8(const wchar_t *wide, int length,
                                        char **out_utf8)
{
    int bytes;
    char *utf8;

    *out_utf8 = NULL;
    bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, length,
                                NULL, 0, NULL, NULL);
    if (bytes <= 0) {
        return OKV_IO_ERROR;
    }
    utf8 = malloc((size_t)bytes + 1);
    if (utf8 == NULL) {
        return OKV_OUT_OF_MEMORY;
    }
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, length, utf8,
                            bytes, NULL, NULL) != bytes) {
        free(utf8);
        return OKV_IO_ERROR;
    }
    utf8[bytes] = '\0';
    *out_utf8 = utf8;
    return OKV_OK;
}

static HANDLE okv_win32_handle(const struct okv_file *file)
{
    return (HANDLE)file->native;
}

/* Only disk files are stores. Pipes, character devices, and others fail. */
static enum okv_status okv_win32_require_disk(HANDLE handle)
{
    return GetFileType(handle) == FILE_TYPE_DISK ? OKV_OK : OKV_IO_ERROR;
}

static enum okv_status okv_win32_open(void *context, const char *path,
                                      enum okv_open_mode mode,
                                      struct okv_file *out_file,
                                      int *out_created)
{
    wchar_t *wide_path;
    HANDLE handle = INVALID_HANDLE_VALUE;
    DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    int created = 0;
    enum okv_status status = OKV_IO_ERROR;

    (void)context;
    if (path == NULL || out_file == NULL || out_created == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    out_file->native = (intptr_t)INVALID_HANDLE_VALUE;
    *out_created = 0;

    wide_path = okv_utf8_to_wide(path);
    if (wide_path == NULL) {
        return OKV_IO_ERROR;
    }

    if (mode == OKV_OPEN_EXISTING) {
        handle = CreateFileW(wide_path, GENERIC_READ | GENERIC_WRITE, share,
                             NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (handle == INVALID_HANDLE_VALUE) {
            DWORD error = GetLastError();
            status =
                (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
                    ? OKV_NOT_FOUND
                    : OKV_IO_ERROR;
            goto out;
        }
    } else if (mode == OKV_OPEN_TRUNCATE) {
        /* Remove a leftover entry first; CREATE_NEW never reuses one. */
        (void)DeleteFileW(wide_path);
        handle = CreateFileW(wide_path, GENERIC_READ | GENERIC_WRITE, share,
                             NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (handle == INVALID_HANDLE_VALUE) {
            goto out;
        }
    } else {
        handle = CreateFileW(wide_path, GENERIC_READ | GENERIC_WRITE, share,
                             NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (handle != INVALID_HANDLE_VALUE) {
            created = 1;
        } else if (GetLastError() == ERROR_FILE_EXISTS) {
            handle =
                CreateFileW(wide_path, GENERIC_READ | GENERIC_WRITE, share,
                            NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
            if (handle == INVALID_HANDLE_VALUE) {
                goto out;
            }
        } else {
            goto out;
        }
    }
    free(wide_path);

    if (okv_win32_require_disk(handle) != OKV_OK) {
        (void)CloseHandle(handle);
        return OKV_IO_ERROR;
    }
    out_file->native = (intptr_t)handle;
    *out_created = created;
    return OKV_OK;

out:
    free(wide_path);
    return status;
}

static enum okv_status okv_win32_close(void *context, struct okv_file *file)
{
    (void)context;
    if (file == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    if (CloseHandle(okv_win32_handle(file)) == 0) {
        return OKV_IO_ERROR;
    }
    file->native = (intptr_t)INVALID_HANDLE_VALUE;
    return OKV_OK;
}

static enum okv_status okv_win32_read_at(void *context, struct okv_file *file,
                                         uint64_t offset, unsigned char *buffer,
                                         size_t length, size_t *out_read)
{
    size_t total = 0;

    (void)context;
    if (file == NULL || buffer == NULL || out_read == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    *out_read = 0;
    while (total < length) {
        size_t remaining = length - total;
        DWORD chunk =
            remaining > (size_t)UINT32_MAX ? UINT32_MAX : (DWORD)remaining;
        uint64_t position = offset + (uint64_t)total;
        OVERLAPPED overlapped;
        DWORD got = 0;

        memset(&overlapped, 0, sizeof(overlapped));
        overlapped.Offset = (DWORD)(position & UINT32_C(0xFFFFFFFF));
        overlapped.OffsetHigh = (DWORD)(position >> 32);
        if (ReadFile(okv_win32_handle(file), buffer + total, chunk, &got,
                     &overlapped) == 0) {
            if (GetLastError() == ERROR_HANDLE_EOF) {
                break;
            }
            return OKV_IO_ERROR;
        }
        if (got == 0) {
            break;
        }
        total += (size_t)got;
    }
    *out_read = total;
    return OKV_OK;
}

static enum okv_status
okv_win32_write_all_at(void *context, struct okv_file *file, uint64_t offset,
                       const unsigned char *buffer, size_t length)
{
    size_t total = 0;

    (void)context;
    if (file == NULL || (buffer == NULL && length > 0)) {
        return OKV_INVALID_ARGUMENT;
    }
    while (total < length) {
        size_t remaining = length - total;
        DWORD chunk =
            remaining > (size_t)UINT32_MAX ? UINT32_MAX : (DWORD)remaining;
        uint64_t position = offset + (uint64_t)total;
        OVERLAPPED overlapped;
        DWORD written = 0;

        memset(&overlapped, 0, sizeof(overlapped));
        overlapped.Offset = (DWORD)(position & UINT32_C(0xFFFFFFFF));
        overlapped.OffsetHigh = (DWORD)(position >> 32);
        if (WriteFile(okv_win32_handle(file), buffer + total, chunk, &written,
                      &overlapped) == 0) {
            return OKV_IO_ERROR;
        }
        if (written == 0) {
            return OKV_IO_ERROR;
        }
        total += (size_t)written;
    }
    return OKV_OK;
}

static enum okv_status okv_win32_sync(void *context, struct okv_file *file)
{
    (void)context;
    if (file == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    return FlushFileBuffers(okv_win32_handle(file)) != 0 ? OKV_OK
                                                         : OKV_IO_ERROR;
}

static enum okv_status okv_win32_truncate(void *context, struct okv_file *file,
                                          uint64_t length)
{
    LARGE_INTEGER position;

    (void)context;
    if (file == NULL || length > (uint64_t)INT64_MAX) {
        return OKV_INVALID_ARGUMENT;
    }
    position.QuadPart = (LONGLONG)length;
    if (SetFilePointerEx(okv_win32_handle(file), position, NULL, FILE_BEGIN) ==
        0) {
        return OKV_IO_ERROR;
    }
    return SetEndOfFile(okv_win32_handle(file)) != 0 ? OKV_OK : OKV_IO_ERROR;
}

static enum okv_status okv_win32_size(void *context, struct okv_file *file,
                                      uint64_t *out_size)
{
    LARGE_INTEGER size;

    (void)context;
    if (file == NULL || out_size == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    if (GetFileSizeEx(okv_win32_handle(file), &size) == 0 ||
        size.QuadPart < 0) {
        return OKV_IO_ERROR;
    }
    *out_size = (uint64_t)size.QuadPart;
    return OKV_OK;
}

static enum okv_status okv_win32_replace(void *context, const char *from,
                                         const char *to)
{
    wchar_t *wide_from;
    wchar_t *wide_to;
    BOOL ok;

    (void)context;
    if (from == NULL || to == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    wide_from = okv_utf8_to_wide(from);
    wide_to = okv_utf8_to_wide(to);
    if (wide_from == NULL || wide_to == NULL) {
        free(wide_from);
        free(wide_to);
        return OKV_IO_ERROR;
    }
    ok = MoveFileExW(wide_from, wide_to,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    free(wide_from);
    free(wide_to);
    return ok != 0 ? OKV_OK : OKV_IO_ERROR;
}

static enum okv_status okv_win32_remove(void *context, const char *path)
{
    wchar_t *wide_path;
    BOOL ok;

    (void)context;
    if (path == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    wide_path = okv_utf8_to_wide(path);
    if (wide_path == NULL) {
        return OKV_IO_ERROR;
    }
    ok = DeleteFileW(wide_path);
    free(wide_path);
    return ok != 0 ? OKV_OK : OKV_IO_ERROR;
}

static enum okv_status okv_win32_sync_parent(void *context, const char *path)
{
    (void)context;
    if (path == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    /*
     * Directory flushing is not portable on Windows. MoveFileExW with
     * MOVEFILE_WRITE_THROUGH provides the replacement durability guarantee,
     * and creation durability relies on FlushFileBuffers of the new file.
     */
    return OKV_OK;
}

/*
 * Makes the path absolute with GetFullPathNameW. Unlike POSIX realpath this
 * does not resolve symbolic links or junctions.
 */
static enum okv_status okv_win32_resolve(void *context, const char *path,
                                         char **out_path)
{
    wchar_t *wide;
    wchar_t *full;
    DWORD needed;
    DWORD written;
    enum okv_status status;

    (void)context;
    if (path == NULL || out_path == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    *out_path = NULL;
    wide = okv_utf8_to_wide(path);
    if (wide == NULL) {
        return OKV_IO_ERROR;
    }
    needed = GetFullPathNameW(wide, 0, NULL, NULL);
    if (needed == 0) {
        free(wide);
        return OKV_IO_ERROR;
    }
    full = malloc((size_t)needed * sizeof(wchar_t));
    if (full == NULL) {
        free(wide);
        return OKV_OUT_OF_MEMORY;
    }
    written = GetFullPathNameW(wide, needed, full, NULL);
    free(wide);
    if (written == 0 || written >= needed || written > (DWORD)INT_MAX) {
        free(full);
        return OKV_IO_ERROR;
    }

    status = okv_wide_to_utf8(full, (int)written, out_path);
    free(full);
    return status;
}

/*
 * Windows ACLs are not copied. The compacted file gets the ACL it inherits from
 * its directory. Reads report zero and applies do nothing.
 */
static enum okv_status
okv_win32_get_attributes(void *context, struct okv_file *file,
                         struct okv_attributes *out_attributes)
{
    (void)context;
    if (file == NULL || out_attributes == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    out_attributes->mode = 0;
    out_attributes->uid = 0;
    out_attributes->gid = 0;
    return OKV_OK;
}

static enum okv_status
okv_win32_set_attributes(void *context, struct okv_file *file,
                         const struct okv_attributes *attributes)
{
    (void)context;
    if (file == NULL || attributes == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    return OKV_OK;
}

static const struct okv_io_ops okv_platform_win32_ops = {
    NULL,
    okv_win32_open,
    okv_win32_close,
    okv_win32_read_at,
    okv_win32_write_all_at,
    okv_win32_sync,
    okv_win32_truncate,
    okv_win32_size,
    okv_win32_replace,
    okv_win32_remove,
    okv_win32_sync_parent,
    okv_win32_resolve,
    okv_win32_get_attributes,
    okv_win32_set_attributes,
};

const struct okv_io_ops *okv_platform_io_ops(void)
{
    return &okv_platform_win32_ops;
}
