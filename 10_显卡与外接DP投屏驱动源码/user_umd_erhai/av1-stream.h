#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>
#include <dxva.h>

/* 将 DXVA AV1（DXVA_PicParams_AV1 + DXVA_Tile_AV1[] + 原始 Tile 载荷）
   精确重建为高通 VPU35 Iris (Codec=7) 可解码的标准 AV1 OBU 码流。 */
class Av1Stream {
 struct Invalid {};

 struct Bits {
  std::vector<uint8_t> data;
  size_t pos = 0;

  void Put(uint64_t value, unsigned n) {
   if (n > 64) throw Invalid{};
   while (n--) {
    if (!(pos & 7)) data.push_back(0);
    data[pos >> 3] |= (uint8_t)(((value >> n) & 1u) << (7 - (pos & 7)));
    pos++;
   }
  }
  void PutSu(int32_t value, unsigned n) {
   if (n == 0 || n > 32) throw Invalid{};
   Put((uint64_t)(uint32_t)value & ((1ULL << n) - 1ULL), n);
  }
  static unsigned FloorLog2(uint32_t n) {
   unsigned k = 0;
   while (n > 1) { n >>= 1; k++; }
   return k;
  }
  void PutNs(uint32_t n, uint32_t v) {
   if (n == 0 || v >= n) throw Invalid{};
   unsigned w = FloorLog2(n) + 1;
   uint32_t m = (1u << w) - n;
   if (v < m) Put(v, w - 1);
   else Put(v + m, w);
  }
  void ByteAlign() {
   while (pos & 7) Put(0, 1);
  }
  void TrailingBits() {
   Put(1, 1);
   ByteAlign();
  }
 };

 static void PutLeb128(std::vector<uint8_t> &out, uint64_t v) {
  do {
   uint8_t b = (uint8_t)(v & 0x7Fu);
   v >>= 7;
   if (v) b |= 0x80u;
   out.push_back(b);
  } while (v);
 }

 static void AppendObu(std::vector<uint8_t> &out, uint8_t type, const uint8_t *payload, size_t len) {
  out.push_back((uint8_t)(((type & 0x0Fu) << 3) | 0x02u)); /* obu_has_size_field = 1 */
  PutLeb128(out, len);
  if (len) out.insert(out.end(), payload, payload + len);
 }

 static unsigned TileLog2(unsigned blkSize, unsigned target) {
  unsigned k = 0;
  while ((blkSize << k) < target) k++;
  return k;
 }

 static int RelativeDist(int a, int b, unsigned bits) {
  if (!bits) return 0;
  int diff = a - b;
  int m = 1 << (bits - 1);
  return (diff & (m - 1)) - (diff & m);
 }

 static uint32_t RecenterEncode(uint32_t r, uint32_t v, uint32_t n) {
  if (r * 2 > n) return RecenterEncode(n - 1 - r, n - 1 - v, n);
  if (v > r * 2) return v;
  int32_t d = (int32_t)v - (int32_t)r;
  return d >= 0 ? (uint32_t)(d * 2) : (uint32_t)(-d * 2 - 1);
 }

 static void PutSubexp(Bits &b, uint32_t n, uint32_t k, uint32_t u) {
  uint32_t i = 0, mk = 0;
  for (;;) {
   uint32_t b2 = i ? (k + i - 1) : k;
   uint32_t a = 1u << b2;
   if (n <= mk + 3u * a) {
    b.PutNs(n - mk, u - mk);
    return;
   }
   if (u < mk + a) {
    b.Put(0, 1);
    b.Put(u - mk, b2);
    return;
   }
   b.Put(1, 1);
   i++;
   mk += a;
  }
 }

 static void PutSignedSubexpWithRef(Bits &b, int32_t v, int32_t low, int32_t high, int32_t r) {
  if (high <= low) throw Invalid{};
  if (v < low) v = low;
  if (v >= high) v = high - 1;
  if (r < low) r = low;
  if (r >= high) r = high - 1;
  uint32_t n = (uint32_t)(high - low);
  uint32_t u = RecenterEncode((uint32_t)(r - low), (uint32_t)(v - low), n);
  PutSubexp(b, n, 3, u);
 }

 static void PutDeltaQ(Bits &b, int32_t v) {
  if (v) {
   b.Put(1, 1);
   b.PutSu(v, 7);
  } else {
   b.Put(0, 1);
  }
 }

 static int32_t WriteGlobalParam(Bits &b, unsigned type, unsigned idx, int32_t target, int32_t prev, bool highPrecMv) {
  unsigned absBits = 12, precBits = 15;
  if (type == 1 /* TRANSLATION */) {
   absBits = 9 - (!highPrecMv ? 1u : 0u);
   precBits = 3 - (!highPrecMv ? 1u : 0u);
  } else if (idx < 2) {
   absBits = 12;
   precBits = 6;
  } else {
   absBits = 12;
   precBits = 15;
  }
  unsigned precDiff = 16 - precBits;
  int32_t round = (idx % 3 == 2) ? (1 << 16) : 0;
  int32_t sub = (idx % 3 == 2) ? (1 << precBits) : 0;
  int32_t mx = 1 << absBits;
  int32_t r = (prev >> precDiff) - sub;
  int32_t v = (target >> precDiff) - sub;
  if (v < -mx) v = -mx;
  if (v > mx) v = mx;
  PutSignedSubexpWithRef(b, v, -mx, mx + 1, r);
  return (v << precDiff) + round;
 }

public:
 struct State {
  uint8_t slotTex[8]{};
  uint8_t slotOrderHint[8]{};
  uint64_t slotLastUsed[8]{};
  uint32_t slotUseCnt[8]{};
  bool slotGolden[8]{};
  int32_t slotGmParams[8][7][6]{};
  uint64_t tick = 0;
  bool hasSeq = false;
  uint32_t seqMaxW = 0, seqMaxH = 0;
  uint8_t seqProfile = 0, seqBitDepth = 0, seqOrderHintBits = 0, seqMono = 0, seqIdentity = 0;
  uint32_t seqToolMask = 0;

  State() { Reset(); }

