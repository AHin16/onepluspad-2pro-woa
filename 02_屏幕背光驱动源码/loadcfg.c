// Minimal IMAGE_LOAD_CONFIG_DIRECTORY64 + .reloc anchor + interlocked stubs for vhfkm.lib on ARM64
typedef unsigned long long u64;
extern u64 __security_cookie;

const struct {
    unsigned int Size;
    unsigned int pad[21];
    u64 *SecurityCookie;
    unsigned char rest[0x148 - 0x60];
} _load_config_used = { 0x148, { 0 }, &__security_cookie, { 0 } };

void * const ErhaiRelocAnchor = (void *)&_load_config_used;

long erhai_ice(volatile long *dest, long exch, long comp) __asm__("_InterlockedCompareExchange");
long erhai_ice(volatile long *dest, long exch, long comp) {
    long expected = comp;
    __atomic_compare_exchange_n(dest, &expected, exch, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return expected;
}

long erhai_ix(volatile long *dest, long val) __asm__("_InterlockedExchange");
long erhai_ix(volatile long *dest, long val) {
    return __atomic_exchange_n(dest, val, __ATOMIC_SEQ_CST);
}

long erhai_idec(volatile long *dest) __asm__("_InterlockedDecrement");
long erhai_idec(volatile long *dest) {
    return __atomic_sub_fetch(dest, 1, __ATOMIC_SEQ_CST);
}

_Static_assert(sizeof(_load_config_used) == 0x148, "load config size");
_Static_assert(__builtin_offsetof(__typeof__(_load_config_used), SecurityCookie) == 0x58, "cookie offset");
