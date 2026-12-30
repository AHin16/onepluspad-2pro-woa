#pragma once
#include <vector>
#include <string_view>
#include <cstdint>
#include <cstring>

struct A830SigItem {
    unsigned sys;
    unsigned reg;
    unsigned mask;
};

static inline void A830AddSigItem(std::vector<A830SigItem> &list, unsigned sys, unsigned reg, unsigned mask) {
    mask &= 0xf;
    if (!mask) mask = 0xf;
    for (const auto &it : list) {
        if (it.reg == reg && (it.mask & mask) == mask && (it.sys == sys || sys == 0)) return;
    }
    // 剔除与已有相同寄存器掩码重叠的位，避免 vkd3d-shader 报重复输出/输入掩码
    unsigned covered = 0;
    for (const auto &it : list) {
        if (it.reg == reg) covered |= it.mask;
    }
    unsigned rem = mask & ~covered;
    if (!rem) return;
    list.push_back({sys, reg, rem});
}

static inline void A830ScanTpfSignatures(const uint32_t *code, unsigned stage,
    std::vector<A830SigItem> &in_items, std::vector<A830SigItem> &out_items, std::vector<A830SigItem> &patch_items) {
    if (!code || code[1] < 2 || code[1] > 1048576) return;
    const uint32_t total = code[1];
    unsigned phase = 0; // 0=normal/decls, 1=ctrl_pt, 2=fork/join
    uint32_t pos = 2;
    while (pos < total) {
        uint32_t tok = code[pos];
        uint32_t op = tok & 0x7FFu;
        if (op == 0x6Bu) { // D3D10_SB_OPCODE_CUSTOMDATA
            if (pos + 1 >= total) break;
            uint32_t clen = code[pos + 1];
            if (clen < 2 || clen > total - pos) break;
            pos += clen;
            continue;
        }
        uint32_t len = (tok >> 24) & 0x7Fu;
        if (!len || len > total - pos) break;
        if (op == 0x71u) { phase = 0; pos += len; continue; } // HS_DECLS
        if (op == 0x72u) { phase = 1; pos += len; continue; } // HS_CONTROL_POINT_PHASE
        if (op == 0x73u || op == 0x74u) { phase = 2; pos += len; continue; } // HS_FORK / HS_JOIN
        bool is_dcl_in = (op >= 0x5Fu && op <= 0x64u);
        bool is_dcl_out = (op == 0x65u || op == 0x66u || op == 0x67u);
        bool has_sv = (op == 0x60u || op == 0x61u || op == 0x63u || op == 0x64u || op == 0x66u || op == 0x67u);
        if (is_dcl_in || is_dcl_out) {
            uint32_t cur = pos + 1;
            uint32_t end = pos + len;
            uint32_t ext_tok = tok;
            while ((ext_tok & 0x80000000u) && cur < end) ext_tok = code[cur++];
            if (cur < end) {
                uint32_t op0 = code[cur++];
                uint32_t num_comp = op0 & 3u;
                uint32_t sel_mode = (op0 >> 2) & 3u;
                uint32_t reg_type = (op0 >> 12) & 0xFFu;
                uint32_t idx_dim = (op0 >> 20) & 3u;
                uint32_t op_ext = op0;
                while ((op_ext & 0x80000000u) && cur < end) op_ext = code[cur++];
                uint32_t mask = (num_comp == 1) ? 1u : (sel_mode == 0 ? ((op0 >> 4) & 0xFu) : 0xFu);
                uint32_t reg = ~0u;
                bool idx_ok = true;
                for (uint32_t d = 0; d < idx_dim; d++) {
                    uint32_t rep = (op0 >> (22u + 3u * d)) & 7u;
                    if (rep == 0 && cur < end) {
                        reg = code[cur++]; // 最后一个立即数维度即寄存器索引
                    } else if (rep == 1 && cur + 1 < end) {
                        reg = code[cur]; cur += 2;
                    } else {
                        idx_ok = false; break;
                    }
                }
                unsigned sys = 0;
                if (has_sv && cur < end) sys = code[cur] & 0xFFFFu;
                if (idx_ok && reg != ~0u && reg < 32) {
                    if (reg_type == 0x01u || reg_type == 0x19u) { // INPUT / INPUT_CONTROL_POINT
                        A830AddSigItem(in_items, sys, reg, mask);
                    } else if (reg_type == 0x1Bu) { // PATCH_CONSTANT_DATA
                        A830AddSigItem(patch_items, sys, reg, mask);
                    } else if (reg_type == 0x02u || reg_type == 0x1Au) { // OUTPUT / OUTPUT_CONTROL_POINT
                        if (stage == 3 && phase == 2) A830AddSigItem(patch_items, sys, reg, mask);
                        else A830AddSigItem(out_items, sys, reg, mask);
                    }
                } else if (reg_type == 0x0Cu) { // DEPTHOUT
                    A830AddSigItem(out_items, 65, ~0u, 1);
                } else if (reg_type == 0x0Fu) { // OMASK
                    A830AddSigItem(out_items, 66, ~0u, 1);
                } else if (reg_type == 0x26u) { // DEPTHOUT_GE
                    A830AddSigItem(out_items, 67, ~0u, 1);
                } else if (reg_type == 0x27u) { // DEPTHOUT_LE
                    A830AddSigItem(out_items, 68, ~0u, 1);
                } else if (reg_type == 0x29u) { // STENCIL_REF
                    A830AddSigItem(out_items, 69, ~0u, 1);
                }
            }
        }
        pos += len;
    }
}

