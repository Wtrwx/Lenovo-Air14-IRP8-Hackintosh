DefinitionBlock ("", "SSDT", 2, "AIR14", "AIRBAT", 4)
{
    External (\_SB.PC00.LPCB.H_EC, DeviceObj)
    External (\_SB.PC00.LPCB.H_EC.ECAV, IntObj)
    External (\_SB.PC00.LPCB.H_EC.ECMT, MutexObj)
    External (\_SB.PC00.LPCB.H_EC.ERAM, OpRegionObj)
    External (\_SB.PC00.LPCB.H_EC.BTCT, FieldUnitObj)
    External (\_SB.PC00.LPCB.H_EC.BTVT, FieldUnitObj)
    External (\_SB.PC00.LPCB.H_EC.BTTM, FieldUnitObj)
    External (\_SB.PC00.LPCB.H_EC.RSOC, FieldUnitObj)
    External (\_SB.PC00.LPCB.H_EC.BTPR, FieldUnitObj)
    External (\_SB.PC00.LPCB.H_EC.BTFC, FieldUnitObj)
    External (\_SB.PC00.LPCB.H_EC.BTDC, FieldUnitObj)
    External (\_SB.PC00.LPCB.H_EC.BTCC, FieldUnitObj)
    External (\_SB.PC00.LPCB.H_EC.ITSM, FieldUnitObj)
    External (\_SB.PC00.LPCB.H_EC.BAT0, DeviceObj)
    External (\_SB.PC00.LPCB.H_EC.BAT0.XBST, MethodObj)

    Scope (\_SB.PC00.LPCB.H_EC)
    {
        // The BIOS places ACIN, BTIN and BTST together in this ERAM byte.
        Field (ERAM, ByteAcc, Lock, Preserve)
        {
            Offset (0x80),
            ABSB, 8
        }

        // Read the requested groups under the firmware lock. Bit 0 is _BST,
        // bit 1 is CBSS and bit 2 adds the full diagnostic fields.
        Method (ABPK, 1, Serialized)
        {
            If (! _OSI ("Darwin") || !ECAV) { Return (Zero) }
            If (Acquire (ECMT, 100) != Zero) { Return (Zero) }

            Local0 = Package () {
                Ones, Ones, Ones, Ones, Ones, Ones, Ones, Ones, Ones, Ones, Ones, Ones
            }
            Local1 = ABSB
            Local0 [0] = Local1 & One
            Local0 [1] = (Local1 >> One) & One
            If (Arg0 & 4) { Local0 [11] = ITSM }
            If (Local1 & 2)
            {
                Local0 [2] = (Local1 >> 2) & 7
                If (Arg0 & One)
                {
                    Local0 [3] = BTCT
                    Local0 [4] = BTVT
                    Local2 = BTPR
                    If (Local2 != 0xFFFF) { Local0 [7] = Local2 * 10 }
                }
                If (Arg0 & 2)
                {
                    Local0 [5] = BTTM
                    Local0 [6] = RSOC
                }
                If (Arg0 & 4)
                {
                    Local2 = BTFC
                    Local3 = BTDC
                    If (Local2 != 0xFFFF) { Local0 [8] = Local2 * 10 }
                    If (Local3 != 0xFFFF) { Local0 [9] = Local3 * 10 }
                    Local0 [10] = BTCC
                }
            }
            Release (ECMT)
            Return (Local0)
        }

        Method (ABGS, 0, NotSerialized)
        {
            Return (ABPK (7))
        }
    }

    Scope (\_SB.PC00.LPCB.H_EC.BAT0)
    {
        Method (_BST, 0, Serialized)
        {
            If (! _OSI ("Darwin")) { Return (XBST ()) }
            Local0 = ABPK (One)
            If (ObjectType (Local0) != 4) { Return (XBST ()) }
            If (DerefOf (Local0 [1]) != One) { Return (XBST ()) }

            Local1 = DerefOf (Local0 [2])
            Local2 = DerefOf (Local0 [3])
            Local3 = DerefOf (Local0 [4])
            Local4 = DerefOf (Local0 [7])
            If ((Local3 < 1000) || (Local3 > 25000) || (Local4 == Ones))
            {
                Return (XBST ())
            }

            // Preserve the critical bit. A present pack supplies the system
            // when AC is absent, even while the EC updates its flow bits.
            Local5 = Local1 & 4
            Local7 = Local1 & 3
            If (DerefOf (Local0 [0]) == Zero)
            {
                Local5 |= One
                If ((Local7 != 2) && (Local1 != 4)) { Local2 = Zero }
            }
            ElseIf (Local7 == One)
            {
                Local5 |= 2
            }
            ElseIf (Local7 == 2)
            {
                Local5 |= One
            }
            Else
            {
                Local2 = Zero
            }
            If (Local2 & 0x8000) { Local2 = 0x10000 - Local2 }
            Local2 = (Local2 * Local3) / 1000
            Local6 = Package () { Zero, Zero, Zero, Zero }
            Local6 [0] = Local5
            Local6 [1] = Local2
            Local6 [2] = Local4
            Local6 [3] = Local3
            Return (Local6)
        }

        // VirtualSMC battery information supplement. Use the EC gauge for
        // pack temperature and relative charge; leave estimates to macOS.
        Method (CBIS, 0, NotSerialized)
        {
            If (_OSI ("Darwin")) { Return (Package () { 0x00090000 }) }
            Return (Package () { Zero })
        }

        Method (CBSS, 0, Serialized)
        {
            Local0 = ABPK (2)
            If (ObjectType (Local0) != 4) { Return (Zero) }
            If (DerefOf (Local0 [1]) != One) { Return (Zero) }
            Local1 = DerefOf (Local0 [5])
            Local2 = DerefOf (Local0 [6])
            // A non-package response lets SMCBatteryManager retry without
            // writing an invalid temperature or dropping the supplement.
            If ((Local1 < 2231) || (Local1 > 3731) || (Local2 > 100))
            {
                Return (Zero)
            }
            Local3 = Package () { Zero, Zero, Zero, Zero }
            Local3 [0] = Local1
            Local3 [3] = Local2
            Return (Local3)
        }
    }
}