  void Reset() {
   for (int i = 0; i < 8; i++) {
    slotTex[i] = 0xFF;
    slotOrderHint[i] = 0;
    slotLastUsed[i] = 0;
    slotUseCnt[i] = 0;
    slotGolden[i] = false;
    InitGmIdentity(slotGmParams[i]);
   }
   tick = 0;
   hasSeq = false;
  }

  static void InitGmIdentity(int32_t gm[7][6]) {
   for (int r = 0; r < 7; r++) {
    gm[r][0] = 0; gm[r][1] = 0;
    gm[r][2] = 1 << 16; gm[r][3] = 0;
    gm[r][4] = 0; gm[r][5] = 1 << 16;
   }
  }
 };

 static uint32_t SeqToolMask(const DXVA_PicParams_AV1 &p) {
  return (p.coding.use_128x128_superblock << 0) |
         (p.coding.filter_intra << 1) |
         (p.coding.intra_edge_filter << 2) |
         (p.coding.interintra_compound << 3) |
         (p.coding.masked_compound << 4) |
         (p.coding.dual_filter << 5) |
         (p.coding.jnt_comp << 6) |
         (p.coding.enable_ref_frame_mvs << 7) |
         (p.coding.cdef << 8) |
         (p.coding.restoration << 9) |
         (p.coding.film_grain << 10);
 }

 static void WriteSequenceHeader(std::vector<uint8_t> &out, const DXVA_PicParams_AV1 &p, uint32_t maxW, uint32_t maxH) {
  Bits b;
  b.Put(p.seq_profile & 7u, 3);      /* seq_profile */
  b.Put(0, 1);                       /* still_picture */
  b.Put(0, 1);                       /* reduced_still_picture_header */
  b.Put(0, 1);                       /* timing_info_present_flag */
  b.Put(0, 1);                       /* initial_display_delay_present_flag */
  b.Put(0, 5);                       /* operating_points_cnt_minus_1 = 0 */
  b.Put(0, 12);                      /* operating_point_idc[0] */
  b.Put(19, 5);                      /* seq_level_idx[0] = 6.3 (支持 8K60/8K120) */
  b.Put(1, 1);                       /* seq_tier[0] = High Tier (level > 7) */
  b.Put(15, 4);                      /* frame_width_bits_minus_1 = 15 (16 bits) */
  b.Put(15, 4);                      /* frame_height_bits_minus_1 = 15 (16 bits) */
  b.Put(maxW - 1, 16);               /* max_frame_width_minus_1 */
  b.Put(maxH - 1, 16);               /* max_frame_height_minus_1 */
  b.Put(0, 1);                       /* frame_id_numbers_present_flag */
  b.Put(p.coding.use_128x128_superblock, 1);
  b.Put(p.coding.filter_intra, 1);
  b.Put(p.coding.intra_edge_filter, 1);
  b.Put(p.coding.interintra_compound, 1);
  b.Put(p.coding.masked_compound, 1);
  b.Put(1, 1);                       /* enable_warped_motion = 1 (帧级按 pp.coding.warped_motion 控制) */
  b.Put(p.coding.dual_filter, 1);
  bool enableOrderHint = p.order_hint_bits > 0;
  b.Put(enableOrderHint ? 1 : 0, 1);
  if (enableOrderHint) {
   b.Put(p.coding.jnt_comp, 1);
   b.Put(p.coding.enable_ref_frame_mvs, 1);
  }
  b.Put(1, 1);                       /* seq_choose_screen_content_tools = 1 -> SELECT(2) */
  b.Put(1, 1);                       /* seq_choose_integer_mv = 1 -> SELECT(2) */
  if (enableOrderHint) {
   b.Put((p.order_hint_bits - 1) & 7u, 3);
  }
  b.Put(1, 1);                       /* enable_superres = 1 (帧级按 pp.coding.superres 控制) */
  b.Put(p.coding.cdef, 1);
  b.Put(p.coding.restoration, 1);

  /* color_config() */
  b.Put(p.bitdepth > 8 ? 1 : 0, 1);  /* high_bitdepth */
  if (p.seq_profile == 2 && p.bitdepth > 8) b.Put(p.bitdepth == 12 ? 1 : 0, 1);
  if (p.seq_profile != 1) b.Put(p.format.mono_chrome, 1);
  bool identity = p.film_grain.matrix_coeff_is_identity != 0;
  if (identity) {
   b.Put(1, 1);                      /* color_description_present_flag */
   b.Put(2, 8);                      /* CP_UNSPECIFIED */
   b.Put(2, 8);                      /* TC_UNSPECIFIED */
   b.Put(0, 8);                      /* MC_IDENTITY */
  } else {
   b.Put(0, 1);                      /* color_description_present_flag */
  }
  if (p.format.mono_chrome) {
   b.Put(0, 1);                      /* color_range */
  } else {
   b.Put(0, 1);                      /* color_range = studio */
   if (p.seq_profile == 0) {
    b.Put(0, 2);                     /* chroma_sample_position = CSP_UNKNOWN */
   }
   b.Put(1, 1);                      /* separate_uv_delta_q = 1 (支持任意 U/V 独立 delta_q/qm) */
  }
  b.Put(p.coding.film_grain, 1);     /* film_grain_params_present */
  b.TrailingBits();
  AppendObu(out, 1 /* OBU_SEQUENCE_HEADER */, b.data.data(), b.data.size());
 }

 static void WriteShowExisting(std::vector<uint8_t> &out, uint8_t slot) {
  out.push_back(0x12); out.push_back(0x00); /* OBU_TEMPORAL_DELIMITER */
  uint8_t payload = (uint8_t)(0x88u | ((slot & 7u) << 4));
  AppendObu(out, 3 /* OBU_FRAME_HEADER */, &payload, 1);
 }

