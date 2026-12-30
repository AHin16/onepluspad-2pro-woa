// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#define ERHAI_ADSP_IMAGE_BASE 0x9ee00000ULL
#define ERHAI_ADSP_IMAGE_SIZE 0x5080000ULL
#define ERHAI_ADSP_DTB_BASE 0x9ed80000ULL
#define ERHAI_ADSP_DTB_SIZE 0x80000ULL
#define ERHAI_ADSP_SMEM 0x81d00000ULL
#define ERHAI_ADSP_SMEM_SIZE 0x200000ULL
#define ERHAI_ADSP_MUTEX 0x1f43000ULL
#define ERHAI_ADSP_IPCC 0x406000ULL
#define ERHAI_ADSP_AOSS 0xc300000ULL
#define ERHAI_ADSP_RSC_DRV 0x16520000ULL
#define ERHAI_ADSP_RSC_TCS_OFFSET 0xd00ULL
#define ERHAI_ADSP_CMD_DB 0x81c60000ULL
#define ERHAI_ADSP_CMD_DB_SIZE 0x20000ULL
#define ERHAI_AUDIO_TLMM 0xf100000U
#define ERHAI_AUDIO_SMMU 0x15000000U
#define ERHAI_AUDIO_SMMU_SIZE 0x100000U
#define ERHAI_AUDIO_TDM_SLOTS 0x8U
#define ERHAI_AUDIO_SAMPLE_RATE 0xbb80U
#define ERHAI_AUDIO_SLOT_WIDTH 0x20U
static const unsigned erhai_speaker_mix[] = {0x1, 0x40008, 0x20001, 0x30006, 0x50004, 0x90008, 0x20001, 0x50004, 0x4000, 0x0, 0x0, 0x40000000, 0x0, 0x4000, 0x40000000, 0x0, 0x0, 0x0, 0x20000000, 0x20000000, 0x2000, 0x2000, 0x0, 0x0};
static const unsigned erhai_tdm_pins[] = {0x79, 0x7a, 0x7b, 0x7c};
static const unsigned erhai_i2c_pins[] = {0x48, 0x49, 0x50, 0x51};
static const unsigned erhai_amp_channels[] = {0x3, 0x1, 0x5, 0x0, 0x2, 0x6};
static const unsigned erhai_audio_sids[] = {0x1001, 0x1041, 0x1061, 0x1081};
