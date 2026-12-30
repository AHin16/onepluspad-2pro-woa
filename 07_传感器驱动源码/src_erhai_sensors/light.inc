#if defined(HID_SENSOR)
HID_SENSOR(1, QcomLight, 24, 11, 300, 100, 500, 0, 1000000000, 0x05, 0x20, 0x09, 0x41, 0xa1, 0x00, 0x85, 0x01,
    COMMON_FEATURE(100), 0x75, 0x10, 0x15, 0x00, 0x26, 0x10, 0x27, 0x65, 0x00, 0x55, 0x0e, 0x0a, 0xd1, 0xe4,
    0xb1, 0x02, 0x75, 0x20, 0x27, 0x00, 0xca, 0x9a, 0x3b, 0x65, 0x01, 0x55, 0x0d, 0x0a, 0xd1, 0x34, 0xb1,
    0x02, 0x0a, 0xd1, 0x24, 0xb1, 0x02, COMMON_INPUT, 0x75, 0x20, 0x15, 0x00, 0x27, 0x00, 0xca, 0x9a, 0x3b,
    0x65, 0x01, 0x55, 0x0d, 0x0a, 0xd1, 0x04, 0x81, 0x02, 0x27, LE32(6553500), 0x67, 0x01, 0x00, 0x01,
    0x00, 0x55, 0x0e, 0x0a, 0xd2, 0x04, 0x81, 0x02, 0xc0)
#elif defined(SENSOR_SEE)
static VOID SeeLight(ULONG kind, ULONG id, SEE_PB payload) {
    UNREFERENCED_PARAMETER(id);
    SEE_MEASUREMENT m;
    /* 一加平板 2 Pro (stk3b6x) 使用标准 SEE "ambient_light"，上报 1~3 个 float（data[0]=Lux） */
    RtlZeroMemory(&m, sizeof(m));
    ULONG tag;
    ULONGLONG value;
    SEE_PB data;
    while (payload.At < payload.End) {
        if (!SeeField(&payload, &tag, &data, &value)) return;
        if (tag == 1 && data.At) {
            SIZE_T bytes = (SIZE_T)(data.End - data.At);
            if (bytes && !(bytes & 3) && bytes / 4 <= 6 - m.Count) {
                RtlCopyMemory(m.Bits + m.Count, data.At, bytes);
                m.Count += (ULONG)bytes / 4;
            }
        } else if (tag == 2 && !data.At) m.Status = (ULONG)value;
    }
    if (!m.Count || m.Status > 3 || (m.Bits[0] & 0x7f800000u) == 0x7f800000u || (m.Bits[0] & 0x80000000u)) return;
    SeeValue(&Samples[kind], SeeScaled(m.Bits[0], 65536000, 1000000000), 650000, 0, STATUS_SUCCESS);
}
static const SEE_TYPE LightSource = { "ambient_light", QcomLight, 514, SeeLight };
#endif