 static uint8_t ComputeExactRefresh(const State &st, const DXVA_PicParams_AV1 &prev, const DXVA_PicParams_AV1 &next) {
  uint8_t mask = 0;
  uint8_t curr = prev.CurrPicTextureIndex;
  for (int s = 0; s < 8; s++) {
   if (next.RefFrameMapTextureIndex[s] == curr) {
    if (prev.RefFrameMapTextureIndex[s] != curr || st.slotTex[s] != curr) {
     mask |= (uint8_t)(1u << s);
    }
   }
  }
  if (mask == 0) {
   for (int s = 0; s < 8; s++) {
    if (next.RefFrameMapTextureIndex[s] == curr) {
     mask |= (uint8_t)(1u << s);
    }
   }
  }
  return mask;
 }

 static int Ctz8(uint8_t x) {
  if (x == 0) return 8;
  int c = 0;
  while ((x & 1u) == 0) { x >>= 1; c++; }
  return c;
 }

 static bool Append(std::vector<uint8_t> &out, State &st, const DXVA_PicParams_AV1 &p,
                    const uint8_t *ctrlData, size_t ctrlBytes,
                    const uint8_t *bsData, size_t bsBytes,
                    uint8_t &hiddenSlotOut, int exactRefresh = -1,
                    bool forceShow = false, bool forceHidden = false) {
  hiddenSlotOut = 0xFF;
  try {
   if (p.width < 64 || p.height < 64 || p.width > 8192 || p.height > 8192 ||
       (uint64_t)p.width * p.height > 8192ULL * 4352ULL) return false;
   if (p.bitdepth != 8 && p.bitdepth != 10) return false;
   if (p.seq_profile != 0) return false;
   if (p.order_hint_bits > 8) return false;
   if (!p.tiles.cols || !p.tiles.rows || p.tiles.cols > 64 || p.tiles.rows > 64) return false;
   uint32_t numTiles = (uint32_t)p.tiles.cols * p.tiles.rows;
   if (!ctrlData || ctrlBytes == 0 || (ctrlBytes % sizeof(DXVA_Tile_AV1)) != 0) return false;
   size_t tileCount = ctrlBytes / sizeof(DXVA_Tile_AV1);
   if (tileCount != numTiles) return false;

   std::vector<DXVA_Tile_AV1> tiles(tileCount);
   memcpy(tiles.data(), ctrlData, ctrlBytes);
   /* 按行优先 (row * cols + column) 排序，确保与 AV1 tile_group 顺序严格一致 */
   bool needSort = false;
   for (size_t i = 0; i < tileCount; i++) {
    if (tiles[i].row >= p.tiles.rows || tiles[i].column >= p.tiles.cols) return false;
    if ((uint32_t)tiles[i].row * p.tiles.cols + tiles[i].column != i) needSort = true;
    if (tiles[i].DataOffset > bsBytes || tiles[i].DataSize == 0 || tiles[i].DataSize > bsBytes - tiles[i].DataOffset) return false;
   }
   if (needSort) {
    std::sort(tiles.begin(), tiles.end(), [&](const DXVA_Tile_AV1 &a, const DXVA_Tile_AV1 &b) {
     return (uint32_t)a.row * p.tiles.cols + a.column < (uint32_t)b.row * p.tiles.cols + b.column;
    });
   }

   uint32_t maxW = std::max(p.max_width, p.width);
   uint32_t maxH = std::max(p.max_height, p.height);
   if (maxW > 8192) maxW = 8192;
   if (maxH > 8192) maxH = 8192;
   uint32_t toolMask = SeqToolMask(p);
   uint8_t frameType = p.format.frame_type;
   bool frameIsIntra = (frameType == 0 || frameType == 2);
   bool showFrame = p.format.show_frame != 0;
   if (frameType != 0) {
    if (forceShow) showFrame = true;
    else if (forceHidden) showFrame = false;
   }
   bool showableFrame = p.format.showable_frame != 0;

   /* 1. OBU_TEMPORAL_DELIMITER */
   out.push_back(0x12);
   out.push_back(0x00);

   /* 2. OBU_SEQUENCE_HEADER（首帧、KEY 帧、或序列级属性变化时发送） */
   bool needSeq = !st.hasSeq || frameType == 0 ||
                  st.seqMaxW != maxW || st.seqMaxH != maxH ||
                  st.seqProfile != p.seq_profile || st.seqBitDepth != p.bitdepth ||
                  st.seqOrderHintBits != p.order_hint_bits || st.seqMono != p.format.mono_chrome ||
                  st.seqIdentity != (uint8_t)(p.film_grain.matrix_coeff_is_identity != 0) ||
                  st.seqToolMask != toolMask;
   if (needSeq) {
    WriteSequenceHeader(out, p, maxW, maxH);
    st.hasSeq = true;
    st.seqMaxW = maxW; st.seqMaxH = maxH;
    st.seqProfile = p.seq_profile; st.seqBitDepth = p.bitdepth;
    st.seqOrderHintBits = p.order_hint_bits; st.seqMono = p.format.mono_chrome;
    st.seqIdentity = (uint8_t)(p.film_grain.matrix_coeff_is_identity != 0);
    st.seqToolMask = toolMask;
   }

   /* 3. 参考帧物理槽重映射：DXVA 逻辑槽 -> Iris 物理槽 (0..7) */
   uint8_t physRefIdx[7]{};
   bool usedNow[8]{};
   uint8_t curGoldenTex = 0xFF;
   st.tick++;
   if (!frameIsIntra) {
    for (int r = 0; r < 7; r++) {
     uint8_t logical = p.frame_refs[r].Index;
     uint8_t phys = 0;
     if (logical < 8) {
      uint8_t tex = p.RefFrameMapTextureIndex[logical];
      if (r == 3) curGoldenTex = tex;
      bool found = false;
      if (tex != 0xFF) {
       if (st.slotTex[logical] == tex) {
        phys = logical;
        found = true;
       } else {
        for (int s = 0; s < 8; s++) {
         if (st.slotTex[s] == tex) { phys = (uint8_t)s; found = true; break; }
        }
       }
      }
      if (!found) phys = logical;
     }
     physRefIdx[r] = phys;
     usedNow[phys] = true;
     st.slotLastUsed[phys] = st.tick;
     st.slotUseCnt[phys]++;
    }
    if (curGoldenTex != 0xFF) {
     for (int s = 0; s < 8; s++) {
      if (st.slotTex[s] == curGoldenTex) st.slotGolden[s] = true;
     }
    }
   }

   /* 确定本帧要刷新的 Iris 物理参考槽掩码 refreshFlags */
   bool implicitRefreshAll = (frameType == 3) || (frameType == 0 && showFrame);
   uint8_t refreshFlags = 0;
   uint8_t chosenSlot = 0xFF;
   if (implicitRefreshAll) {
    refreshFlags = 0xFF;
    chosenSlot = 0;
   } else if (exactRefresh >= 0) {
    /* 由相邻帧 RefFrameMapTextureIndex 差分直接给出的 100% 精确刷新掩码 */
    refreshFlags = (uint8_t)(exactRefresh & 0xFFu);
    for (int s = 0; s < 8; s++) {
     if (refreshFlags & (1u << s)) { chosenSlot = (uint8_t)s; break; }
    }
   } else {
    if (frameType == 0 && !showFrame) {
     /* 延迟 KEY_FRAME：若尚未有任何有效参考帧，全刷；否则挑单槽 */
     bool anyValid = false;
     for (int i = 0; i < 8; i++) if (p.RefFrameMapTextureIndex[i] != 0xFF) anyValid = true;
     if (!anyValid) { refreshFlags = 0xFF; chosenSlot = 0; }
    }
    if (refreshFlags == 0 && p.coding.reference_frame_update) {
     /* 优先级 1：已有相同 CurrPicTextureIndex 的槽 */
     for (int s = 0; s < 8; s++) {
      if (st.slotTex[s] == p.CurrPicTextureIndex) { chosenSlot = (uint8_t)s; break; }
     }
     /* 优先级 2：空槽 */
     if (chosenSlot == 0xFF) {
      for (int s = 0; s < 8; s++) {
       if (st.slotTex[s] == 0xFF) { chosenSlot = (uint8_t)s; break; }
      }
     }
     /* 优先级 3：已不在上游 RefFrameMapTextureIndex 中的死纹理槽 */
     if (chosenSlot == 0xFF) {
      for (int s = 0; s < 8; s++) {
       bool alive = false;
       for (int j = 0; j < 8; j++) if (p.RefFrameMapTextureIndex[j] == st.slotTex[s]) { alive = true; break; }
       if (!alive) { chosenSlot = (uint8_t)s; break; }
      }
     }
     /* 优先级 4：存在重复副本的槽（覆盖不影响另一份副本） */
     if (chosenSlot == 0xFF) {
      for (int s = 0; s < 8; s++) {
       int dup = 0;
       for (int k = 0; k < 8; k++) if (st.slotTex[k] == st.slotTex[s]) dup++;
       if (dup >= 2) { chosenSlot = (uint8_t)s; break; }
      }
     }
     /* 优先级 5：兜底淘汰（优先淘汰非当前引用、最低金字塔层级、最少使用的已过去参考帧） */
     if (chosenSlot == 0xFF) {
      for (int pass = 0; pass < 4 && chosenSlot == 0xFF; pass++) {
       int bestCtz = 999;
       uint32_t bestUse = 0xFFFFFFFFu;
       int bestDist = 0x7FFFFFFF;
       for (int s = 0; s < 8; s++) {
        int dist = p.order_hint_bits ? RelativeDist(st.slotOrderHint[s], p.order_hint, p.order_hint_bits) : 0;
        bool isG = (curGoldenTex != 0xFF && st.slotTex[s] == curGoldenTex) || st.slotGolden[s];
        if (pass == 0 && (dist >= 0 || usedNow[s] || isG)) continue;
        if (pass == 1 && (dist >= 0 || isG)) continue;
        if (pass == 2 && dist >= 0) continue;
        int ctz = Ctz8(st.slotOrderHint[s]);
        if (chosenSlot == 0xFF || ctz < bestCtz ||
            (ctz == bestCtz && st.slotUseCnt[s] < bestUse) ||
            (ctz == bestCtz && st.slotUseCnt[s] == bestUse && dist < bestDist)) {
         bestCtz = ctz;
         bestUse = st.slotUseCnt[s];
         bestDist = dist;
         chosenSlot = (uint8_t)s;
        }
       }
      }
     }
     if (chosenSlot == 0xFF) chosenSlot = 0;
     refreshFlags = (uint8_t)(1u << chosenSlot);
    }
   }
   if (!showFrame && chosenSlot < 8) hiddenSlotOut = chosenSlot;

   /* 4. 构造 OBU_FRAME 内部的 frame_header_obu() */
   Bits fh;
   fh.Put(0, 1); /* show_existing_frame = 0 */
   fh.Put(frameType & 3u, 2);
   fh.Put(showFrame ? 1 : 0, 1);
   if (!showFrame) fh.Put(showableFrame ? 1 : 0, 1);

   bool errorResilient = implicitRefreshAll;
   if (!implicitRefreshAll) {
    fh.Put(0, 1); /* error_resilient_mode = 0 */
   }
   fh.Put(p.coding.disable_cdf_update, 1);
   fh.Put(p.coding.screen_content_tools, 1); /* seq_force_screen_content_tools == SELECT(2) */
   bool forceIntegerMv = frameIsIntra;
   if (p.coding.screen_content_tools) {
    fh.Put(p.coding.integer_mv, 1);         /* seq_force_integer_mv == SELECT(2) */
    forceIntegerMv = p.coding.integer_mv != 0;
   }

   bool frameSizeOverride = (frameType == 3) || (p.width != maxW) || (p.height != maxH);
   if (frameType != 3) {
    fh.Put(frameSizeOverride ? 1 : 0, 1);
   }
   bool enableOrderHint = p.order_hint_bits > 0;
   if (enableOrderHint) {
    fh.Put(p.order_hint & ((1u << p.order_hint_bits) - 1u), p.order_hint_bits);
   }
   uint8_t primaryRef = (frameIsIntra || errorResilient) ? 7 : (p.primary_ref_frame & 7u);
   if (!frameIsIntra && !errorResilient) {
    fh.Put(primaryRef, 3);
   }
   if (!implicitRefreshAll) {
    fh.Put(refreshFlags, 8);
   }
   /* error_resilient_mode 仅在 implicitRefreshAll 时为 1，此时若为 SWITCH 帧需写 8 个 ref_order_hint */
   if (frameType == 3 && enableOrderHint) {
    for (int s = 0; s < 8; s++) {
     fh.Put(st.slotOrderHint[s] & ((1u << p.order_hint_bits) - 1u), p.order_hint_bits);
    }
   }

   auto writeSuperres = [&]() {
    fh.Put(p.coding.superres, 1); /* seq enable_superres == 1 */
    if (p.coding.superres) {
     uint32_t denom = p.superres_denom >= 9 ? p.superres_denom : 9;
     if (denom > 16) denom = 16;
     fh.Put(denom - 9, 3);
    }
   };
   auto writeFrameSize = [&]() {
    if (frameSizeOverride) {
     fh.Put(p.width - 1, 16);
     fh.Put(p.height - 1, 16);
    }
    writeSuperres();
   };
   auto writeRenderSize = [&]() {
    fh.Put(0, 1); /* render_and_frame_size_different = 0 */
   };

   bool allowIntrabc = false;
   bool allowHighPrecMv = false;
   if (frameIsIntra) {
    writeFrameSize();
    writeRenderSize();
    if (p.coding.screen_content_tools && !p.coding.superres) {
     allowIntrabc = p.coding.intrabc != 0;
     fh.Put(allowIntrabc ? 1 : 0, 1);
    }
   } else {
    if (enableOrderHint) fh.Put(0, 1); /* frame_refs_short_signaling = 0 */
    for (int r = 0; r < 7; r++) fh.Put(physRefIdx[r] & 7u, 3);
    if (frameSizeOverride && !errorResilient) {
     for (int r = 0; r < 7; r++) fh.Put(0, 1); /* found_ref = 0 */
     writeFrameSize();
     writeRenderSize();
    } else {
     writeFrameSize();
     writeRenderSize();
    }
    if (!forceIntegerMv) {
     allowHighPrecMv = p.coding.high_precision_mv != 0;
     fh.Put(allowHighPrecMv ? 1 : 0, 1);
    }
    /* read_interpolation_filter() */
    if (p.interp_filter == 4 /* SWITCHABLE */) {
     fh.Put(1, 1);
    } else {
     fh.Put(0, 1);
     fh.Put(p.interp_filter & 3u, 2);
    }
    fh.Put(p.coding.switchable_motion_mode, 1);
    if (!errorResilient && enableOrderHint && p.coding.enable_ref_frame_mvs) {
     fh.Put(p.coding.use_ref_frame_mvs, 1);
    }
   }

   if (!p.coding.disable_cdf_update) {
    fh.Put(p.coding.disable_frame_end_update_cdf, 1);
   }

   /* tile_info() */
   uint32_t codedW = p.width;
   if (p.coding.superres && p.superres_denom >= 9 && p.superres_denom <= 16) {
    codedW = (p.width * 8u + p.superres_denom / 2u) / p.superres_denom;
   }
   uint32_t miCols = 2u * ((codedW + 7u) >> 3);
   uint32_t miRows = 2u * ((p.height + 7u) >> 3);
   uint32_t sbCols = p.coding.use_128x128_superblock ? ((miCols + 31u) >> 5) : ((miCols + 15u) >> 4);
   uint32_t sbRows = p.coding.use_128x128_superblock ? ((miRows + 31u) >> 5) : ((miRows + 15u) >> 4);
   unsigned sbShift = p.coding.use_128x128_superblock ? 7u : 6u;
   uint32_t maxTileWidthSb = 4096u >> sbShift;
   uint32_t maxTileAreaSb = (4096u * 2304u) >> (2u * sbShift);

   /* 始终以非均匀模式精确写出 DXVA 给出的各 tile 宽高 */
   fh.Put(0, 1); /* uniform_tile_spacing_flag = 0 */
   uint32_t widestTileSb = 1;
   uint32_t startSb = 0;
   for (unsigned i = 0; i < p.tiles.cols; i++) {
    if (startSb >= sbCols) return false;
    uint32_t maxWidth = std::min(sbCols - startSb, maxTileWidthSb);
    uint32_t sz = p.tiles.widths[i];
    if (i == p.tiles.cols - 1u && (sbCols - startSb) <= maxWidth) sz = sbCols - startSb;
    if (sz < 1 || sz > maxWidth) return false;
    fh.PutNs(maxWidth, sz - 1);
    if (sz > widestTileSb) widestTileSb = sz;
    startSb += sz;
   }
   if (startSb != sbCols) return false;

   uint32_t minLog2TileCols = TileLog2(maxTileWidthSb, sbCols);
   uint32_t minLog2Tiles = std::max(minLog2TileCols, TileLog2(maxTileAreaSb, sbRows * sbCols));
   uint32_t rowMaxTileAreaSb = minLog2Tiles > 0 ? ((sbRows * sbCols) >> (minLog2Tiles + 1u)) : (sbRows * sbCols);
   uint32_t maxTileHeightSb = std::max(rowMaxTileAreaSb / widestTileSb, 1u);
   startSb = 0;
   for (unsigned i = 0; i < p.tiles.rows; i++) {
    if (startSb >= sbRows) return false;
    uint32_t maxHeight = std::min(sbRows - startSb, maxTileHeightSb);
    uint32_t sz = p.tiles.heights[i];
    if (i == p.tiles.rows - 1u && (sbRows - startSb) <= maxHeight) sz = sbRows - startSb;
    if (sz < 1 || sz > maxHeight) return false;
    fh.PutNs(maxHeight, sz - 1);
    startSb += sz;
   }
   if (startSb != sbRows) return false;

   unsigned tileColsLog2 = TileLog2(1, p.tiles.cols);
   unsigned tileRowsLog2 = TileLog2(1, p.tiles.rows);
   if (tileColsLog2 > 0 || tileRowsLog2 > 0) {
    fh.Put(p.tiles.context_update_id & ((1u << (tileColsLog2 + tileRowsLog2)) - 1u), tileColsLog2 + tileRowsLog2);
    fh.Put(3, 2); /* tile_size_bytes_minus_1 = 3 -> 4 字节小端 tile size */
   }

   /* quantization_params() */
   fh.Put(p.quantization.base_qindex, 8);
   PutDeltaQ(fh, p.quantization.y_dc_delta_q);
   bool diffUvDelta = false;
   if (!p.format.mono_chrome) {
    diffUvDelta = (p.quantization.u_dc_delta_q != p.quantization.v_dc_delta_q) ||
                  (p.quantization.u_ac_delta_q != p.quantization.v_ac_delta_q);
    fh.Put(diffUvDelta ? 1 : 0, 1); /* seq separate_uv_delta_q == 1 */
    PutDeltaQ(fh, p.quantization.u_dc_delta_q);
    PutDeltaQ(fh, p.quantization.u_ac_delta_q);
    if (diffUvDelta) {
     PutDeltaQ(fh, p.quantization.v_dc_delta_q);
     PutDeltaQ(fh, p.quantization.v_ac_delta_q);
    }
   }
   bool usingQMatrix = (p.quantization.qm_y != 0xFF);
   fh.Put(usingQMatrix ? 1 : 0, 1);
   if (usingQMatrix) {
    fh.Put(p.quantization.qm_y & 15u, 4);
    fh.Put(p.quantization.qm_u & 15u, 4);
    if (!p.format.mono_chrome) fh.Put(p.quantization.qm_v & 15u, 4);
   }

   /* segmentation_params() */
   fh.Put(p.segmentation.enabled, 1);
   if (p.segmentation.enabled) {
    bool updateData = true;
    if (primaryRef != 7) {
     fh.Put(p.segmentation.update_map, 1);
     if (p.segmentation.update_map) fh.Put(p.segmentation.temporal_update, 1);
     updateData = p.segmentation.update_data != 0;
     fh.Put(updateData ? 1 : 0, 1);
    }
    if (updateData) {
     static const unsigned featBits[8] = {8, 6, 6, 6, 6, 3, 0, 0};
     static const bool featSigned[8] = {true, true, true, true, true, false, false, false};
     for (int i = 0; i < 8; i++) {
      for (int j = 0; j < 8; j++) {
       bool en = ((p.segmentation.feature_mask[i].mask >> j) & 1u) != 0;
       fh.Put(en ? 1 : 0, 1);
       if (en && featBits[j] > 0) {
        if (featSigned[j]) fh.PutSu(p.segmentation.feature_data[i][j], featBits[j] + 1);
        else fh.Put((uint32_t)p.segmentation.feature_data[i][j], featBits[j]);
       }
      }
     }
    }
   }

   /* 衍生 CodedLossless / AllLossless */
   bool deltaZero = !p.quantization.y_dc_delta_q && !p.quantization.u_dc_delta_q &&
                    !p.quantization.u_ac_delta_q && !p.quantization.v_dc_delta_q && !p.quantization.v_ac_delta_q;
   bool codedLossless = deltaZero;
   if (codedLossless) {
    for (int i = 0; i < 8; i++) {
     int q = (int)p.quantization.base_qindex;
     if (p.segmentation.enabled && p.segmentation.feature_mask[i].alt_q) q += p.segmentation.feature_data[i][0];
     if (q < 0) q = 0; else if (q > 255) q = 255;
     if (q != 0) { codedLossless = false; break; }
    }
   }
   bool allLossless = codedLossless && !p.coding.superres;

   /* delta_q_params() + delta_lf_params() */
   bool deltaQPresent = false;
   if (p.quantization.base_qindex > 0) {
    deltaQPresent = p.quantization.delta_q_present != 0;
    fh.Put(deltaQPresent ? 1 : 0, 1);
    if (deltaQPresent) {
     fh.Put(p.quantization.delta_q_res & 3u, 2);
     if (!allowIntrabc) {
      bool deltaLfPresent = p.loop_filter.delta_lf_present != 0;
      fh.Put(deltaLfPresent ? 1 : 0, 1);
      if (deltaLfPresent) {
       fh.Put(p.loop_filter.delta_lf_res & 3u, 2);
       fh.Put(p.loop_filter.delta_lf_multi, 1);
      }
     }
    }
   }

   /* loop_filter_params() */
   if (!codedLossless && !allowIntrabc) {
    fh.Put(p.loop_filter.filter_level[0] & 63u, 6);
    fh.Put(p.loop_filter.filter_level[1] & 63u, 6);
    if (!p.format.mono_chrome && (p.loop_filter.filter_level[0] || p.loop_filter.filter_level[1])) {
     fh.Put(p.loop_filter.filter_level_u & 63u, 6);
     fh.Put(p.loop_filter.filter_level_v & 63u, 6);
    }
    fh.Put(p.loop_filter.sharpness_level & 7u, 3);
    fh.Put(p.loop_filter.mode_ref_delta_enabled, 1);
    if (p.loop_filter.mode_ref_delta_enabled) {
     fh.Put(p.loop_filter.mode_ref_delta_update, 1);
     if (p.loop_filter.mode_ref_delta_update) {
      for (int i = 0; i < 8; i++) {
       fh.Put(1, 1);
       fh.PutSu(p.loop_filter.ref_deltas[i], 7);
      }
      for (int i = 0; i < 2; i++) {
       fh.Put(1, 1);
       fh.PutSu(p.loop_filter.mode_deltas[i], 7);
      }
     }
    }
   }

   /* cdef_params() */
   if (p.coding.cdef && !codedLossless && !allowIntrabc) {
    fh.Put(p.cdef.damping & 3u, 2);
    fh.Put(p.cdef.bits & 3u, 2);
    unsigned cnt = 1u << (p.cdef.bits & 3u);
    for (unsigned i = 0; i < cnt; i++) {
     fh.Put(p.cdef.y_strengths[i].primary & 15u, 4);
     fh.Put(p.cdef.y_strengths[i].secondary & 3u, 2);
     if (!p.format.mono_chrome) {
      fh.Put(p.cdef.uv_strengths[i].primary & 15u, 4);
      fh.Put(p.cdef.uv_strengths[i].secondary & 3u, 2);
     }
    }
   }

   /* lr_params() */
   if (p.coding.restoration && !allLossless && !allowIntrabc) {
    static const uint8_t invLrRemap[4] = {0, 2, 3, 1}; /* 0=NONE,1=WIENER->2,2=SGRPROJ->3,3=SWITCHABLE->1 */
    unsigned planes = p.format.mono_chrome ? 1u : 3u;
    bool usesLr = false, usesChromaLr = false;
    for (unsigned pl = 0; pl < planes; pl++) {
     uint8_t t = p.loop_filter.frame_restoration_type[pl] & 3u;
     fh.Put(invLrRemap[t], 2);
     if (t != 0) {
      usesLr = true;
      if (pl > 0) usesChromaLr = true;
     }
    }
    if (usesLr) {
     unsigned lumaLog2 = p.loop_filter.log2_restoration_unit_size[0];
     unsigned shift = lumaLog2 >= 6 ? (lumaLog2 - 6) : 0;
     if (shift > 2) shift = 2;
     if (p.coding.use_128x128_superblock) {
      fh.Put(shift >= 2 ? 1 : 0, 1);
     } else {
      fh.Put(shift >= 1 ? 1 : 0, 1);
      if (shift >= 1) fh.Put(shift >= 2 ? 1 : 0, 1);
     }
     if (usesChromaLr && !p.format.mono_chrome) {
      bool uvShift = p.loop_filter.log2_restoration_unit_size[1] < p.loop_filter.log2_restoration_unit_size[0];
      fh.Put(uvShift ? 1 : 0, 1);
     }
    }
   }

   /* read_tx_mode() */
   if (!codedLossless) {
    fh.Put(p.coding.tx_mode == 2 ? 1 : 0, 1);
   }

   /* frame_reference_mode() */
   if (!frameIsIntra) {
    fh.Put(p.coding.reference_mode, 1);
   }

   /* skip_mode_params() */
   bool skipModeAllowed = false;
   if (!frameIsIntra && p.coding.reference_mode && enableOrderHint) {
    int fwdIdx = -1, bwdIdx = -1, fwdHint = 0, bwdHint = 0;
    for (int r = 0; r < 7; r++) {
     int refHint = st.slotOrderHint[physRefIdx[r]];
     int d = RelativeDist(refHint, p.order_hint, p.order_hint_bits);
     if (d < 0) {
      if (fwdIdx < 0 || RelativeDist(refHint, fwdHint, p.order_hint_bits) > 0) {
       fwdIdx = r; fwdHint = refHint;
      }
     } else if (d > 0) {
      if (bwdIdx < 0 || RelativeDist(refHint, bwdHint, p.order_hint_bits) < 0) {
       bwdIdx = r; bwdHint = refHint;
      }
     }
    }
    if (fwdIdx >= 0) {
     if (bwdIdx >= 0) {
      skipModeAllowed = true;
     } else {
      int secondFwd = -1, secondHint = 0;
      for (int r = 0; r < 7; r++) {
       int refHint = st.slotOrderHint[physRefIdx[r]];
       if (RelativeDist(refHint, fwdHint, p.order_hint_bits) < 0) {
        if (secondFwd < 0 || RelativeDist(refHint, secondHint, p.order_hint_bits) > 0) {
         secondFwd = r; secondHint = refHint;
        }
       }
      }
      skipModeAllowed = (secondFwd >= 0);
     }
    }
   }
   if (skipModeAllowed) fh.Put(p.coding.skip_mode, 1);

   /* allow_warped_motion */
   if (!frameIsIntra && !errorResilient) {
    fh.Put(p.coding.warped_motion, 1); /* seq enable_warped_motion == 1 */
   }

   /* reduced_tx_set */
   fh.Put(p.coding.reduced_tx_set, 1);

   /* global_motion_params() */
   int32_t currGm[7][6];
   State::InitGmIdentity(currGm);
   int32_t prevGm[7][6];
   if (primaryRef == 7) State::InitGmIdentity(prevGm);
   else memcpy(prevGm, st.slotGmParams[physRefIdx[primaryRef]], sizeof(prevGm));

   if (!frameIsIntra) {
    for (int r = 0; r < 7; r++) {
     unsigned gmType = p.frame_refs[r].wminvalid ? 0u : (unsigned)(p.frame_refs[r].wmtype & 3u);
     if (gmType == 0) {
      fh.Put(0, 1); /* is_global = 0 */
     } else {
      fh.Put(1, 1); /* is_global = 1 */
      if (gmType == 2 /* ROTZOOM */) {
       fh.Put(1, 1); /* is_rot_zoom = 1 */
      } else {
       fh.Put(0, 1); /* is_rot_zoom = 0 */
       fh.Put(gmType == 1 ? 1 : 0, 1); /* is_translation */
      }
      if (gmType >= 2) {
       currGm[r][2] = WriteGlobalParam(fh, gmType, 2, p.frame_refs[r].wmmat[2], prevGm[r][2], allowHighPrecMv);
       currGm[r][3] = WriteGlobalParam(fh, gmType, 3, p.frame_refs[r].wmmat[3], prevGm[r][3], allowHighPrecMv);
       if (gmType == 3 /* AFFINE */) {
        currGm[r][4] = WriteGlobalParam(fh, gmType, 4, p.frame_refs[r].wmmat[4], prevGm[r][4], allowHighPrecMv);
        currGm[r][5] = WriteGlobalParam(fh, gmType, 5, p.frame_refs[r].wmmat[5], prevGm[r][5], allowHighPrecMv);
       } else {
        currGm[r][4] = -currGm[r][3];
        currGm[r][5] = currGm[r][2];
       }
      }
      currGm[r][0] = WriteGlobalParam(fh, gmType, 0, p.frame_refs[r].wmmat[0], prevGm[r][0], allowHighPrecMv);
      currGm[r][1] = WriteGlobalParam(fh, gmType, 1, p.frame_refs[r].wmmat[1], prevGm[r][1], allowHighPrecMv);
     }
    }
   }

   /* film_grain_params() */
   if (p.coding.film_grain && (showFrame || showableFrame)) {
    bool applyGrain = p.film_grain.apply_grain != 0;
    fh.Put(applyGrain ? 1 : 0, 1);
    if (applyGrain) {
     fh.Put(p.film_grain.grain_seed, 16);
     if (frameType == 1 /* INTER */) fh.Put(1, 1); /* update_grain = 1 */
     uint32_t ny = std::min<uint32_t>(p.film_grain.num_y_points, 14);
     fh.Put(ny, 4);
     for (uint32_t i = 0; i < ny; i++) {
      fh.Put(p.film_grain.scaling_points_y[i][0], 8);
      fh.Put(p.film_grain.scaling_points_y[i][1], 8);
     }
     bool chromaFromLuma = false;
     uint32_t ncb = 0, ncr = 0;
     if (!p.format.mono_chrome) {
      chromaFromLuma = p.film_grain.chroma_scaling_from_luma != 0;
      fh.Put(chromaFromLuma ? 1 : 0, 1);
      if (!chromaFromLuma) {
       ncb = std::min<uint32_t>(p.film_grain.num_cb_points, 10);
       fh.Put(ncb, 4);
       for (uint32_t i = 0; i < ncb; i++) {
        fh.Put(p.film_grain.scaling_points_cb[i][0], 8);
        fh.Put(p.film_grain.scaling_points_cb[i][1], 8);
       }
       ncr = std::min<uint32_t>(p.film_grain.num_cr_points, 10);
       fh.Put(ncr, 4);
       for (uint32_t i = 0; i < ncr; i++) {
        fh.Put(p.film_grain.scaling_points_cr[i][0], 8);
        fh.Put(p.film_grain.scaling_points_cr[i][1], 8);
       }
      }
     }
     fh.Put(p.film_grain.scaling_shift_minus8 & 3u, 2);
     unsigned lag = p.film_grain.ar_coeff_lag & 3u;
     fh.Put(lag, 2);
     unsigned numPosLuma = 2 * lag * (lag + 1);
     unsigned numPosChroma = numPosLuma + (ny > 0 ? 1u : 0u);
     if (ny > 0) {
      for (unsigned i = 0; i < numPosLuma && i < 24; i++) fh.Put(p.film_grain.ar_coeffs_y[i], 8);
     }
     if (!p.format.mono_chrome) {
      if (chromaFromLuma || ncb > 0) {
       for (unsigned i = 0; i < numPosChroma && i < 25; i++) fh.Put(p.film_grain.ar_coeffs_cb[i], 8);
      }
      if (chromaFromLuma || ncr > 0) {
       for (unsigned i = 0; i < numPosChroma && i < 25; i++) fh.Put(p.film_grain.ar_coeffs_cr[i], 8);
      }
     }
     fh.Put(p.film_grain.ar_coeff_shift_minus6 & 3u, 2);
     fh.Put(p.film_grain.grain_scale_shift & 3u, 2);
     if (!p.format.mono_chrome && ncb > 0) {
      fh.Put(p.film_grain.cb_mult, 8);
      fh.Put(p.film_grain.cb_luma_mult, 8);
      fh.Put((uint32_t)p.film_grain.cb_offset & 0x1FFu, 9);
     }
     if (!p.format.mono_chrome && ncr > 0) {
      fh.Put(p.film_grain.cr_mult, 8);
      fh.Put(p.film_grain.cr_luma_mult, 8);
      fh.Put((uint32_t)p.film_grain.cr_offset & 0x1FFu, 9);
     }
     fh.Put(p.film_grain.overlap_flag, 1);
     fh.Put(p.film_grain.clip_to_restricted_range, 1);
    }
   }

   /* OBU_FRAME 中 frame_header 结束使用 byte_alignment()（补 0，不写 trailing 1） */
   fh.ByteAlign();

   /* 计算 tile_group_obu() 总字节数 */
   size_t tgBytes = (numTiles > 1 ? 1u : 0u); /* tile_start_and_end_present_flag=0 + 7 个对齐 0 = 1 字节 */
   for (uint32_t i = 0; i < numTiles; i++) {
    if (i + 1u < numTiles) tgBytes += 4u; /* tile_size_bytes = 4 */
    tgBytes += tiles[i].DataSize;
   }

   /* 写入 OBU_FRAME 头 + LEB128 尺寸 + frame_header + tile_group */
   size_t frameObuPayload = fh.data.size() + tgBytes;
   out.reserve(out.size() + 16 + frameObuPayload);
   out.push_back(0x32); /* OBU_FRAME (6), obu_has_size_field = 1 */
   PutLeb128(out, frameObuPayload);
   out.insert(out.end(), fh.data.begin(), fh.data.end());
   if (numTiles > 1) out.push_back(0x00); /* tile_start_and_end_present_flag = 0, byte aligned */
   for (uint32_t i = 0; i < numTiles; i++) {
    if (i + 1u < numTiles) {
     uint32_t szM1 = tiles[i].DataSize - 1u;
     out.push_back((uint8_t)(szM1 & 0xFFu));
     out.push_back((uint8_t)((szM1 >> 8) & 0xFFu));
     out.push_back((uint8_t)((szM1 >> 16) & 0xFFu));
     out.push_back((uint8_t)((szM1 >> 24) & 0xFFu));
    }
    const uint8_t *tp = bsData + tiles[i].DataOffset;
    out.insert(out.end(), tp, tp + tiles[i].DataSize);
   }

   /* 5. 更新 Iris 内部参考槽镜像状态 */
   for (int s = 0; s < 8; s++) {
    if (refreshFlags & (1u << s)) {
     st.slotTex[s] = p.CurrPicTextureIndex;
     st.slotOrderHint[s] = p.order_hint;
     st.slotLastUsed[s] = st.tick;
     st.slotUseCnt[s] = 0;
     st.slotGolden[s] = (frameType == 0);
     memcpy(st.slotGmParams[s], currGm, sizeof(currGm));
    }
   }
   return true;
  } catch (const Invalid &) {
   return false;
  }
 }
};
