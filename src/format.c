#include <limits.h>
#include <stdint.h>
#include <string.h>

#include "openkv_internal.h"

#if CHAR_BIT != 8
#error "openkv requires 8-bit bytes"
#endif

#if !defined(UINT64_MAX)
#error "openkv requires an exact 64-bit unsigned integer type"
#endif

#if !defined(INT32_MAX) || INT_MAX != 2147483647
#error "openkv requires 32-bit signed int values"
#endif

/* File magic shared by the header writer and the header validator. */
static const unsigned char okv_magic[8] = { 'O', 'P', 'E', 'N',
                                            'K', 'V', '0', '1' };

static const uint32_t okv_crc32_table[256] = {
    UINT32_C(0x00000000), UINT32_C(0x77073096), UINT32_C(0xee0e612c),
    UINT32_C(0x990951ba), UINT32_C(0x076dc419), UINT32_C(0x706af48f),
    UINT32_C(0xe963a535), UINT32_C(0x9e6495a3), UINT32_C(0x0edb8832),
    UINT32_C(0x79dcb8a4), UINT32_C(0xe0d5e91e), UINT32_C(0x97d2d988),
    UINT32_C(0x09b64c2b), UINT32_C(0x7eb17cbd), UINT32_C(0xe7b82d07),
    UINT32_C(0x90bf1d91), UINT32_C(0x1db71064), UINT32_C(0x6ab020f2),
    UINT32_C(0xf3b97148), UINT32_C(0x84be41de), UINT32_C(0x1adad47d),
    UINT32_C(0x6ddde4eb), UINT32_C(0xf4d4b551), UINT32_C(0x83d385c7),
    UINT32_C(0x136c9856), UINT32_C(0x646ba8c0), UINT32_C(0xfd62f97a),
    UINT32_C(0x8a65c9ec), UINT32_C(0x14015c4f), UINT32_C(0x63066cd9),
    UINT32_C(0xfa0f3d63), UINT32_C(0x8d080df5), UINT32_C(0x3b6e20c8),
    UINT32_C(0x4c69105e), UINT32_C(0xd56041e4), UINT32_C(0xa2677172),
    UINT32_C(0x3c03e4d1), UINT32_C(0x4b04d447), UINT32_C(0xd20d85fd),
    UINT32_C(0xa50ab56b), UINT32_C(0x35b5a8fa), UINT32_C(0x42b2986c),
    UINT32_C(0xdbbbc9d6), UINT32_C(0xacbcf940), UINT32_C(0x32d86ce3),
    UINT32_C(0x45df5c75), UINT32_C(0xdcd60dcf), UINT32_C(0xabd13d59),
    UINT32_C(0x26d930ac), UINT32_C(0x51de003a), UINT32_C(0xc8d75180),
    UINT32_C(0xbfd06116), UINT32_C(0x21b4f4b5), UINT32_C(0x56b3c423),
    UINT32_C(0xcfba9599), UINT32_C(0xb8bda50f), UINT32_C(0x2802b89e),
    UINT32_C(0x5f058808), UINT32_C(0xc60cd9b2), UINT32_C(0xb10be924),
    UINT32_C(0x2f6f7c87), UINT32_C(0x58684c11), UINT32_C(0xc1611dab),
    UINT32_C(0xb6662d3d), UINT32_C(0x76dc4190), UINT32_C(0x01db7106),
    UINT32_C(0x98d220bc), UINT32_C(0xefd5102a), UINT32_C(0x71b18589),
    UINT32_C(0x06b6b51f), UINT32_C(0x9fbfe4a5), UINT32_C(0xe8b8d433),
    UINT32_C(0x7807c9a2), UINT32_C(0x0f00f934), UINT32_C(0x9609a88e),
    UINT32_C(0xe10e9818), UINT32_C(0x7f6a0dbb), UINT32_C(0x086d3d2d),
    UINT32_C(0x91646c97), UINT32_C(0xe6635c01), UINT32_C(0x6b6b51f4),
    UINT32_C(0x1c6c6162), UINT32_C(0x856530d8), UINT32_C(0xf262004e),
    UINT32_C(0x6c0695ed), UINT32_C(0x1b01a57b), UINT32_C(0x8208f4c1),
    UINT32_C(0xf50fc457), UINT32_C(0x65b0d9c6), UINT32_C(0x12b7e950),
    UINT32_C(0x8bbeb8ea), UINT32_C(0xfcb9887c), UINT32_C(0x62dd1ddf),
    UINT32_C(0x15da2d49), UINT32_C(0x8cd37cf3), UINT32_C(0xfbd44c65),
    UINT32_C(0x4db26158), UINT32_C(0x3ab551ce), UINT32_C(0xa3bc0074),
    UINT32_C(0xd4bb30e2), UINT32_C(0x4adfa541), UINT32_C(0x3dd895d7),
    UINT32_C(0xa4d1c46d), UINT32_C(0xd3d6f4fb), UINT32_C(0x4369e96a),
    UINT32_C(0x346ed9fc), UINT32_C(0xad678846), UINT32_C(0xda60b8d0),
    UINT32_C(0x44042d73), UINT32_C(0x33031de5), UINT32_C(0xaa0a4c5f),
    UINT32_C(0xdd0d7cc9), UINT32_C(0x5005713c), UINT32_C(0x270241aa),
    UINT32_C(0xbe0b1010), UINT32_C(0xc90c2086), UINT32_C(0x5768b525),
    UINT32_C(0x206f85b3), UINT32_C(0xb966d409), UINT32_C(0xce61e49f),
    UINT32_C(0x5edef90e), UINT32_C(0x29d9c998), UINT32_C(0xb0d09822),
    UINT32_C(0xc7d7a8b4), UINT32_C(0x59b33d17), UINT32_C(0x2eb40d81),
    UINT32_C(0xb7bd5c3b), UINT32_C(0xc0ba6cad), UINT32_C(0xedb88320),
    UINT32_C(0x9abfb3b6), UINT32_C(0x03b6e20c), UINT32_C(0x74b1d29a),
    UINT32_C(0xead54739), UINT32_C(0x9dd277af), UINT32_C(0x04db2615),
    UINT32_C(0x73dc1683), UINT32_C(0xe3630b12), UINT32_C(0x94643b84),
    UINT32_C(0x0d6d6a3e), UINT32_C(0x7a6a5aa8), UINT32_C(0xe40ecf0b),
    UINT32_C(0x9309ff9d), UINT32_C(0x0a00ae27), UINT32_C(0x7d079eb1),
    UINT32_C(0xf00f9344), UINT32_C(0x8708a3d2), UINT32_C(0x1e01f268),
    UINT32_C(0x6906c2fe), UINT32_C(0xf762575d), UINT32_C(0x806567cb),
    UINT32_C(0x196c3671), UINT32_C(0x6e6b06e7), UINT32_C(0xfed41b76),
    UINT32_C(0x89d32be0), UINT32_C(0x10da7a5a), UINT32_C(0x67dd4acc),
    UINT32_C(0xf9b9df6f), UINT32_C(0x8ebeeff9), UINT32_C(0x17b7be43),
    UINT32_C(0x60b08ed5), UINT32_C(0xd6d6a3e8), UINT32_C(0xa1d1937e),
    UINT32_C(0x38d8c2c4), UINT32_C(0x4fdff252), UINT32_C(0xd1bb67f1),
    UINT32_C(0xa6bc5767), UINT32_C(0x3fb506dd), UINT32_C(0x48b2364b),
    UINT32_C(0xd80d2bda), UINT32_C(0xaf0a1b4c), UINT32_C(0x36034af6),
    UINT32_C(0x41047a60), UINT32_C(0xdf60efc3), UINT32_C(0xa867df55),
    UINT32_C(0x316e8eef), UINT32_C(0x4669be79), UINT32_C(0xcb61b38c),
    UINT32_C(0xbc66831a), UINT32_C(0x256fd2a0), UINT32_C(0x5268e236),
    UINT32_C(0xcc0c7795), UINT32_C(0xbb0b4703), UINT32_C(0x220216b9),
    UINT32_C(0x5505262f), UINT32_C(0xc5ba3bbe), UINT32_C(0xb2bd0b28),
    UINT32_C(0x2bb45a92), UINT32_C(0x5cb36a04), UINT32_C(0xc2d7ffa7),
    UINT32_C(0xb5d0cf31), UINT32_C(0x2cd99e8b), UINT32_C(0x5bdeae1d),
    UINT32_C(0x9b64c2b0), UINT32_C(0xec63f226), UINT32_C(0x756aa39c),
    UINT32_C(0x026d930a), UINT32_C(0x9c0906a9), UINT32_C(0xeb0e363f),
    UINT32_C(0x72076785), UINT32_C(0x05005713), UINT32_C(0x95bf4a82),
    UINT32_C(0xe2b87a14), UINT32_C(0x7bb12bae), UINT32_C(0x0cb61b38),
    UINT32_C(0x92d28e9b), UINT32_C(0xe5d5be0d), UINT32_C(0x7cdcefb7),
    UINT32_C(0x0bdbdf21), UINT32_C(0x86d3d2d4), UINT32_C(0xf1d4e242),
    UINT32_C(0x68ddb3f8), UINT32_C(0x1fda836e), UINT32_C(0x81be16cd),
    UINT32_C(0xf6b9265b), UINT32_C(0x6fb077e1), UINT32_C(0x18b74777),
    UINT32_C(0x88085ae6), UINT32_C(0xff0f6a70), UINT32_C(0x66063bca),
    UINT32_C(0x11010b5c), UINT32_C(0x8f659eff), UINT32_C(0xf862ae69),
    UINT32_C(0x616bffd3), UINT32_C(0x166ccf45), UINT32_C(0xa00ae278),
    UINT32_C(0xd70dd2ee), UINT32_C(0x4e048354), UINT32_C(0x3903b3c2),
    UINT32_C(0xa7672661), UINT32_C(0xd06016f7), UINT32_C(0x4969474d),
    UINT32_C(0x3e6e77db), UINT32_C(0xaed16a4a), UINT32_C(0xd9d65adc),
    UINT32_C(0x40df0b66), UINT32_C(0x37d83bf0), UINT32_C(0xa9bcae53),
    UINT32_C(0xdebb9ec5), UINT32_C(0x47b2cf7f), UINT32_C(0x30b5ffe9),
    UINT32_C(0xbdbdf21c), UINT32_C(0xcabac28a), UINT32_C(0x53b39330),
    UINT32_C(0x24b4a3a6), UINT32_C(0xbad03605), UINT32_C(0xcdd70693),
    UINT32_C(0x54de5729), UINT32_C(0x23d967bf), UINT32_C(0xb3667a2e),
    UINT32_C(0xc4614ab8), UINT32_C(0x5d681b02), UINT32_C(0x2a6f2b94),
    UINT32_C(0xb40bbe37), UINT32_C(0xc30c8ea1), UINT32_C(0x5a05df1b),
    UINT32_C(0x2d02ef8d),
};

