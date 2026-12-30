#define GPU_IRQ(n) Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { n }
#define TEMP_ZONE(id, label, sensor) ThermalZone (id) { Name (_STR, Unicode (label)) Name (_DEP, Package () { THRM }) Method (_TMP, 0) { Return (\_SB.THRM.sensor) } }

DefinitionBlock ("", "DSDT", 2, "ONEPLS", "ERHAI   ", 3)
{
    Scope (\_SB)
    {
        OperationRegion (QCLK, SystemMemory, 0x00152008, 4)
        Field (QCLK, DWordAcc, NoLock, Preserve) { QVEN, 32 }
        Method (VOTE, 2, Serialized)
        {
            If (Arg1) { QVEN |= Arg0 }
            Else { QVEN &= ~Arg0 }
            Return (Zero)
        }

        Device (CPU0) { Name (_HID, "ACPI0007") Name (_UID, 0) }
        Device (CPU1) { Name (_HID, "ACPI0007") Name (_UID, 1) }
        Device (CPU2) { Name (_HID, "ACPI0007") Name (_UID, 2) }
        Device (CPU3) { Name (_HID, "ACPI0007") Name (_UID, 3) }
        Device (CPU4) { Name (_HID, "ACPI0007") Name (_UID, 4) }
        Device (CPU5) { Name (_HID, "ACPI0007") Name (_UID, 5) }
        Device (CPU6) { Name (_HID, "ACPI0007") Name (_UID, 6) }
        Device (CPU7) { Name (_HID, "ACPI0007") Name (_UID, 7) }

        OperationRegion (KPDC, SystemMemory, 0x0B220000, 0x1004)
        Field (KPDC, DWordAcc, NoLock, Preserve)
        {
            Offset (0x10), KBEN, 32,
            Offset (0x114), KCFG, 32,
            Offset (0x1000), KVER, 32
        }
        Name (PUSR, Zero)
        Method (PDEN, 2, Serialized)
        {
            If (Arg1)
            {
                PUSR |= Arg0
                KCFG = (KCFG & 0xFFFFFFF8) | 4
                If ((KVER & 0xFFFFFF00) >= 0x30200) { KCFG |= 8 }
                Else { KBEN |= 2 }
            }
            Else
            {
                PUSR &= ~Arg0
                If (!PUSR)
                {
                    If ((KVER & 0xFFFFFF00) >= 0x30200) { KCFG &= 0xFFFFFFF7 }
                    Else { KBEN &= 0xFFFFFFFD }
                }
            }
        }

        Device (THRM)
        {
            Name (_HID, "HMRH8750")
            Name (_CCA, 0)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x0C22A000, 0x00001000)
                Memory32Fixed (ReadWrite, 0x0C22B000, 0x00001000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 805 }
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 806 }
                Interrupt (ResourceConsumer, Level, ActiveHigh, SharedAndWake) { 778 }
            })
            Method (_PS0, 0, Serialized) { \_SB.PDEN (2, One) }
            Method (_PS3, 0, Serialized) { \_SB.PDEN (2, Zero) }
            Method (TUPD, 1, Serialized)
            {
                If (Arg0 & 1) { Notify (\_SB.TZCP, 0x80) }
                If (Arg0 & 2) { Notify (\_SB.TZGP, 0x80) }
                If (Arg0 & 4) { Notify (\_SB.TZNP, 0x80) }
                If (Arg0 & 8) { Notify (\_SB.TZDD, 0x80) }
                If (Arg0 & 16) { Notify (\_SB.TZSK, 0x80) }
                If (Arg0 & 32) { Notify (\_SB.TZUS, 0x80) }
                Return (Zero)
            }
            OperationRegion (TSNS, 0x80, Zero, 24)
            Field (TSNS, DWordAcc, NoLock, Preserve)
            {
                TCP0, 32, TGP0, 32, TNP0, 32, TDDR, 32, TSKN, 32, TUSB, 32
            }
        }

        TEMP_ZONE (TZCP, "CPU", TCP0)
        TEMP_ZONE (TZGP, "GPU", TGP0)
        TEMP_ZONE (TZNP, "NPU", TNP0)
        TEMP_ZONE (TZDD, "DDR", TDDR)
        TEMP_ZONE (TZSK, "Skin", TSKN)
        TEMP_ZONE (TZUS, "USB", TUSB)

        Device (SKIN) { Name (_HID, "HMRS0004") Name (_DEP, Package () { THRM }) Name (_CCA, 0) }
        Device (BTMP) { Name (_HID, "HMRS0005") Name (_DEP, Package () { THRM }) Name (_CCA, 0) }

        Device (DDR0)
        {
            Name (_HID, "HMRD8750")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x240B3300, 0x00000400)
                Memory32Fixed (ReadWrite, 0x240B7300, 0x00000400)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Shared) { 613 }
                Interrupt (ResourceConsumer, Level, ActiveHigh, Shared) { 37 }
            })
        }

        Device (TPD0)
        {
            Name (_HID, "ERHI3653")
            Name (_UID, 0)
            Name (_STA, 0x0F)
        }

        Device (BL00)
        {
            Name (_HID, "ERBL8868")
            Name (_UID, 0)
            Name (_STA, 0x0F)
        }

        Device (EBAT)
        {
            Name (_HID, "ERBT8750")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_STA, 0x0F)
        }

        Device (SMM0)
        {
            Name (_HID, "HMRI8750")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x15000000, 0x00100000)
            })
        }

        Device (KEYS)
        {
            Name (_HID, "HMRK0001")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_S0W, 0)
            Name (_CRS, ResourceTemplate ()
            {
                Interrupt (ResourceConsumer, Level, ActiveHigh, SharedAndWake) { 778 }
            })
            Method (_PS0, 0, Serialized) { \_SB.PDEN (One, One) }
            Method (_PS3, 0, Serialized) { \_SB.PDEN (One, Zero) }
        }

        Device (WLN0)
        {
            Name (_HID, "HMRW7861")
            Name (_UID, 0)
            Name (_CCA, 1)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x40400000, 0x00200000)
                Memory32Fixed (ReadWrite, 0x40100000, 0x00001000)
                Memory32Fixed (ReadWrite, 0x40000000, 0x00001000)
                Memory32Fixed (ReadWrite, 0x01C00000, 0x00003000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive)
                {
                    173
                }
            })
        }

        Device (BTH0)
        {
            Name (_HID, "HMRB7861")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x00898000, 0x00004000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive)
                {
                    493
                }
            })
        }

        Device (GPU0)
        {
            Name (_HID, "HMRG0830")
            Name (_UID, 0)
            Name (_CCA, 1)
            Name (ZPRD, Zero)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x03D00000, 0x000E0000)
                GPU_IRQ (332)
                GPU_IRQ (336)
                GPU_IRQ (337)
                GPU_IRQ (706)
                GPU_IRQ (710)
                GPU_IRQ (711)
                GPU_IRQ (115)
            })
            Method (_STA, 0, NotSerialized)
            {
                Return (ZPRD * 0x0F)
            }
        }

        Device (NPU0)
        {
            Name (_HID, "HMRN8750")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (NRDY, 0)
            Name (NERR, 0xFFFFFFFF)
            Method (QSTA, 0, NotSerialized) { Return (NRDY) }
            Method (QERR, 0, NotSerialized) { Return (NERR) }
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x81D00000, 0x00200000)
                Memory32Fixed (ReadWrite, 0x01F43000, 0x00001000)
                Memory32Fixed (ReadWrite, 0x00406000, 0x00001000)
            })
        }

        Device (SPK0)
        {
            Name (_HID, "HMRS9177")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x00990000, 0x00004000)
                Memory32Fixed (ReadWrite, 0x009A4000, 0x00004000)
            })
            Method (QVOT, 1, NotSerialized) { Return (\_SB.VOTE (Arg0, One)) }
        }

        Device (BAT0)
        {
            Name (_HID, "HMRB0001")
            Name (_UID, 0)
            Name (_CCA, 0)
        }

        Device (ALS0) { Name (_HID, "HMRS0001") Name (_UID, 0) Name (_CCA, 0) }

        Device (CPWR)
        {
            Name (_HID, "ERCP8750")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_STA, 0x0F)
        }

        Device (PKBD)
        {
            Name (_HID, "ERKB8750")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_STA, 0x0F)
        }

        Device (CAM0)
        {
            Name (_HID, "ERCM8750")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_STA, 0x0F)
        }

        Device (UFS0)
        {
            Name (_HID, "QCOM24A5")
            Name (_UID, 0)
            Name (_CCA, 1)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x01D84000, 0x00023000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive)
                {
                    297
                }
            })

            Device (DEV0)
            {
                Name (_ADR, 8)
                Name (_RMV, 0)
            }
        }

        Device (USB0)
        {
            Name (_HID, "PNP0D10")
            Name (_UID, 0)
            Name (_CCA, 1)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x0A600000, 0x00008000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive)
                {
                    165
                }
            })

            OperationRegion (UCLK, SystemMemory, 0x00139000, 0x90)
            Field (UCLK, DWordAcc, NoLock, Preserve)
            {
                Offset (0x08), , 16, PWUP, 1,
                Offset (0x18), , 31, CHLT, 1,
                Offset (0x8C), , 31, AHLT, 1
            }
            OperationRegion (UCOR, SystemMemory, 0x0A60C100, 0x610)
            Field (UCOR, DWordAcc, NoLock, Preserve)
            {
                Offset (0x10), , 12, ROLE, 2,
                Offset (0x604), , 31, DRUN, 1,
                Offset (0x60C), , 22, DHLT, 1
            }

            Method (_STA, 0, NotSerialized)
            {
                If (LAnd (PWUP, LAnd (LNot (CHLT), LNot (AHLT))))
                {
                    Return (0x0F)
                }
                Return (Zero)
            }
            Method (_INI, 0, Serialized)
            {
                If (LEqual (_STA (), 0x0F))
                {
                    Store (Zero, DRUN)
                    Store (One, ROLE)
                }
            }
        }
    }
}
