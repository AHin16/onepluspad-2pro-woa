#pragma once
/* Windows ARM64 内核态 SPMI PMIC Arbiter v7 最小通道原语（供 PmicAdc.h 使用） */
#include <stdint.h>
#include <ntifs.h>

namespace pianospmi {

constexpr uint32_t kCmd = 0x00, kStatus = 0x08, kWdata0 = 0x10, kWdata1 = 0x14, kRdata0 = 0x18, kRdata1 = 0x1c;
constexpr uint32_t kDone = 1u << 0, kFailure = 1u << 1, kDenied = 1u << 2, kDropped = 1u << 3, kErrors = 0xeu;
constexpr uint32_t kOpExtWriteL = 0, kOpExtReadL = 1;
constexpr unsigned kPollUs = 1000;
constexpr unsigned kDrainUs = 5000;
constexpr unsigned kRetries = 4, kRetryGapUs = 500;

enum class Result : uint8_t { ok, error, timeout };

constexpr uint32_t command(uint32_t opcode, uint8_t reg, unsigned bytes) {
    return (opcode << 27) | (uint32_t(reg) << 4) | (bytes - 1);
}
constexpr bool validRange(uint8_t reg, unsigned bytes) {
    return bytes >= 1 && bytes <= 8 && unsigned(reg) + bytes <= 0x100;
}

template <class Rd, class Delay>
Result poll(Rd &rd, Delay &delayUs, uint32_t *status) {
    uint32_t st = 0;
    for (unsigned i = 0; i < kPollUs; ++i) {
        st = rd(kStatus);
        if (st & kDone) {
            *status = st;
            return (st & kErrors) ? Result::error : Result::ok;
        }
        delayUs(1u);
    }
    *status = st;
    for (unsigned i = 0; i < kDrainUs && !(rd(kStatus) & kDone); ++i) delayUs(1u);
    return Result::timeout;
}

template <class Rd, class Wr, class Delay>
Result readOnce(Rd &rd, Wr &wr, Delay &delayUs, uint8_t reg, uint8_t *value, unsigned bytes, uint32_t *status) {
    uint32_t st = 0, lo = 0, hi = 0;
    if (!value || !validRange(reg, bytes)) {
        if (status) *status = 0;
        return Result::error;
    }
    KIRQL oldIrql;
    KeRaiseIrql(DISPATCH_LEVEL, &oldIrql);
    wr(kCmd, command(kOpExtReadL, reg, bytes));
    Result r = poll(rd, delayUs, &st);
    if (r == Result::ok) {
        lo = rd(kRdata0);
        if (bytes > 4) hi = rd(kRdata1);
    }
    KeLowerIrql(oldIrql);
    if (status) *status = st;
    if (r == Result::ok) {
        for (unsigned b = 0; b < bytes; ++b)
            value[b] = uint8_t((b < 4 ? lo : hi) >> (8 * (b & 3)));
    }
    return r;
}

template <class Rd, class Wr, class Delay>
Result read(Rd &&rd, Wr &&wr, Delay &&delayUs, uint8_t reg, uint8_t *value, unsigned bytes, uint32_t *status = nullptr) {
    uint32_t st = 0;
    Result r = readOnce(rd, wr, delayUs, reg, value, bytes, &st);
    unsigned again = 0;
    while (r != Result::ok && again < kRetries && value && validRange(reg, bytes) &&
           !(r == Result::error && (st & kDenied))) {
        delayUs(kRetryGapUs);
        ++again;
        r = readOnce(rd, wr, delayUs, reg, value, bytes, &st);
    }
    if (status) *status = st;
    return r;
}

template <class Rd, class Wr, class Delay>
Result write(Rd &&rd, Wr &&wr, Delay &&delayUs, uint8_t reg, const uint8_t *value, unsigned bytes, uint32_t *status = nullptr) {
    uint32_t st = 0, lo = 0, hi = 0;
    if (!value || !validRange(reg, bytes)) {
        if (status) *status = 0;
        return Result::error;
    }
    for (unsigned b = 0; b < bytes; ++b)
        (b < 4 ? lo : hi) |= uint32_t(value[b]) << (8 * (b & 3));
    KIRQL oldIrql;
    KeRaiseIrql(DISPATCH_LEVEL, &oldIrql);
    wr(kWdata0, lo);
    if (bytes > 4) wr(kWdata1, hi);
    wr(kCmd, command(kOpExtWriteL, reg, bytes));
    Result r = poll(rd, delayUs, &st);
    KeLowerIrql(oldIrql);
    if (status) *status = st;
    return r;
}

}  // namespace pianospmi
