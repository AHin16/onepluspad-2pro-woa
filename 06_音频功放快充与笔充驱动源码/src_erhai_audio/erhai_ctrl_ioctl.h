#pragma once
#include <stdint.h>

/* 一加平板 2 Pro (erhai) 统一外设控制设备 \\.\ErhaiControl IOCTL 协议 */
#define ERHAI_CTRL_DEVICE_NAME  L"\\Device\\ErhaiControl"
#define ERHAI_CTRL_SYMLINK_NAME L"\\DosDevices\\ErhaiControl"
#define ERHAI_CTRL_WIN32_PATH   L"\\\\.\\ErhaiControl"

#ifndef FILE_DEVICE_UNKNOWN
#define FILE_DEVICE_UNKNOWN 0x00000022
#endif
#ifndef METHOD_BUFFERED
#define METHOD_BUFFERED 0
#endif
#ifndef FILE_ANY_ACCESS
#define FILE_ANY_ACCESS 0
#endif
#ifndef CTL_CODE
#define CTL_CODE(DeviceType, Function, Method, Access) \
    (((DeviceType) << 16) | ((Access) << 14) | ((Function) << 2) | (Method))
#endif

#define IOCTL_ERHAI_TORCH_GET    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x910, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_ERHAI_TORCH_SET    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x911, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_ERHAI_PENCHG_GET   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x912, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_ERHAI_PENCHG_CMD   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x913, METHOD_BUFFERED, FILE_ANY_ACCESS)

typedef struct _ERHAI_TORCH_SET_REQ {
    uint32_t Mode;        /* 0=Off, 1=On, 2=Toggle */
    uint32_t Milliamps;   /* 20..1000 mA (0=保持默认 1000 mA) */
    uint32_t TimeoutSec;  /* 0=不限时常亮, >0=自动关灯秒数 (最大 3600) */
} ERHAI_TORCH_SET_REQ;

typedef struct _ERHAI_TORCH_STATUS {
    uint32_t Available;
    uint32_t Lit;
    uint32_t Milliamps;
    uint32_t MaxMilliamps;
    uint32_t RemainingSec;
    uint32_t Faults;      /* bit0=Short,1=Open,2=Timeout,3=Thermal,4=Current,5=Voltage */
    uint8_t  Status1;
    uint8_t  Status2;
    uint8_t  Status3;
    uint8_t  Revision;
    uint8_t  ChanEn;
    uint8_t  ModuleEn;
    uint16_t Reserved;
} ERHAI_TORCH_STATUS;

typedef struct _ERHAI_PENCHG_STATUS {
    uint32_t Ready;
    uint32_t Present;
    uint16_t ChipId;
    uint16_t FwVer;
    int32_t  PenSoc;      /* -1=未知, 0..100 */
    uint64_t PenAddr;     /* 48-bit 笔蓝牙 MAC */
    uint32_t TxVoltageMv;
    uint32_t TxCurrentMa;
    uint32_t HboostCode;
    uint32_t HboostRet;
    uint32_t I2cErrors;
    uint32_t IrqCount;
    uint32_t Stage;
    uint32_t ChgStatus;
} ERHAI_PENCHG_STATUS;

typedef struct _ERHAI_PENCHG_CMD_REQ {
    uint32_t Command;     /* 1=Scan脉冲, 2=FSK蓝牙唤醒, 3=Q-Cali校准, 4=重新初始化 */
} ERHAI_PENCHG_CMD_REQ;