static inline void A830ResolveSigSemantic(unsigned raw_sys, unsigned reg, bool pixel, bool output,
                                          unsigned &clip_index, unsigned &cull_index,
                                          std::string_view &name, unsigned &sys, unsigned &index, unsigned &type) {
    sys = raw_sys;
    type = 3;
    index = 0;
    name = "TEXCOORD";
    static const char *names[] = {"TEXCOORD","SV_Position","SV_ClipDistance","SV_CullDistance","SV_RenderTargetArrayIndex",
        "SV_ViewportArrayIndex","SV_VertexID","SV_PrimitiveID","SV_InstanceID","SV_IsFrontFace","SV_SampleIndex"};
    if (sys < 11) {
        name = names[sys];
        if (sys == 2) index = clip_index++;
        else if (sys == 3) index = cull_index++;
    } else if (sys >= 11 && sys <= 22) {
        unsigned token = sys;
        if (token <= 14) { sys = 11; index = token - 11; }
        else if (token <= 16) { sys = 12; index = token - 15; }
        else if (token <= 19) { sys = 13; index = token - 17; }
        else if (token == 20) sys = 14;
        else { sys = token == 21 ? 15 : 16; index = token == 21 ? 1 : 0; }
        name = (sys == 12 || sys == 14) ? "SV_InsideTessFactor" : "SV_TessFactor";
    } else if (sys == 65) name = "SV_Depth";
    else if (sys == 66) name = "SV_Coverage";
    else if (sys == 67) name = "SV_DepthGreaterEqual";
    else if (sys == 68) name = "SV_DepthLessEqual";
    else if (sys == 69) name = "SV_StencilRef";
    if (pixel && output && reg < 8 && (!sys || sys == 64)) { name = "SV_Target"; sys = 64; }
    if (sys == 4 || sys == 5 || sys == 6 || sys == 7 || sys == 8 || sys == 9 || sys == 10 || sys == 66 || sys == 69) type = 1;
    if (name == "TEXCOORD" || name == "SV_Target") index = reg;
}

static inline std::vector<uint32_t> A830SerializeSignature(const std::vector<A830SigItem> &items, bool pixel, bool output) {
    unsigned count = (unsigned)items.size();
    std::vector<uint32_t> words;
    words.reserve(2 + (size_t)count * 13);
    words.resize(2 + (size_t)count * 6);
    words[0] = count;
    words[1] = 8;
    unsigned clip_index = 0, cull_index = 0;
    for (unsigned i = 0; i < count; i++) {
        unsigned reg = items[i].reg, sys = 0, index = 0, type = 3;
        std::string_view name;
        A830ResolveSigSemantic(items[i].sys, reg, pixel, output, clip_index, cull_index, name, sys, index, type);
        unsigned mask = items[i].mask & 0xf;
        if (!mask) mask = 0xf;
        unsigned at = 2 + i * 6;
        words[at] = (unsigned)words.size() * 4;
        words[at + 1] = index;
        words[at + 2] = sys;
        words[at + 3] = type;
        words[at + 4] = reg;
        words[at + 5] = mask | ((output ? 0 : mask) << 8);
        size_t offset = words.size() * 4;
        words.resize(words.size() + (name.size() + 4) / 4);
        memcpy((char *)words.data() + offset, name.data(), name.size() + 1);
    }
    return words;
}

template<class Entry> static std::vector<A830SigItem> A830CollectEntries(const Entry *entries, unsigned count) {
    std::vector<A830SigItem> items;
    items.reserve(count);
    for (unsigned i = 0; i < count; i++) {
        // DDI 签名中 oDepth/oMask/oStencilRef 常以 Register=~0u, SystemValue=0 传入，交由 TPF 字节码扫描精确识别
        if (entries[i].Register == ~0u && entries[i].SystemValue == 0) continue;
        items.push_back({(unsigned)entries[i].SystemValue, entries[i].Register, entries[i].Mask});
    }
    return items;
}

template<class Entry> static std::vector<uint32_t> A830Signature(const Entry *entries, unsigned count, bool pixel, bool output) {
    return A830SerializeSignature(A830CollectEntries(entries, count), pixel, output);
}