uint32_t okv_crc32_init(void)
{
    return UINT32_C(0xFFFFFFFF);
}

uint32_t okv_crc32_update(uint32_t crc, const void *data, size_t length)
{
    const unsigned char *bytes = data;
    for (size_t i = 0; i < length; i++) {
        crc = okv_crc32_table[(crc ^ bytes[i]) & UINT32_C(0xFF)] ^ (crc >> 8);
    }
    return crc;
}

uint32_t okv_crc32_final(uint32_t crc)
{
    return crc ^ UINT32_C(0xFFFFFFFF);
}

/* CRC-32 with the IEEE 802.3 polynomial, as zlib's crc32() computes it. */
uint32_t okv_crc32(const void *data, size_t length)
{
    return okv_crc32_final(okv_crc32_update(okv_crc32_init(), data, length));
}

void okv_encode_u32le(unsigned char out[4], uint32_t value)
{
    out[0] = (unsigned char)(value & UINT32_C(0xFF));
    out[1] = (unsigned char)((value >> 8) & UINT32_C(0xFF));
    out[2] = (unsigned char)((value >> 16) & UINT32_C(0xFF));
    out[3] = (unsigned char)((value >> 24) & UINT32_C(0xFF));
}

uint32_t okv_decode_u32le(const unsigned char in[4])
{
    return ((uint32_t)in[0]) | ((uint32_t)in[1] << 8) |
           ((uint32_t)in[2] << 16) | ((uint32_t)in[3] << 24);
}

