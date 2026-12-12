DefinitionBlock ("", "SSDT", 2, "AIR14", "AIRPWR", 5)
{
    External (\DPTF, FieldUnitObj)
    External (\_SB.IETM.DPTE, IntObj)
    External (\_SB.PC00.TCPU.NPCC, PkgObj)
    External (\_SB.PC00.LPCB.H_EC, DeviceObj)
    External (\_SB.PC00.LPCB.H_EC.ECAV, IntObj)
    External (\_SB.PC00.LPCB.H_EC.ECMT, MutexObj)
    External (\_SB.PC00.LPCB.H_EC.ITSM, FieldUnitObj)
    External (\_SB.PC00.LPCB.H_EC.CMDB, FieldUnitObj)
    External (\_SB.PC00.LPCB.H_EC.ABGS, MethodObj)
    External (\_SB.PC00.LPCB.H_EC.BAT0, DeviceObj)
    External (\_SB.PC00.LPCB.H_EC.VPC0, DeviceObj)
    External (\_SB.PC00.LPCB.H_EC.VPC0.DYTC, MethodObj)
    External (\_SB.PC00.LPCB.H_EC.VPC0.GBMD, MethodObj)
    External (\_SB.PC00.LPCB.H_EC.VPC0.SBMC, MethodObj)

    Scope (\_SB.PC00.LPCB.H_EC.VPC0)
    {
        Device (A4PW)
        {
            Name (_HID, "AIRP0001")

            Method (_STA, 0, NotSerialized)
            {
                If (_OSI ("Darwin") && CondRefOf (ECMT) &&
                    CondRefOf (DYTC) && CondRefOf (GBMD) && CondRefOf (SBMC))
                {
                    Return (0x0F)
                }
                Return (Zero)
            }

            // GBMD bits 5 and 2 report conservation and rapid charge.
            // A failed firmware read can return 0xFF in the status byte.
            Method (GCHG, 0, Serialized)
            {
                If (!ECAV) { Return (Ones) }
                Local0 = GBMD ()
                If ((Local0 > 0xFFFFFF) || ((Local0 & 0xFF) == 0xFF))
                {
                    Return (Ones)
                }
                Return (Local0 & 0x24)
            }

            Method (APRD, 0, Serialized)
            {
                Local0 = Package () { Ones, Ones, Ones, Zero, Ones, Ones, Zero, Ones }
                Local0 [0] = DYTC (Zero)
                Local0 [1] = DYTC (2)
                Local0 [2] = GCHG ()
                If (CondRefOf (ABGS)) { Local0 [3] = ABGS () }
                Local0 [4] = DYTC (3)
                If (CondRefOf (\DPTF)) { Local0 [5] = \DPTF & One }
                If (CondRefOf (\_SB.PC00.TCPU.NPCC)) { Local0 [6] = One }
                If (CondRefOf (\_SB.IETM.DPTE)) { Local0 [7] = \_SB.IETM.DPTE & One }
                Return (Local0)
            }

            Method (GECP, 0, Serialized)
            {
                If (!ECAV) { Return (Ones) }
                If (Acquire (ECMT, 100) != Zero) { Return (Ones) }
                Local0 = (CMDB << 8) | ITSM
                Release (ECMT)
                Return (Local0)
            }

            // 0 balanced, 1 quiet, 2 performance.
            Method (DPRF, 1, NotSerialized)
            {
                If ((Arg0 & 0xFF) != One) { Return (Ones) }
                Local1 = (Arg0 >> 8) & 0x0F
                Local2 = (Arg0 >> 12) & 0x0F
                If ((Local1 == Zero) && (Local2 == 0x0F)) { Return (Zero) }
                If (Local1 == 0x0B)
                {
                    If (Local2 == 3) { Return (One) }
                    If (Local2 == 2) { Return (2) }
                }
                Return (Ones)
            }

            Method (CPRF, 1, Serialized)
            {
                Local0 = (One << Arg0)
                Local1 = 3
                Local2 = Ones
                While (Local1 > Zero)
                {
                    Local2 = GECP ()
                    If ((Local2 == Local0) && (DPRF (DYTC (2)) == Arg0)) { Return (Zero) }
                    Local1--
                    If (Local1) { Sleep (20) }
                }
                If ((Local2 != Ones) && (Local2 >> 8)) { Return (0x200 | (Local2 >> 8)) }
                Return (2)
            }

            // 0 confirmed, 1 unavailable, 2 readback mismatch.
            // 0x100 plus an OEM status indicates a rejected DYTC request.
            // 0x200 plus the mailbox command indicates a busy EC mailbox.
            Method (APRF, 1, Serialized)
            {
                If (! _OSI ("Darwin") || !ECAV || (Arg0 > 2)) { Return (One) }
                Local2 = DYTC (2)
                Local3 = DPRF (Local2)
                If (Local3 == Ones) { Return (One) }
                Local4 = GECP ()
                If (Local4 == Ones) { Return (One) }
                If (Local4 >> 8) { Return (0x200 | (Local4 >> 8)) }
                If ((Local3 == Arg0) && (Local4 == (One << Arg0))) { Return (Zero) }

                Local0 = DYTC (Zero)
                If (((Local0 & 0x1FF) != 0x101) || (((Local0 >> 28) & 0x0F) != 5))
                {
                    Return (One)
                }
                // The v5 query admits profile requests. Function capability
                // bits are diagnostic, and the OEM command reports rejection.
                If (Arg0 == Zero)
                {
                    // Reset also clears other firmware functions. Use it
                    // only if the standard and MMC flags are the sole owners.
                    If (((Local2 >> 16) & 0xF7FE) != Zero) { Return (One) }
                    Local1 = 0x1FF
                }
                Else
                {
                    Local1 = 0x13B001
                    If (Arg0 == 2) { Local1 = 0x12B001 }
                }
                Local0 = DYTC (Local1)
                If ((Local0 & 0xFF) != One) { Return (0x100 | (Local0 & 0xFF)) }
                // Some firmware branches update ITSM even if ECCC timed out.
                Return (CPRF (Arg0))
            }

            // Set or clear individual Lenovo flags and confirm each change.
            // Clear a conflicting mode before enabling the requested mode.
            // Return 2 if an issued command has no readback by the deadline.
            Method (SFLG, 1, Serialized)
            {
                Local0 = GCHG ()
                Local1 = 4
                While (Local1 > Zero)
                {
                    If (Local0 == Ones) { Return (Zero) }
                    If (Local0 == Arg0) { Return (One) }
                    Local2 = Local0 & ~Arg0
                    If (Local2 & 4)
                    {
                        Local3 = 8
                        Local6 = 4
                    }
                    ElseIf (Local2 & 0x20)
                    {
                        Local3 = 5
                        Local6 = 0x20
                    }
                    ElseIf ((Arg0 & ~Local0) & 0x20)
                    {
                        Local3 = 3
                        Local6 = 0x20
                    }
                    Else
                    {
                        Local3 = 7
                        Local6 = 4
                    }

                    If (SBMC (Local3) != Zero) { Return (Zero) }
                    Local4 = 3
                    Local5 = Local0
                    While (Local4 > Zero)
                    {
                        Sleep (50)
                        Local5 = GCHG ()
                        If ((Local5 != Ones) && ((Local5 ^ Local0) & Local6)) { Break }
                        Local4--
                    }
                    If (Local4 == Zero) { Return (2) }
                    Local0 = Local5
                    Local1--
                }
                Return (Local0 == Arg0)
            }

            // 0 standard, 1 conservation, 2 rapid charge. Try to restore the
            // original flags if the requested mode cannot be confirmed.
            Method (ACMD, 1, Serialized)
            {
                If (! _OSI ("Darwin") || (Arg0 > 2)) { Return (One) }
                Local0 = GCHG ()
                If (Local0 == Ones) { Return (One) }
                Local1 = Zero
                If (Arg0 == One) { Local1 = 0x20 }
                If (Arg0 == 2) { Local1 = 4 }
                If (Local0 == Local1) { Return (Zero) }
                Local2 = SFLG (Local1)
                Local3 = 3
                If (Local2 == One)
                {
                    Local3 = Zero
                }
                ElseIf (Local2 == Zero)
                {
                    If (SFLG (Local0) == One) { Local3 = 2 }
                }
                Else
                {
                    // SBMC can return before the EC changes its flags. A
                    // matching old state cannot confirm rollback after timeout.
                    Local4 = GCHG ()
                    If ((Local4 != Ones) && (Local4 != Local0)) { SFLG (Local0) }
                }
                Notify (BAT0, 0x80)
                Return (Local3)
            }
        }
    }
}
