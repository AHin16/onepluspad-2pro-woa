// ARM64 PE relocation anchor + MSVC byteswap helpers for Clang cross-compilation
typedef struct _ERHAI_ANCHOR {
    const void *Self;
} ERHAI_ANCHOR;

const ERHAI_ANCHOR ErhaiRelocAnchor = { &ErhaiRelocAnchor };

unsigned short _byteswap_ushort(unsigned short x) {
    return (unsigned short)__builtin_bswap16(x);
}

unsigned long _byteswap_ulong(unsigned long x) {
    return (unsigned long)__builtin_bswap32(x);
}

unsigned long long _byteswap_uint64(unsigned long long x) {
    return (unsigned long long)__builtin_bswap64(x);
}