void okv_encode_header(unsigned char out[OKV_HEADER_SIZE])
{
    memcpy(out, okv_magic, sizeof(okv_magic));
    okv_encode_u32le(out + 8, (uint32_t)OKV_FORMAT_VERSION);
    out[12] = (unsigned char)OKV_HEADER_FLAGS;
}

int okv_header_is_valid(const unsigned char in[OKV_HEADER_SIZE])
{
    return memcmp(in, okv_magic, sizeof(okv_magic)) == 0 &&
           okv_decode_u32le(in + 8) == (uint32_t)OKV_FORMAT_VERSION &&
           in[12] == (unsigned char)OKV_HEADER_FLAGS;
}

static int32_t okv_decode_i32(uint32_t raw)
{
    if (raw <= (uint32_t)INT32_MAX) {
        return (int32_t)raw;
    }
    return -1 - (int32_t)(UINT32_MAX - raw);
}

enum okv_status okv_record_total_size(uint32_t key_len, size_t *out_size)
{
    if (out_size == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    if (key_len > (uint32_t)OKV_MAX_KEY_LENGTH) {
        return OKV_CORRUPT;
    }
    uint64_t total = (uint64_t)OKV_RECORD_PREFIX_SIZE + (uint64_t)key_len +
                     (uint64_t)OKV_RECORD_CRC_SIZE;
    if (total > (uint64_t)SIZE_MAX) {
        return OKV_CAPACITY_OVERFLOW;
    }
    *out_size = (size_t)total;
    return OKV_OK;
}

enum okv_status okv_encode_record(unsigned char *out, size_t capacity,
                                  uint8_t type, const char *key,
                                  uint32_t key_len, int32_t value,
                                  size_t *out_size)
{
    if (out == NULL || key == NULL || out_size == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    if (type != OKV_RECORD_TYPE_PUT && type != OKV_RECORD_TYPE_REMOVE) {
        return OKV_INVALID_ARGUMENT;
    }
    if (type == OKV_RECORD_TYPE_REMOVE && value != 0) {
        return OKV_INVALID_ARGUMENT;
    }
    if (key_len > (uint32_t)OKV_MAX_KEY_LENGTH) {
        return OKV_CAPACITY_OVERFLOW;
    }
    size_t total = 0;
    enum okv_status status = okv_record_total_size(key_len, &total);
    if (status != OKV_OK) {
        return status;
    }
    if (capacity < total) {
        return OKV_CAPACITY_OVERFLOW;
    }

    out[0] = type;
    okv_encode_u32le(out + 1, key_len);
    okv_encode_u32le(out + 5, (uint32_t)value);
    if (key_len > 0) {
        memcpy(out + OKV_RECORD_PREFIX_SIZE, key, key_len);
    }
    uint32_t crc = okv_crc32(out, OKV_RECORD_PREFIX_SIZE + (size_t)key_len);
    okv_encode_u32le(out + OKV_RECORD_PREFIX_SIZE + key_len, crc);
    *out_size = total;
    return OKV_OK;
}

enum okv_status
okv_decode_record_prefix(const unsigned char in[OKV_RECORD_PREFIX_SIZE],
                         struct okv_record_info *out)
{
    if (in == NULL || out == NULL) {
        return OKV_INVALID_ARGUMENT;
    }
    uint8_t type = in[0];
    uint32_t key_len = okv_decode_u32le(in + 1);
    uint32_t raw_value = okv_decode_u32le(in + 5);
    if (type != OKV_RECORD_TYPE_PUT && type != OKV_RECORD_TYPE_REMOVE) {
        return OKV_CORRUPT;
    }
    if (key_len > (uint32_t)OKV_MAX_KEY_LENGTH) {
        return OKV_CORRUPT;
    }
    if (type == OKV_RECORD_TYPE_REMOVE && raw_value != 0) {
        return OKV_CORRUPT;
    }
    out->type = type;
    out->key_len = key_len;
    out->value = okv_decode_i32(raw_value);
    return OKV_OK;
}
